// LoadPicture.hpp - A picture with the loading bar on it
//
// SPDX-License-Identifier: MIT

#pragma once

#include <System/LoadBar.hpp>

namespace LoadScreen
{

// "Loading CTGP-R", as drawn by the launcher
struct Caption {
    // In words and lines. Whole cache lines, like the bar.
    static constexpr u32 Left = 104;
    static constexpr u32 Width = 112;
    static constexpr u32 Top = 192;
    static constexpr u32 Height = 32;
    static constexpr u32 White = 0xEB7FEB7F;

    u8 bits[Height][Width / 8];

    u32 Pixel(u32 x, u32 y) const
    {
        return bits[y][x / 8] & (0x80 >> (x % 8)) ? White : LoadBar::Black;
    }
};

// The picture belongs to CTGP-R, or may at any time, so it's only drawn on
// while it's empty but for what was drawn here.
//
// Cache: static void Invalidate(void*, u32), static void Flush(void*, u32)
template <class Cache> class Picture
{
public:
    u32* pixels = nullptr;
    u32 stride = 0; // In words
    u32 lines = 0;
    u32 top = 0; // Of the bar
    const Caption* caption = nullptr;

    // Say that the bar is already there
    void SetDrawn(u32 filled)
    {
        m_drawn = true;
        m_filled = filled;
    }

    bool IsBlack()
    {
        return Look(QuickLookLines) == Content::Black &&
               Look(1) == Content::Black;
    }

    enum class Result {
        Shown,
        Other, // Something else is on the picture
        GaveUp,
    };

    // CTGP-R draws black frames for much of the time. Each is on the screen
    // only after it's complete, so if this is called often enough, the bar is
    // back on it by then. The checks have to be quick for that.
    Result Show(u32 filled)
    {
        if (m_drawn && IsIntact()) {
            if (filled != m_filled)
                DrawBar(filled);
            return Result::Shown;
        }
        m_drawn = false;

        Content content = Look(QuickLookLines);
        if (content == Content::Other)
            return Result::Other;
        if (content == Content::Green) {
            // This writes to all of it, so be sure
            content = Look(1);
            if (content == Content::Other)
                return Result::Other;
            if (m_clears >= MaxClears)
                return Result::GaveUp;
            m_clears++;
            Clear();
        }
        DrawCaption();
        DrawBar(filled);
        m_drawn = true;
        return Result::Shown;
    }

private:
    static constexpr u32 MaxClears = 20;
    // Less than the height of any text
    static constexpr u32 QuickLookLines = 11;

    enum class Content {
        Green, // Zeros, at least in part
        Black,
        Other,
    };

    u32* Line(u32 y, u32 left)
    {
        return pixels + y * stride + left;
    }

    bool IsIntact()
    {
        // A few lines, others each time
        constexpr u32 Checks = 3;
        m_check++;
        for (u32 i = 0; i < Checks; i++) {
            const u32 y = (m_check + i * 7) % LoadBar::Height;
            u32* line = Line(top + y, LoadBar::Left);
            Cache::Invalidate(line, LoadBar::Width * 4);
            for (u32 x = 0; x < LoadBar::Width; x++) {
                if (line[x] != LoadBar::Pixel(x, y, m_filled))
                    return false;
            }
        }
        return true;
    }

    Content Look(u32 step)
    {
        bool green = false;
        for (u32 y = 0; y < lines; y += step) {
            u32* line = Line(y, 0);
            Cache::Invalidate(line, stride * 4);
            for (u32 x = 0; x < stride; x++) {
                const u32 pixel = line[x];
                if (pixel == LoadBar::Black)
                    continue;
                if (pixel == 0)
                    green = true;
                else if (!IsOurs(x, y, pixel))
                    return Content::Other;
            }
        }
        return green ? Content::Green : Content::Black;
    }

    // Left over from here, when only a part was cleared
    bool IsOurs(u32 x, u32 y, u32 pixel) const
    {
        if (y - top < LoadBar::Height &&
            x - LoadBar::Left < LoadBar::Width)
            return pixel == LoadBar::White || pixel == LoadBar::Blue;
        if (y - Caption::Top < Caption::Height &&
            x - Caption::Left < Caption::Width)
            return pixel ==
                       caption->Pixel(x - Caption::Left, y - Caption::Top) &&
                   pixel == Caption::White;
        return false;
    }

    void Clear()
    {
        for (u32 y = 0; y < lines; y++) {
            u32* line = Line(y, 0);
            for (u32 x = 0; x < stride; x++)
                line[x] = LoadBar::Black;
            Cache::Flush(line, stride * 4);
        }
    }

    void DrawCaption()
    {
        for (u32 y = 0; y < Caption::Height; y++) {
            u32* line = Line(Caption::Top + y, Caption::Left);
            for (u32 x = 0; x < Caption::Width; x++)
                line[x] = caption->Pixel(x, y);
            Cache::Flush(line, Caption::Width * 4);
        }
    }

    void DrawBar(u32 filled)
    {
        for (u32 y = 0; y < LoadBar::Height; y++) {
            u32* line = Line(top + y, LoadBar::Left);
            for (u32 x = 0; x < LoadBar::Width; x++)
                line[x] = LoadBar::Pixel(x, y, filled);
            Cache::Flush(line, LoadBar::Width * 4);
        }
        m_filled = filled;
    }

    bool m_drawn = false;
    u32 m_filled = 0;
    u32 m_clears = 0;
    u32 m_check = 0;
};

} // namespace LoadScreen
