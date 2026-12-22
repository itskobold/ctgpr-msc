// EmuDI.cpp - Disc drive emulated from an image file
//
// Takes the place of /dev/di for the PowerPC. The replies follow Friivolution
// and d2x, which start Mario Kart Wii from an image the same way.
//
// SPDX-License-Identifier: MIT

#include "EmuDI.hpp"
#include "DiscLog.hpp"
#include "VirtualDisc.hpp"
#include <CTGP/Blob.hpp>
#include <CTGP/LoadScreen.hpp>
#include <DVD/DI.hpp>
#include <Disk/DeviceMgr.hpp>
#include <IOS/IPCLog.hpp>
#include <IOS/Patch.hpp>
#include <IOS/System.hpp>
#include <System/AES.hpp>
#include <System/ES.hpp>
#include <System/OS.hpp>
#include <System/Util.h>
#include <cstring>

namespace EmuDI
{

using DIError = DI::DIError;
using DIIoctl = DI::DIIoctl;

// What the drive reports through RequestError
enum DriveError : u32 {
    ERROR_NONE = 0,
    ERROR_READ = 0x031100,
    ERROR_INVALID_COMMAND = 0x052000,
    ERROR_OUT_OF_RANGE = 0x052100,
};

// A real drive only gives the first 0x50000 bytes unencrypted. Games also read
// just past the end of a disc and must get an error (their "Error #001" check).
static constexpr u64 UnencryptedLimit = 0x50000;
static constexpr u32 PastSingleLayer = 0x460A0000;
static constexpr u32 PastDualLayer = 0x7ED40000;

static char s_path[256] = "";
static bool s_usb = false;

static VirtualDisc* s_disc = nullptr;
static u32 s_error = ERROR_NONE;
static u32 s_lastLength = 0;
static u32 s_readCount = 0;
static u32 s_loggedErrors = 0;

/*
 * IOS side of the disc
 */

static bool HostDecrypt(const u8* key, u8* iv, const void* in, u32 size,
                        void* out)
{
    return AES::sInstance->Decrypt(key, iv, in, size, out) == IOSError::OK;
}

static void* HostAlloc(u32 size)
{
    return IOS_AllocAligned(IOS::ipcHeap, round_up(size, 32), 32);
}

static void HostFree(void* ptr)
{
    IOS_Free(IOS::ipcHeap, ptr);
}

static s32 HostVerifyTitle(const void* ticket, const void* tmd, u32 tmdSize,
                           const void* certs, u32 certsSize)
{
    const u32 numContents =
        reinterpret_cast<const ES::TMDHeader*>(tmd)->numContents;
    if (sizeof(ES::TMDHeader) + numContents * sizeof(ES::TMDContent) > tmdSize)
        return static_cast<s32>(ES::ESError::Invalid);

    // ES is another process, so everything it's given is on the shared heap.
    struct VerifyArgs {
        IOS::IOVector<4, 2> vec;
        u32 keyHandle ATTRIBUTE_ALIGN(32);
        u8 ticket[VirtualDisc::TicketSize] ATTRIBUTE_ALIGN(32);
        // Followed by the content hashes
    };

    const u32 hashesSize = numContents * 0x14;
    auto args = reinterpret_cast<VerifyArgs*>(
        HostAlloc(sizeof(VerifyArgs) + hashesSize));
    if (args == nullptr)
        return static_cast<s32>(ES::ESError::NoMemory);

    args->keyHandle = 0xFFFFFFFF;
    memcpy(args->ticket, ticket, VirtualDisc::TicketSize);

    auto& vec = args->vec;
    vec.in[0].data = certs;
    vec.in[0].len = certsSize;
    vec.in[1].data = nullptr; // Revocation list
    vec.in[1].len = 0;
    vec.in[2].data = args->ticket;
    vec.in[2].len = VirtualDisc::TicketSize;
    vec.in[3].data = tmd;
    vec.in[3].len = tmdSize;
    vec.out[0].data = &args->keyHandle;
    vec.out[0].len = sizeof(u32);
    vec.out[1].data = args + 1;
    vec.out[1].len = hashesSize;

    skipSignCheck = true;
    s32 ret = ES::sInstance->m_rm.ioctlv(ES::ESIoctl::DIVerify, vec);
    skipSignCheck = false;

    // The sectors are decrypted with the key from the ticket. Release ES's, as
    // there are few key slots. It can be allocated even if ES then failed.
    const s32 keyHandle = args->keyHandle;
    s32 destroyRet = 0;
    if (keyHandle >= 0)
        destroyRet = IOS_DestroyKey(keyHandle);
    HostFree(args);

    DiscLog::Print("ES DIVerify: %d, key %d released: %d", int(ret),
                   int(keyHandle), int(destroyRet));
    return ret;
}

// The ARM can only write whole words to MEM1, and the compiler or library
// could turn any plain loop into byte writes.
ATTRIBUTE_TARGET(arm)
ATTRIBUTE_NOINLINE
static void CopyWords(void* out, const void* in, u32 words)
{
    // clang-format off
    asm volatile(
        "1: subs %2, %2, #8\n"
        "ldmhsia %1!, {r3-r6}\n"
        "stmhsia %0!, {r3-r6}\n"
        "ldmhsia %1!, {r3-r6}\n"
        "stmhsia %0!, {r3-r6}\n"
        "bhs 1b\n"
        "adds %2, %2, #8\n"
        "beq 3f\n"
        "2: ldr r3, [%1], #4\n"
        "str r3, [%0], #4\n"
        "subs %2, %2, #1\n"
        "bne 2b\n"
        "3:\n"
        : "+r"(out), "+r"(in), "+r"(words)
        :
        : "r3", "r4", "r5", "r6", "cc", "memory");
    // clang-format on
}

static void HostCopyOut(void* out, const void* in, u32 size)
{
    CopyWords(out, in, size / 4);
}

static const VirtualDisc::Host s_host = {
    .decrypt = HostDecrypt,
    .verifyTitle = HostVerifyTitle,
    .alloc = HostAlloc,
    .free = HostFree,
    .copyOut = HostCopyOut,
};

/*
 * Commands
 */

// Log the first errors only: a game can retry one forever.
#define LOG_ERROR(...)                                                         \
    do {                                                                       \
        if (s_loggedErrors < 64) {                                             \
            s_loggedErrors++;                                                  \
            DiscLog::Print(__VA_ARGS__);                                       \
        }                                                                      \
    } while (0)

static DIError Fail(u32 error)
{
    s_error = error;
    return DIError::Drive;
}

// Address 0 is valid: it's the start of MEM1, where games want the disc ID.
static bool ValidOutput(const void* out, u32 outLen, u32 size)
{
    return aligned(out, 4) && size <= outLen;
}

static DIError WriteWords(void* out, u32 outLen, const u32* data, u32 count)
{
    if (!ValidOutput(out, outLen, count * 4))
        return DIError::Security;

    CopyWords(out, data, count);
    IOS_FlushDCache(out, count * 4);
    return DIError::OK;
}

static DIError WriteWord(void* out, u32 outLen, u32 value)
{
    return WriteWords(out, outLen, &value, 1);
}

static DIError Read(void* out, u32 outLen, u32 length, u32 wordOffset)
{
    if (!ValidOutput(out, outLen, length) || (length & 3) != 0) {
        LOG_ERROR("read refused: 0x%x bytes at 0x%x (words) to 0x%x (0x%x "
                  "bytes)",
                  unsigned(length), unsigned(wordOffset),
                  unsigned(reinterpret_cast<u32>(out)), unsigned(outLen));
        return DIError::Security;
    }

    s_readCount++;
    if (s_readCount <= 8 || (s_readCount & (s_readCount - 1)) == 0)
        DiscLog::Print("read #%u: 0x%x bytes at 0x%x (words)",
                       unsigned(s_readCount), unsigned(length),
                       unsigned(wordOffset));

    const u64 offset = u64(wordOffset) << 2;
    if (!s_disc->IsPartitionOpen()) {
        LOG_ERROR("read with no partition open");
        return Fail(ERROR_INVALID_COMMAND);
    }
    if (!s_disc->IsInPartition(offset, length)) {
        LOG_ERROR("read past the partition: 0x%x bytes at 0x%x (words)",
                  unsigned(length), unsigned(wordOffset));
        return Fail(ERROR_OUT_OF_RANGE);
    }
    if (!s_disc->ReadPartition(out, offset, length)) {
        LOG_ERROR("READ FAILED: 0x%x bytes at 0x%x (words)", unsigned(length),
                  unsigned(wordOffset));
        return Fail(ERROR_READ);
    }

    IOS_FlushDCache(out, length);
    s_lastLength = length;
    s_error = ERROR_NONE;
    return DIError::OK;
}

static DIError UnencryptedRead(void* out, u32 outLen, u32 length,
                               u32 wordOffset)
{
    if (wordOffset == PastSingleLayer || wordOffset == PastDualLayer)
        return Fail(ERROR_OUT_OF_RANGE);

    const u64 offset = u64(wordOffset) << 2;
    if (!ValidOutput(out, outLen, length) || (length & 3) != 0 ||
        offset + length > UnencryptedLimit) {
        LOG_ERROR("unencrypted read refused: 0x%x bytes at 0x%x (words) to "
                  "0x%x (0x%x bytes)",
                  unsigned(length), unsigned(wordOffset),
                  unsigned(reinterpret_cast<u32>(out)), unsigned(outLen));
        return DIError::Security;
    }

    if (!s_disc->ReadRaw(out, offset, length)) {
        LOG_ERROR("UNENCRYPTED READ FAILED: 0x%x bytes at 0x%x (words)",
                  unsigned(length), unsigned(wordOffset));
        return Fail(ERROR_READ);
    }

    IOS_FlushDCache(out, length);
    s_lastLength = length;
    s_error = ERROR_NONE;
    return DIError::OK;
}

static DIError Ioctl(DIIoctl cmd, const u32* args, void* out, u32 outLen)
{
    switch (cmd) {
    case DIIoctl::Read:
        return Read(out, outLen, args[0], args[1]);

    case DIIoctl::UnencryptedRead:
        return UnencryptedRead(out, outLen, args[0], args[1]);

    case DIIoctl::ReadDiskID:
        DiscLog::Print("read disc ID");
        return UnencryptedRead(out, outLen, sizeof(DI::DiskID), 0);

    case DIIoctl::Inquiry: {
        static const u32 info[8] = {0x00000002, 0x20060526, 0x41000000};
        return WriteWords(out, outLen, info, 8);
    }

    case DIIoctl::Reset:
    case DIIoctl::ClosePartition:
        DiscLog::Print("%s", cmd == DIIoctl::Reset ? "reset"
                                                   : "close partition");
        s_disc->ClosePartition();
        s_error = ERROR_NONE;
        return DIError::OK;

    case DIIoctl::ReadDiskBca: {
        static const u32 bca[16] = {
            0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x00000001, 0xFFFFFFFF,
        };
        return WriteWords(out, outLen, bca, 16);
    }

    // There is always a disc, and the cover never moves.
    case DIIoctl::GetCoverRegister:
    case DIIoctl::RequestDiscStatus:
    case DIIoctl::GetStatusRegister:
    case DIIoctl::GetControlRegister:
    case DIIoctl::GetDIMMBUF:
    case DIIoctl::RequestRetryNumber:
    case DIIoctl::RequestAudioStatus:
        return WriteWord(out, outLen, 0);

    case DIIoctl::GetCoverStatus:
        return WriteWord(out, outLen, 2);

    case DIIoctl::WaitForCoverClose:
        return DIError::CoverClosed;

    case DIIoctl::RequestError:
        return WriteWord(out, outLen, s_error);

    case DIIoctl::GetLength:
        return WriteWord(out, outLen, s_lastLength);

    case DIIoctl::NotifyReset:
    case DIIoctl::SetSpinupFlag:
    case DIIoctl::MaskCoverInterrupt:
    case DIIoctl::ClearCoverInterrupt:
    case DIIoctl::UnmaskStatusInterrupts:
    case DIIoctl::UnmaskCoverInterrupt:
    case DIIoctl::EnableDvdVideo:
    case DIIoctl::Seek:
    case DIIoctl::StopLaser:
    case DIIoctl::Offset:
    case DIIoctl::SetMaximumRotation:
    case DIIoctl::SerMeasControl:
    case DIIoctl::AudioStream:
    case DIIoctl::StopMotor:
    case DIIoctl::AudioBufferConfig:
        return DIError::OK;

    default:
        // DVD-Video commands and the like: not for a Wii disc
        LOG_ERROR("command 0x%02x not supported", unsigned(cmd));
        return Fail(ERROR_INVALID_COMMAND);
    }
}

static DIError OpenPartition(u32 wordOffset, IOS::Vector* tmd,
                             IOS::Vector* esError)
{
    auto error = s_disc->OpenPartition(u64(wordOffset) << 2,
                                       tmd != nullptr ? tmd->data : nullptr,
                                       tmd != nullptr ? tmd->len & ~3 : 0);
    DiscLog::Print("open partition at 0x%x (words): %d", unsigned(wordOffset),
                   int(error));

    if (tmd != nullptr && tmd->len != 0)
        IOS_FlushDCache(tmd->data, tmd->len);
    if (esError->len >= sizeof(u32))
        WriteWord(esError->data, esError->len, u32(s_disc->VerifyResult()));

    switch (error) {
    case VirtualDisc::Error::OK:
        s_error = ERROR_NONE;
        return DIError::OK;

    case VirtualDisc::Error::Verify:
    case VirtualDisc::Error::WrongKey:
        return DIError::Verify;

    default:
        return Fail(ERROR_READ);
    }
}

static DIError Ioctlv(DIIoctl cmd, const u32* args, u32 inCount, u32 outCount,
                      IOS::Vector* vec)
{
    // The ticket and certificates are always read from the disc.
    if (cmd == DIIoctl::OpenPartition && inCount == 3 && outCount == 2) {
        if (vec[3].len != 0 && !aligned(vec[3].data, 4))
            return DIError::Security;
        return OpenPartition(args[0], vec[3].len != 0 ? &vec[3] : nullptr,
                             &vec[4]);
    }

    if ((cmd == DIIoctl::OpenPartitionWithTmdAndTicket ||
         cmd == DIIoctl::OpenPartitionWithTmdAndTicketView) &&
        inCount == 4 && outCount == 1)
        return OpenPartition(args[0], nullptr, &vec[4]);

    LOG_ERROR("command 0x%02x (%u in, %u out) not supported", unsigned(cmd),
              unsigned(inCount), unsigned(outCount));
    return Fail(ERROR_INVALID_COMMAND);
}

// The first commands, to see how far CTGP-R gets. Reads have their own lines.
static void LogReply(const IOS::Request* req, s32 ret)
{
    static u32 count = 0;
    if ((req->cmd != IOS::Command::Ioctl && req->cmd != IOS::Command::Ioctlv) ||
        DIIoctl(req->ioctl.cmd) == DIIoctl::Read || count >= 80)
        return;

    // CTGP-R asks for this all the time: a good moment to write the notes.
    if (DIIoctl(req->ioctl.cmd) == DIIoctl::GetCoverStatus) {
        static u32 polls = 0, retries = 0;
        if (polls++ % 32 == 0)
            DiscLog::Flush();
        if (retries != g_sdCardRetries) {
            retries = g_sdCardRetries;
            DiscLog::Print("SD card retries: %u", unsigned(retries));
        }
        return;
    }

    count++;
    DiscLog::Print("command 0x%02x: %d", unsigned(req->ioctl.cmd), int(ret));
}

static s32 HandleRequest(IOS::Request* req)
{
    switch (req->cmd) {
    case IOS::Command::Open:
        return strcmp(req->open.path, "~dev/di") == 0 ? s32(IOSError::OK)
                                                      : s32(IOSError::NotFound);

    case IOS::Command::Close:
        return IOSError::OK;

    case IOS::Command::Ioctl:
        if (req->ioctl.in_len < sizeof(DI::DICommand) ||
            !aligned(req->ioctl.in, 4))
            return static_cast<s32>(DIError::Security);
        return static_cast<s32>(
            Ioctl(DIIoctl(req->ioctl.cmd),
                  reinterpret_cast<const u32*>(req->ioctl.in) + 1,
                  req->ioctl.io, req->ioctl.io_len));

    case IOS::Command::Ioctlv: {
        IOS::Vector* vec = req->ioctlv.vec;
        if (req->ioctlv.in_count < 1 || vec[0].len < sizeof(DI::DICommand) ||
            !aligned(vec[0].data, 4))
            return static_cast<s32>(DIError::Security);
        return static_cast<s32>(
            Ioctlv(DIIoctl(req->ioctlv.cmd),
                   reinterpret_cast<const u32*>(vec[0].data) + 1,
                   req->ioctlv.in_count, req->ioctlv.io_count, vec));
    }

    default:
        return IOSError::Invalid;
    }
}

/*
 * Start-up
 */

bool SetImagePath(const char* path, u32 length)
{
    char full[sizeof(s_path)] = {};
    if (length == 0 || length >= sizeof(full))
        return false;
    memcpy(full, path, length);

    const char* colon = strchr(full, ':');
    if (colon == nullptr || colon[1] != '/')
        return false;

    if (strncmp(full, "sd:", 3) == 0)
        s_usb = false;
    else if (strncmp(full, "usb", 3) == 0 && colon - full <= 4)
        s_usb = true;
    else
        return false;

    // The drive number goes in once the device is known.
    s_path[0] = '0';
    strcpy(s_path + 1, colon);
    return true;
}

bool IsEnabled()
{
    return s_path[0] != 0;
}

// Wait for the image's device: it may still be starting up, or not be
// connected yet. Says so on the screen if that takes long.
static void OpenImage()
{
    constexpr u32 WaitTime = 64000;
    constexpr u32 TriesBeforeError = 5000000 / WaitTime;

    FRESULT fret = FR_NOT_READY;
    for (u32 tries = 0;; tries++) {
        const u32 first = s_usb ? 1 : 0;
        const u32 last = s_usb ? DeviceMgr::BlobDevice - 1 : 0;

        for (u32 devId = first; devId <= last; devId++) {
            if (!DeviceMgr::sInstance->IsMounted(devId))
                continue;

            s_path[0] = '0' + devId;
            fret = s_disc->Open(s_path);
            if (fret == FR_OK) {
                if (tries > TriesBeforeError)
                    IPCLog::sInstance->SetLaunchState(LaunchError::OK);
                return;
            }
        }

        if (tries == TriesBeforeError) {
            DiscLog::Print("can't open %s: %d", s_path, int(fret));
            IPCLog::sInstance->SetLaunchState(LaunchError::NoDiscImage);
        }
        usleep(WaitTime);
    }
}

// Starting an IOS spins up whatever disc is in the drive. Nobody else will talk
// to the real drive, so stop it. It isn't waited for: a broken drive may never
// answer.
static void StopRealDrive()
{
    static u32 command[8] ATTRIBUTE_ALIGN(32);
    static u32 output[8] ATTRIBUTE_ALIGN(32);
    static IOS::Request request;
    auto queue = new Queue<IOS::Request*>(1); // Kept for the late reply

    const s32 fd = IOS_Open("/dev/di", 0);
    if (fd < 0)
        return;

    command[0] = u32(DIIoctl::StopMotor) << 24;
    command[1] = 0; // Don't eject
    command[2] = 0; // Don't disable the drive
    const s32 ret = IOS_IoctlAsync(
        fd, u32(DIIoctl::StopMotor), command, sizeof(command), output,
        sizeof(output), queue->id(), reinterpret_cast<IOSRequest*>(&request));
    DiscLog::Print("real drive told to stop: %d", int(ret));
}

s32 ThreadEntry([[maybe_unused]] void* arg)
{
    // The log is on the SD card, whatever the image is on.
    for (u32 i = 0; i < 16 && !DeviceMgr::sInstance->IsMounted(0); i++)
        usleep(64000);
    if (DeviceMgr::sInstance->IsMounted(0))
        DiscLog::Open(0);
    DiscLog::Print("CTGP-R disc emulation, built " __DATE__ " " __TIME__);
    DiscLog::Print("ES patches: DIVerify caller %d, title key owner %d",
                   int(esCallerPatchCount), int(esKeyPatchCount));

    StopRealDrive();

    s_disc = new VirtualDisc(&s_host);
    OpenImage();

    const DiscImage& image = s_disc->Image();
    DiscLog::Print("%s", s_path);
    DiscLog::Print("%s, %u file(s), %u MB", image.IsWBFS() ? "WBFS" : "ISO",
                   unsigned(image.PartCount()),
                   unsigned(image.FileSize() >> 20));

    Queue<IOS::Request*> queue(8);
    s32 ret = IOS_RegisterResourceManager("~dev/di", queue.id());
    DiscLog::Print("drive ready: %d", int(ret));

    IPCLog::sInstance->Notify(5);

    bool first = true;
    while (true) {
        IOS::Request* req = queue.receive();
        if (first) {
            // CTGP-R is running, so its loader has been patched.
            DiscLog::Print("first command; CTGP-R stub words were %08x %08x",
                           unsigned(Blob::s_stubWords[0]),
                           unsigned(Blob::s_stubWords[1]));
            first = false;
        }
        LoadScreen::Note(LoadScreen::Event::DriveCommand);
        if (req->cmd == IOS::Command::Ioctl &&
            DIIoctl(req->ioctl.cmd) == DIIoctl::Reset)
            LoadScreen::Note(LoadScreen::Event::DriveReset);
        ret = HandleRequest(req);
        LogReply(req, ret);
        req->reply(ret);
    }
}

} // namespace EmuDI
