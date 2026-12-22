// readahead_test.cpp - Checks ReadAhead against a plain card
//
//   c++ -std=c++20 -DTARGET_IOS -Itests/shim -Iios -Icommon
//     tests/readahead_test.cpp
//
// SPDX-License-Identifier: MIT

#include <Disk/ReadAhead.hpp>
#include <cstdio>
#include <cstdlib>
#include <vector>

static constexpr u32 CardSectors = 4096;
static std::vector<u8> s_card(CardSectors * 512);
static u32 s_reads, s_failEvery;

static bool ReadCard(u32 sector, u32 count, void* data)
{
    s_reads++;
    if (s_failEvery != 0 && s_reads % s_failEvery == 0) {
        memset(data, 0xEE, count * 512); // A failed read may leave anything
        return false;
    }
    if (sector + count > CardSectors)
        return false;
    memcpy(data, &s_card[sector * 512], count * 512);
    return true;
}

int main()
{
    for (auto& b : s_card)
        b = rand();

    static u8 buffer[ReadAhead::BufferSectors * 512];
    static u8 data[128 * 512];
    ReadAhead ahead(buffer);
    u32 pos = 0, hits = 0;

    for (u32 i = 0; i < 2000000; i++) {
        s_failEvery = i > 1000000 ? 7 : 0;
        if (rand() % 20 == 0)
            pos = rand() % CardSectors;
        u32 count = rand() % 8 ? 8 : 1 + rand() % 100;
        if (pos + count > CardSectors) {
            pos = 0;
            continue;
        }

        if (rand() % 30 == 0) {
            for (u32 j = 0; j < count * 512; j += 64)
                s_card[pos * 512 + j] = rand();
            ahead.Invalidate();
        } else if (ahead.Read(pos, count, data, ReadCard)) {
            hits++;
            if (memcmp(data, &s_card[pos * 512], count * 512) != 0) {
                printf("FAIL at %u+%u\n", pos, count);
                return 1;
            }
        }
        pos += count;
    }

    s_failEvery = 0;
    s_reads = 0;
    ahead.Invalidate();
    for (pos = 0; pos < CardSectors; pos += 8)
        if (!ahead.Read(pos, 8, data, ReadCard))
            s_reads++;
    printf("PASS, %u served; a scan of %u small reads took %u\n", hits,
           CardSectors / 8, s_reads);
    return 0;
}
