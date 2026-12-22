// LoadScreen.hpp - Keeps the loading bar going while CTGP-R starts
//
// SPDX-License-Identifier: MIT

#pragma once

#include <System/Types.h>

namespace LoadScreen
{

// What CTGP-R does as it starts. It starts twice before its menu, so all but
// the drive's first command come twice.
enum class Event {
    ESCommand,
    DriveCommand,
    DriveReset,
};

void Note(Event event);

s32 ThreadEntry(void* arg);

} // namespace LoadScreen
