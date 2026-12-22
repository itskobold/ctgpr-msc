// LoadScreen.cpp - Keeps the loading bar going while CTGP-R starts
//
// SPDX-License-Identifier: MIT

#include "LoadScreen.hpp"
#include "LoadPicture.hpp"
#include <EmuDI/DiscLog.hpp>
#include <IOS/Syscalls.h>
#include <System/Hollywood.hpp>
#include <System/OS.hpp>

namespace LoadScreen
{

using namespace LoadBar;

static volatile u32 s_stage = 0;

void Note(Event event)
{
    static constexpr Event Expected[Progress::StageCount - 1] = {
        Event::ESCommand,  Event::DriveCommand, Event::DriveReset,
        Event::ESCommand,  Event::DriveReset,
    };
    const u32 stage = s_stage;
    if (stage < Progress::StageCount - 1 && event == Expected[stage])
        s_stage = stage + 1;
}

struct IOSCache {
    static void Invalidate(void* data, u32 length)
    {
        IOS_InvalidateDCache(data, length);
    }
    static void Flush(void* data, u32 length)
    {
        IOS_FlushDCache(data, length);
    }
};

static Info s_info;
static Caption s_caption;

// The launcher's picture, then the two that CTGP-R switches between
static Picture<IOSCache> s_own;
static Picture<IOSCache> s_pictures[2];
static u32 s_pictureCount = 0;

static void SetUp(Picture<IOSCache>& picture, u32 addr)
{
    picture.pixels = reinterpret_cast<u32*>(addr);
    picture.stride = s_info.stride / 4;
    picture.lines = s_info.lines;
    picture.top = s_info.top;
    picture.caption = &s_caption;
}

static void ReadCaption()
{
    for (u32 y = 0; y < Caption::Height; y++) {
        u32* line = s_own.pixels + (Caption::Top + y) * s_own.stride +
                    Caption::Left;
        IOS_InvalidateDCache(line, Caption::Width * 4);
        for (u32 x = 0; x < Caption::Width; x++) {
            if (line[x] == Caption::White)
                s_caption.bits[y][x / 8] |= 0x80 >> (x % 8);
        }
    }
}

// libogc keeps copies of the video interface's registers in MEM1. CTGP-R's have
// the same timing as the launcher's. Starts at HTR0, which is at 0x04.
static bool IsRegisters(const u16* regs)
{
    return regs[0] == u16(s_info.timing[0] >> 16) &&
           regs[1] == u16(s_info.timing[0]) &&
           regs[2] == u16(s_info.timing[1] >> 16) &&
           regs[3] == u16(s_info.timing[1]);
}

// Returns false if they aren't CTGP-R's, but left over from the launcher
static bool AddPicture(const u16* regs)
{
    // TFBL, at 0x1C
    const u32 value = u32(regs[12]) << 16 | regs[13];
    u32 addr = value & 0xFFFFFF;
    if (value & 0x10000000)
        addr <<= 5;

    // CTGP-R's are near the end of MEM1
    if (addr < 0x01000000 || (addr & 31) != 0 ||
        addr + s_info.stride * s_info.lines > 0x01800000)
        return false;
    for (u32 i = 0; i < s_pictureCount; i++) {
        if (s_pictures[i].pixels == reinterpret_cast<u32*>(addr))
            return true;
    }
    if (s_pictureCount == 2)
        return true;
    SetUp(s_pictures[s_pictureCount++], addr);
    DiscLog::Print("CTGP-R's picture at %x", unsigned(addr));
    return true;
}

// As found in CTGP-R 1.03.1196
static constexpr u32 KnownCopies[] = {0xCFB864, 0xCFB8DC};
static constexpr u32 KnownPictures[] = {0x1440000, 0x14D6800};

static bool CheckCopy(u32 addr)
{
    IOS_InvalidateDCache(reinterpret_cast<void*>(addr & ~31), 64);
    auto regs = reinterpret_cast<const u16*>(addr);
    return IsRegisters(regs) && AddPicture(regs);
}

// Called often, so it only does a bit of the work each time
static void FindPictures()
{
    static u32 foundCopy = 0;

    if (s_pictureCount == 2)
        return;

    for (u32 addr : KnownCopies)
        CheckCopy(addr);
    if (foundCopy != 0)
        CheckCopy(foundCopy);

    if (s_pictureCount == 1 &&
        s_pictures[0].pixels == reinterpret_cast<u32*>(KnownPictures[0])) {
        // The other one is only in the registers once it's on the screen
        SetUp(s_pictures[s_pictureCount++], KnownPictures[1]);
    }
    if (s_pictureCount != 0)
        return;

    // The registers may be in the PowerPC's cache only. Nothing but a picture
    // is all black.
    for (u32 addr : KnownPictures) {
        SetUp(s_pictures[0], addr);
        if (s_pictures[0].IsBlack()) {
            SetUp(s_pictures[0], KnownPictures[0]);
            SetUp(s_pictures[1], KnownPictures[1]);
            s_pictureCount = 2;
            DiscLog::Print("CTGP-R's picture at %x is black", unsigned(addr));
            return;
        }
    }

    // Another version of CTGP-R: look through MEM1
    constexpr u32 Start = 0x4000;
    constexpr u32 End = 0x01800000 - 0x40;
    constexpr u32 PartSize = 0x40000;
    static u32 next = Start;
    const u32 partEnd = next + PartSize < End ? next + PartSize : End;
    for (; next < partEnd; next += 2) {
        auto regs = reinterpret_cast<const u16*>(next);
        if (IsRegisters(regs) && AddPicture(regs)) {
            foundCopy = next;
            return;
        }
    }
    if (next >= End)
        next = Start;
}

s32 ThreadEntry([[maybe_unused]] void* arg)
{
    constexpr u32 TicksPerMs = 1898;
    constexpr u32 TickTime = 4; // ms, a quarter of a frame
    constexpr u32 SearchTickTime = 12; // ms
    constexpr u32 LongestEnd = 8000; // ms
    constexpr u32 MaxTime = 60000; // ms

    auto shared = reinterpret_cast<Info*>(InfoAddr);
    IOS_InvalidateDCache(shared, sizeof(Info));
    s_info = *shared;
    if (s_info.magic != InfoMagic || s_info.stride < 640 * 2 ||
        s_info.stride > 720 * 2 || (s_info.stride & 31) != 0 ||
        s_info.lines > 576 || s_info.top + Height > s_info.lines ||
        s_info.lines * s_info.stride > ScreenMaxSize)
        return 0;
    shared->magic = 0;
    IOS_FlushDCache(shared, sizeof(Info));

    SetUp(s_own, ScreenAddr);
    s_own.SetDrawn(Progress::StartSteps);
    ReadCaption();

    u32 filled = Progress::StartSteps;
    u32 stage = 0;
    u32 stageStart = ACRReadTrusted(ACRReg::TIMER);
    const u32 start = stageStart;

    while (true) {
        usleep((s_pictureCount != 0 ? TickTime : SearchTickTime) * 1000);

        const u32 now = ACRReadTrusted(ACRReg::TIMER);
        if ((now - start) / TicksPerMs > MaxTime)
            break;
        if (stage != s_stage) {
            stage = s_stage;
            stageStart = now;
        }
        const u32 next =
            Progress::Filled(stage, (now - stageStart) / TicksPerMs);
        if (next > filled)
            filled = next;

        // The launcher's libogc has its own copies until CTGP-R starts
        if (stage != 0)
            FindPictures();

        using Result = Picture<IOSCache>::Result;
        u32 other = 0;
        if (s_pictureCount == 0) {
            s_own.Show(filled);
        } else {
            for (u32 i = 0; i < s_pictureCount; i++)
                other += s_pictures[i].Show(filled) == Result::Other;
        }

        // The end, once the menu is on the screen
        if (stage == Progress::StageCount - 1 &&
            ((other != 0 && other == s_pictureCount) ||
             (now - stageStart) / TicksPerMs > LongestEnd))
            break;
    }

    DiscLog::Print("loading bar done, stage %u", unsigned(stage));
    return 0;
}

} // namespace LoadScreen
