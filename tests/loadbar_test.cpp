// loadbar_test.cpp - Checks the loading bar's shape and progress
//
//   c++ -std=c++20 -DTARGET_IOS -Itests/shim -Icommon tests/loadbar_test.cpp
//
// SPDX-License-Identifier: MIT

#include <System/LoadBar.hpp>
#include <cstdio>
using namespace LoadBar;

int main()
{
    u32 total = 0, last = Progress::StartSteps;
    for (u32 s = 0; s < Progress::StageCount; s++) {
        for (u32 t = 0; t < 30000; t += 100) {
            const u32 f = Progress::Filled(s, t);
            if (f < last || f > Steps) {
                printf("FAIL: stage %u, %u ms: %u after %u\n", s, t, f, last);
                return 1;
            }
            last = f;
        }
        total += Progress::StageTime[s];
        printf("stage %u ends at %u%%\n", s, last * 100 / Steps);
    }
    if (total != Progress::TotalTime || last != Steps || Left * 4 % 32 ||
        Width * 4 % 32 || ScreenMaxSize < 640 * 2 * 574) {
        puts("FAIL: sizes");
        return 1;
    }
    for (u32 y = 0; y < Height; y += 2) {
        for (u32 x = 0; x < Width; x += 3) {
            const u32 p = Pixel(x, y, Steps / 2);
            putchar(p == White ? '#' : p == Blue ? '=' : ' ');
        }
        putchar('\n');
    }
    puts("PASS");
}
