// bootargs.h - Arguments handed from the loader stub to the channel
//
// SPDX-License-Identifier: MIT

#pragma once

#include <gctypes.h>

// Just below the saved sections
#define BOOT_ARGS_ADDR 0x91FFF000
#define BOOT_ARGS_MAGIC 0x44495343

typedef struct {
    u32 magic; // Written at every start, or cleared if there's no image
    char discImage[256];
} BootArgs;
