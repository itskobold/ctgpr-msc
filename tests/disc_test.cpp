// disc_test.cpp - Runs the disc image code on a computer
//
// usage: disc_test <FAT image> <path in it> < commands > data
//   raw <offset> <length>    unencrypted disc data
//   open <offset>            open a partition
//   part <offset> <length>   decrypted partition data
//   log <text>               write a line to the log file
// Numbers are bytes, in hex. Data is written as is; a failure as "FAIL".
//
// To build on a Mac, from the top folder:
//   F="-DTARGET_IOS -Itests/shim -Iios -Icommon"
//   cc -w $F -c ios/FAT/ff.c ios/FAT/ffunicode.c
//   EMU=ios/EmuDI
//   c++ -std=c++20 $F tests/disc_test.cpp $EMU/{DiscImage,VirtualDisc,DiscLog}.cpp ff.o ffunicode.o
//
// SPDX-License-Identifier: MIT

#include <CommonCrypto/CommonCryptor.h>
#include <EmuDI/DiscLog.hpp>
#include <EmuDI/VirtualDisc.hpp>
#include <FAT/diskio.h>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>

static FILE* s_disk;
static unsigned s_reads, s_writes;
static LBA_t s_lowestWrite = ~LBA_t(0);

extern "C" {
DSTATUS disk_initialize(BYTE)
{
    return 0;
}
DSTATUS disk_status(BYTE)
{
    return 0;
}
DRESULT disk_read(BYTE, BYTE* buff, LBA_t sector, UINT count)
{
    s_reads++;
    fseeko(s_disk, off_t(sector) * 512, SEEK_SET);
    return fread(buff, 512, count, s_disk) == count ? RES_OK : RES_ERROR;
}
DRESULT disk_write(BYTE, const BYTE* buff, LBA_t sector, UINT count)
{
    s_writes++;
    if (sector < s_lowestWrite)
        s_lowestWrite = sector;
    fseeko(s_disk, off_t(sector) * 512, SEEK_SET);
    return fwrite(buff, 512, count, s_disk) == count ? RES_OK : RES_ERROR;
}
DRESULT disk_ioctl(BYTE, BYTE, void*)
{
    return RES_OK;
}
DWORD get_fattime()
{
    return 0;
}
void* ff_memalloc(UINT size)
{
    return malloc(size);
}
void ff_memfree(void* ptr)
{
    free(ptr);
}
int ff_cre_syncobj(BYTE, FF_SYNC_t* sobj)
{
    *sobj = nullptr;
    return 1;
}
int ff_req_grant(FF_SYNC_t)
{
    return 1;
}
void ff_rel_grant(FF_SYNC_t)
{
}
int ff_del_syncobj(FF_SYNC_t)
{
    return 1;
}
}

static bool IsAligned(const void* ptr, unsigned align)
{
    return (reinterpret_cast<uintptr_t>(ptr) & (align - 1)) == 0;
}

static bool Decrypt(const u8* key, u8* iv, const void* in, u32 size, void* out)
{
    // The hardware engine needs these
    assert(IsAligned(key, 16) && IsAligned(iv, 16) && IsAligned(in, 16) &&
           IsAligned(out, 16) && size % 16 == 0 && size < 0x10000);
    size_t moved = 0;
    return CCCrypt(kCCDecrypt, kCCAlgorithmAES, 0, key, 16, iv, in, size, out,
                   size, &moved) == kCCSuccess &&
           moved == size;
}

static s32 Verify(const void*, const void* tmd, u32, const void* certs, u32)
{
    assert(IsAligned(tmd, 16) && IsAligned(certs, 16));
    return 0;
}

static void* Alloc(u32 size)
{
    return aligned_alloc(32, (size + 31) & ~31);
}

static void CopyOut(void* out, const void* in, u32 size)
{
    assert(IsAligned(in, 4) && size % 4 == 0);
    memcpy(out, in, size);
}

static const VirtualDisc::Host s_host = {Decrypt, Verify, Alloc, free, CopyOut};

int main(int argc, char** argv)
{
    if (argc != 3 || (s_disk = fopen(argv[1], "r+b")) == nullptr)
        return 2;

    static FATFS fs;
    assert(f_mount(&fs, "0:", 1) == FR_OK);
    DiscLog::Open(0);

    VirtualDisc disc(&s_host);
    FRESULT fret = disc.Open(argv[2]);
    if (fret != FR_OK) {
        fprintf(stderr, "open failed: %d\n", fret);
        return 1;
    }

    char line[256];
    while (fgets(line, sizeof(line), stdin) != nullptr) {
        unsigned long long offset = 0;
        unsigned length = 0;
        bool ok = false;
        u8* data = nullptr;

        if (strncmp(line, "log ", 4) == 0) {
            line[strcspn(line, "\n")] = 0;
            DiscLog::Print("%s", line + 4);
            continue;
        }
        if (sscanf(line, "open %llx", &offset) == 1) {
            ok = disc.OpenPartition(offset, nullptr, 0) ==
                 VirtualDisc::Error::OK;
        } else if (sscanf(line, "raw %llx %x", &offset, &length) == 2) {
            data = new u8[length];
            ok = disc.ReadRaw(data, offset, length);
        } else if (sscanf(line, "part %llx %x", &offset, &length) == 2) {
            data = new u8[length];
            ok = disc.ReadPartition(data, offset, length);
        }

        if (ok)
            fwrite(data, 1, length, stdout);
        else
            fwrite("FAIL", 1, 4, stdout);
        delete[] data;
    }

    fprintf(stderr, "%s, %u file(s), %llu bytes; %u disk reads, %u writes",
            disc.Image().IsWBFS() ? "WBFS" : "ISO", disc.Image().PartCount(),
            (unsigned long long)disc.Image().FileSize(), s_reads, s_writes);
    fprintf(stderr, " (lowest sector %llu)\n",
            (unsigned long long)(s_writes ? s_lowestWrite : 0));
    fclose(s_disk);
    return 0;
}
