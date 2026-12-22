// LoadBar.hpp - Loading bar, drawn by the launcher and then by our IOS module
//
// SPDX-License-Identifier: MIT

#pragma once

#include <System/Types.h>

// The launcher's picture stays on the screen while CTGP-R starts, until CTGP-R
// sets up its own, which is empty at first. The PowerPC is CTGP-R's by then, so
// our IOS module, which sees how far it is, keeps drawing the bar on both.
namespace LoadBar
{

// Physical address, at the end of the MEM2 that programs can use. Out of the
// way of what CTGP-R loads first.
constexpr u32 ScreenAddr = 0x13300000;
constexpr u32 ScreenMaxSize = 0xB8000;
constexpr u32 InfoAddr = ScreenAddr + ScreenMaxSize;
constexpr u32 InfoMagic = 0x4C424152; // "LBAR"

struct Info {
    u32 magic;
    u32 stride; // Bytes per line
    u32 lines;
    u32 top; // First line of the bar
    u32 timing[2]; // The video interface's horizontal timing
    u32 pad[2];
};

// In words, which are two pixels. The left edge and the width are whole cache
// lines, so nothing else shares them.
constexpr u32 Left = 56;
constexpr u32 Width = 208;
constexpr u32 Height = 20;
constexpr u32 Border = 1; // Words; twice as many lines
constexpr u32 Steps = Width - Border * 4;

constexpr u32 Black = 0x10801080;
constexpr u32 White = 0xEB80EB80;
constexpr u32 Blue = 0x8AB88A4F;

// The word at (x, y) of a bar with this many steps filled
constexpr u32 Pixel(u32 x, u32 y, u32 filled)
{
    if (x < Border || x >= Width - Border || y < Border * 2 ||
        y >= Height - Border * 2)
        return White;
    if (x < Border * 2 || x >= Width - Border * 2 || y < Border * 4 ||
        y >= Height - Border * 4)
        return Black;
    return x - Border * 2 < filled ? Blue : Black;
}

inline volatile u32* Line(u32 screen, u32 stride, u32 top, u32 y)
{
    return reinterpret_cast<volatile u32*>(
               static_cast<unsigned long>(screen + (top + y) * stride)) +
           Left;
}

// How far along the start is, from the events that the IOS module sees and the
// time each part took on the console
class Progress
{
public:
    static constexpr u32 StageCount = 6;
    // Milliseconds. The last stage is the end.
    static constexpr u32 StageTime[StageCount] = {4400, 4100, 2000,
                                                  5600, 6700, 0};
    static constexpr u32 TotalTime = 22800;
    // Shown by the launcher before the IOS module takes over
    static constexpr u32 StartSteps = Steps / 20;

    // Never goes back, and waits near the end of a stage that takes longer
    static constexpr u32 Filled(u32 stage, u32 timeInStage)
    {
        if (stage >= StageCount - 1)
            return Steps;
        u32 done = 0;
        for (u32 i = 0; i < stage; i++)
            done += StageTime[i];
        const u32 limit = StageTime[stage] / 20 * 19;
        done += timeInStage < limit ? timeInStage : limit;
        return StartSteps + (Steps - StartSteps) * done / TotalTime;
    }
};

} // namespace LoadBar
