// BasicUI.cpp - Simple text-based UI
//   Written by Palapeli
//
// SPDX-License-Identifier: MIT

#include "BasicUI.hpp"
#include <Main/LaunchState.hpp>
#include <Main/Saoirse.hpp>
#include <System/LoadBar.hpp>
#include <UI/Input.hpp>
#include <UI/debugPrint.h>
#include <cstdio>
#include <cstdlib>
LIBOGC_SUCKS_BEGIN
#include <ogc/consol.h>
#include <ogc/machine/processor.h>
#include <ogc/system.h>
#include <wiiuse/wpad.h>
LIBOGC_SUCKS_END

BasicUI* BasicUI::sInstance;

struct OptionDisplay {
    const char* title;
    BasicUI::OptionType type;
};

OptionDisplay options[] = {
    {
        "Exit",
        BasicUI::OptionType::Exit,
    },
};

BasicUI::BasicUI()
{
    m_rmode = nullptr;

#ifndef NDEBUG
    m_xfbConsole = nullptr;
#endif

    m_xfbUI = nullptr;
}

void BasicUI::InitVideo()
{
    // Initialize video.
    VIDEO_Init();

    // Get preferred video mode.
    m_rmode = VIDEO_GetPreferredMode(NULL);

    // Allocate framebuffers.
#ifndef NDEBUG
    m_xfbConsole = MEM_K0_TO_K1(SYS_AllocateFramebuffer(m_rmode));

    // Initialize debug console.
    console_init(m_xfbConsole, 20, 20, m_rmode->fbWidth, m_rmode->xfbHeight,
                 m_rmode->fbWidth * VI_DISPLAY_PIX_SZ);
#endif
    // Somewhere that CTGP-R leaves alone at first, see LoadBar.hpp
    if (u32(SYS_GetArena2Hi()) > (LoadBar::ScreenAddr | 0x80000000))
        SYS_SetArena2Hi((void*)(LoadBar::ScreenAddr | 0x80000000));
    m_xfbUI = (void*)(LoadBar::ScreenAddr | 0xC0000000);

    // Configure render mode.
    VIDEO_Configure(m_rmode);

    // Set framebuffer to UI.
    VIDEO_SetNextFramebuffer(m_xfbUI);

    // Clear UI framebuffer
    ClearScreen();

    // Disable VI black.
    VIDEO_SetBlack(0);

    VIDEO_Flush();
    VIDEO_WaitVSync();

    if (m_rmode->viTVMode & VI_NON_INTERLACE)
        VIDEO_WaitVSync();

    printf("\x1b[2;0H");

    // Draw text to the screen.
    DebugPrint_Init(m_xfbUI, m_rmode->fbWidth, m_rmode->xfbHeight);
    DrawLoadBar();
}

void BasicUI::DrawLoadBar()
{
    const u32 stride = m_rmode->fbWidth * VI_DISPLAY_PIX_SZ;
    constexpr u32 Top = 240;

    DebugPrint_Printf(6, 13, "Loading CTGP-R");
    for (u32 y = 0; y < LoadBar::Height; y++) {
        auto line =
            LoadBar::Line(LoadBar::ScreenAddr | 0xC0000000, stride, Top, y);
        for (u32 x = 0; x < LoadBar::Width; x++)
            line[x] = LoadBar::Pixel(x, y, LoadBar::Progress::StartSteps);
    }

    // For the IOS module, which goes on from here
    auto info = reinterpret_cast<volatile LoadBar::Info*>(LoadBar::InfoAddr |
                                                          0xC0000000);
    info->stride = stride;
    info->lines = m_rmode->xfbHeight;
    info->top = Top;
    info->timing[0] = read16(0xCC002004) << 16 | read16(0xCC002006);
    info->timing[1] = read16(0xCC002008) << 16 | read16(0xCC00200A);
    info->magic = LoadBar::InfoMagic;
}

void BasicUI::Loop()
{
    m_cursorEnabled = true;
    m_optionSelected = false;
    m_selectedOption = 0;

    while (true) {
        UpdateOptions();
        DrawTitle();
        // DrawOptions();

        if (m_optionSelected) {
            OnSelect(options[m_selectedOption].type);
        }

        Input::sInstance->ScanButton();

#ifndef NDEBUG
        u32 buttonDown = Input::sInstance->GetButtonDown();
        u32 buttonUp = Input::sInstance->GetButtonUp();

        if (buttonDown & Input::BTN_DEBUG) {
            // Switch XFB to console.
            VIDEO_SetNextFramebuffer(m_xfbConsole);
            VIDEO_Flush();
        }

        if (buttonUp & Input::BTN_DEBUG) {
            // Switch XFB to UI.
            VIDEO_SetNextFramebuffer(m_xfbUI);
            VIDEO_Flush();
        }
#endif

        VIDEO_Flush();
        VIDEO_WaitVSync();
    }
}

void BasicUI::ClearScreen()
{
    for (int i = 0; i < m_rmode->fbWidth * m_rmode->xfbHeight * 2; i += 4) {
        write32(reinterpret_cast<u32>(m_xfbUI) + i, BACKGROUND_COLOUR);
    }
}

void BasicUI::DrawTitle()
{
    if (LaunchState::Get()->Error.state == LaunchError::OK)
        return;

    // Sometimes the first USB device change will return 0 devices for some
    // reason, so let's wait to display something
    static int waitTick = 30;
    if (waitTick != 0) {
        waitTick--;
        return;
    }

    Input::sInstance->Init();

    static bool cleared = false;
    if (!cleared) {
        cleared = true;
        ClearScreen(); // The loading bar, which then stops by itself
    }

    DebugPrint_Printf(2, 1, "CTGP-R MSC v1.0");

    switch (LaunchState::Get()->Error.state) {
    case LaunchError::NoSDCard:
        DebugPrint_Printf(7, 4, "Please insert an SD card or USB.");
        DebugPrint_Printf(8, 4, "                                ");
        break;

    case LaunchError::NoCTGPR:
        DebugPrint_Printf(7, 4, "The inserted SD card or USB does");
        DebugPrint_Printf(8, 4, "      not contain CTGP-R.       ");
        break;

    case LaunchError::CTGPCorrupt:
        DebugPrint_Printf(7, 4, "     Could not load CTGP-R.     ");
        DebugPrint_Printf(8, 4, "   Your pack may be corrupted.  ");
        break;

    case LaunchError::NoDiscImage:
        DebugPrint_Printf(7, 4, "     Could not open the game    ");
        DebugPrint_Printf(8, 4, "            backup.             ");
        break;

    default:
        DebugPrint_Printf(7, 4, "Error not implemented!");
        break;
    }
}

BasicUI::OptionStatus BasicUI::GetOptionStatus(OptionType opt)
{
    if (m_optionSelected && options[m_selectedOption].type == opt)
        return OptionStatus::Selected;

    switch (opt) {
    case OptionType::Exit:
        return OptionStatus::Enabled;

    default:
        return OptionStatus::Hidden;
    }
}

void BasicUI::DrawOptions()
{
}

void BasicUI::UpdateOptions()
{
    if (!m_cursorEnabled)
        return;

    u32 btn = Input::sInstance->GetButtonDown();

    if (btn & Input::BTN_HOME) {
        if (GetOptionStatus(options[m_selectedOption].type) ==
            OptionStatus::Enabled) {
            m_cursorEnabled = false;
            m_optionSelected = true;
        }
    }
}

extern void ReturnToLoader();

void BasicUI::OnSelect([[maybe_unused]] OptionType opt)
{
    Input::sInstance->Shutdown();
    ReturnToLoader();
}
