// DiscLog.cpp - Log for the disc emulation, kept on the SD card
//
// SPDX-License-Identifier: MIT

#include "DiscLog.hpp"
#include <FAT/ff.h>
#include <System/Util.h>
#ifdef __arm__
#include <System/Hollywood.hpp>
#include <System/OS.hpp>
#else
struct Mutex {
    void lock()
    {
    }
    void unlock()
    {
    }
};
#endif
#include <cstdio>
#include <cstring>
#include <stdarg.h>

#ifdef __arm__
// Newlib's integer-only version, without 50 KB of floating point code. The
// strict C++ modes hide its declaration.
extern "C" int vsniprintf(char*, size_t, const char*, va_list);
extern "C" int sniprintf(char*, size_t, const char*, ...);
#else
#define vsniprintf vsnprintf
#define sniprintf snprintf
#endif

namespace DiscLog
{

static constexpr u32 SectorSize = 512;

static FIL s_file;
static DWORD s_linkMap[32];
static bool s_open = false;
static u32 s_sector = 0;
static u32 s_pos = 0;
static Mutex* s_mutex = nullptr;
static bool s_dirty = false;

static void PrintLocked(const char* format, ...)
    __attribute__((format(printf, 1, 2)));
static char s_buffer[SectorSize] ATTRIBUTE_ALIGN(32);

static bool WriteSector()
{
    // Whole, aligned sectors go straight to the disk. The file is never synced
    // or closed, which is what would update its directory entry.
    UINT written = 0;
    return f_lseek(&s_file, s_sector * SectorSize) == FR_OK &&
           f_write(&s_file, s_buffer, SectorSize, &written) == FR_OK &&
           written == SectorSize;
}

static void ClearBuffer()
{
    memset(s_buffer, ' ', SectorSize);
    s_buffer[SectorSize - 1] = '\n';
    s_pos = 0;
}

void Open(u32 devId)
{
    if (s_open)
        return;

    char path[] = "0:/ctgpr-disc.log";
    path[0] = '0' + devId;
    if (f_open(&s_file, path, FA_READ | FA_WRITE) != FR_OK)
        return;

    s_file.cltbl = s_linkMap;
    s_linkMap[0] = sizeof(s_linkMap) / sizeof(s_linkMap[0]);
    if (f_size(&s_file) < SectorSize ||
        f_lseek(&s_file, CREATE_LINKMAP) != FR_OK) {
        f_close(&s_file);
        return;
    }

    // Blank the previous log, which ends at the first blank sector
    const u32 sectors = f_size(&s_file) / SectorSize;
    for (s_sector = 0; s_sector < sectors; s_sector++) {
        UINT read = 0;
        if (f_lseek(&s_file, s_sector * SectorSize) != FR_OK ||
            f_read(&s_file, s_buffer, SectorSize, &read) != FR_OK)
            return;
        if (s_buffer[0] == ' ')
            break;
        ClearBuffer();
        if (!WriteSector())
            return;
    }
    ClearBuffer();
    s_sector = 0;
    s_mutex = new Mutex;
    s_open = true;
}

// Milliseconds; starts again after about 37 minutes
static u32 Now()
{
#ifdef __arm__
    return ACRReadTrusted(ACRReg::TIMER) / 1898;
#else
    return 0;
#endif
}

// Consecutive card transfers are joined
struct Transfer {
    u32 sector;
    u32 count;
    u32 requests;
    u32 start;
    u32 end;
    bool write;
    bool ok;
};
static constexpr u32 TransferCount = 256;
static constexpr u32 OpenCount = 32;
static constexpr u32 JoinGap = 50; // ms
static Transfer s_transfers[TransferCount];
static volatile u32 s_transferEnd = 0;
static u32 s_transferStart = 0;
static char s_opens[OpenCount][40];
static u32 s_openTimes[OpenCount];
static volatile u32 s_openEnd = 0;
static u32 s_openStart = 0;

// Called from the kernel
void NoteOpen(const char* path)
{
    char* out = s_opens[s_openEnd % OpenCount];
    u32 i = 0;
    for (; i < sizeof(s_opens[0]) - 1 && path[i] != 0; i++)
        out[i] = path[i];
    out[i] = 0;
    s_openTimes[s_openEnd % OpenCount] = Now();
    s_openEnd = s_openEnd + 1;
}

void NoteTransfer(bool write, u32 sector, u32 count, bool ok)
{
    const u32 now = Now();
    if (s_transferEnd != s_transferStart) {
        Transfer& last = s_transfers[(s_transferEnd - 1) % TransferCount];
        if (last.write == write && last.ok == ok &&
            last.sector + last.count == sector && now - last.end < JoinGap) {
            last.count += count;
            last.requests++;
            last.end = now;
            return;
        }
    }
    s_transfers[s_transferEnd % TransferCount] = {sector, count, 1,
                                                  now,    now,   write,
                                                  ok};
    s_transferEnd = s_transferEnd + 1;

    // Called with no locks held, so this can write
    if (s_transferEnd - s_transferStart > TransferCount * 3 / 4)
        Flush();
}

void Flush()
{
    if (!s_open)
        return;

    s_mutex->lock();
    if (s_openEnd - s_openStart > OpenCount)
        s_openStart = s_openEnd - OpenCount;
    while (s_openStart != s_openEnd) {
        PrintLocked("  open %u %s",
                    unsigned(s_openTimes[s_openStart % OpenCount]),
                    s_opens[s_openStart % OpenCount]);
        s_openStart++;
    }

    if (s_transferEnd - s_transferStart > TransferCount) {
        PrintLocked("(%u transfers not listed)",
                    unsigned(s_transferEnd - s_transferStart - TransferCount));
        s_transferStart = s_transferEnd - TransferCount;
    }
    while (s_transferStart != s_transferEnd) {
        const Transfer t = s_transfers[s_transferStart % TransferCount];
        s_transferStart++;
        PrintLocked("  %c %u-%u %x+%x in %u%s", t.write ? 'W' : 'R',
                    unsigned(t.start), unsigned(t.end), unsigned(t.sector),
                    unsigned(t.count), unsigned(t.requests),
                    t.ok ? "" : " FAILED");
    }
    if (s_open && s_dirty) {
        s_dirty = false;
        if (!WriteSector())
            s_open = false;
    }
    s_mutex->unlock();
}

static void VPrintLocked(const char* format, va_list args)
{
    if (!s_open)
        return;

    char line[160];
    const int start = sniprintf(line, 16, "%u ", unsigned(Now()));
    int len = vsniprintf(line + start, sizeof(line) - 1 - start, format, args);
    if (len <= 0)
        return;
    len += start;
    if (len > int(sizeof(line)) - 2)
        len = sizeof(line) - 2;
    line[len++] = '\n';

    if (s_pos + len > SectorSize - 1) {
        if ((s_sector + 2) * SectorSize > f_size(&s_file)) {
            s_open = false; // Full
            return;
        }
        if (s_dirty && !WriteSector()) {
            s_open = false;
            return;
        }
        s_sector++;
        ClearBuffer();
    }

    memcpy(s_buffer + s_pos, line, len);
    s_pos += len;
    s_dirty = true;
}

static void PrintLocked(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    VPrintLocked(format, args);
    va_end(args);
}

void Print(const char* format, ...)
{
    if (!s_open)
        return;

    va_list args;
    va_start(args, format);
    s_mutex->lock();
    VPrintLocked(format, args);
    s_mutex->unlock();
    va_end(args);
}

} // namespace DiscLog
