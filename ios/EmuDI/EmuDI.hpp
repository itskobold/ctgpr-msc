// EmuDI.hpp - Disc drive emulated from an image file
//
// SPDX-License-Identifier: MIT

#pragma once

#include <System/Types.h>

namespace EmuDI
{

// "sd:/path" or "usb:/path" (a digit after usb is ignored). Must be called
// before the game IOS starts; without it, the real drive is used.
bool SetImagePath(const char* path, u32 length);
bool IsEnabled();

s32 ThreadEntry(void* arg);

} // namespace EmuDI
