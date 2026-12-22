// loadpicture_test.cpp - Checks when the loading bar is drawn on a picture
//
//   c++ -std=c++20 -DTARGET_IOS -Itests/shim -Icommon -Iios
//     tests/loadpicture_test.cpp
//
// SPDX-License-Identifier: MIT

#include <CTGP/LoadPicture.hpp>
#include <algorithm>
#include <cstdio>
#include <vector>
using namespace LoadScreen;

struct NoCache {
    static void Invalidate(void*, u32) {}
    static void Flush(void*, u32) {}
};

static constexpr u32 Stride = 320, Lines = 480, Top = 240;
static std::vector<u32> s_mem(Stride* Lines + 2, 0xABCDABCD);
static int s_failed = 0;

static void Check(bool ok, const char* what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    s_failed += !ok;
}

static void Fill(u32 value)
{
    std::fill(s_mem.begin() + 1, s_mem.end() - 1, value);
}

static bool HasBar(u32 filled)
{
    for (u32 y = 0; y < LoadBar::Height; y++)
        for (u32 x = 0; x < LoadBar::Width; x++)
            if (s_mem[1 + (Top + y) * Stride + LoadBar::Left + x] !=
                LoadBar::Pixel(x, y, filled))
                return false;
    return true;
}

int main()
{
    Caption caption = {};
    for (u32 i = 0; i < sizeof(caption.bits); i++)
        caption.bits[i / 14][i % 14] = i * 37;
    auto make = [&] {
        Picture<NoCache> p;
        p.pixels = &s_mem[1];
        p.stride = Stride;
        p.lines = Lines;
        p.top = Top;
        p.caption = &caption;
        return p;
    };

    using Result = Picture<NoCache>::Result;
    // A few calls, as not all of the bar is checked at once
    auto show = [](auto& p, u32 filled) {
        Result r = Result::Other;
        for (u32 i = 0; i < LoadBar::Height; i++)
            r = p.Show(filled);
        return r;
    };

    auto p = make();
    Fill(0);
    Check(p.Show(10) == Result::Shown && HasBar(10), "draws on an empty picture");
    Check(std::count(s_mem.begin(), s_mem.end(), 0u) == 0, "no green left");
    Check(p.Show(20) == Result::Shown && HasBar(20), "moves on");
    std::fill_n(s_mem.begin() + 1, Stride * 250, 0);
    Check(show(p, 30) == Result::Shown && HasBar(30) &&
              std::count(s_mem.begin(), s_mem.end(), 0u) == 0,
          "repairs a part that was cleared");
    bool all = true;
    for (u32 i = 0; i < 1000; i++) {
        Fill(LoadBar::Black);
        all &= p.Show(40) == Result::Shown && HasBar(40);
    }
    Check(all, "back on every black frame at the first call");

    p = make();
    Fill(0);
    s_mem[1 + 5 * Stride + 7] = 0x12345678;
    auto before = s_mem;
    Check(show(p, 10) == Result::Other && s_mem == before,
          "leaves any other picture alone");

    // Something 12 lines high, anywhere, also over the bar
    all = true;
    for (u32 y = 0; y + 12 <= Lines; y++) {
        p = make();
        Fill(LoadBar::Black);
        show(p, 10);
        Fill(LoadBar::Black);
        for (u32 i = 0; i < 12; i++)
            s_mem[1 + (y + i) * Stride + 90] = 0x5C807380;
        before = s_mem;
        all &= show(p, 11) == Result::Other && s_mem == before;
    }
    Check(all, "stops for a frame with anything on it");

    p = make();
    u32 draws = 0;
    for (u32 i = 0; i < 100; i++) {
        Fill(0);
        draws += p.Show(10) == Result::Shown;
    }
    Check(draws == 20, "gives up if it's always cleared to green");
    Check(s_mem.front() == 0xABCDABCD && s_mem.back() == 0xABCDABCD,
          "stays inside the picture");
    puts(s_failed ? "FAILED" : "PASS");
    return s_failed != 0;
}
