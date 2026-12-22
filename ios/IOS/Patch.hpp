// Patch.hpp - IOS kernel patching
//   Written by Palapeli
//
// SPDX-License-Identifier: MIT

#pragma once

#include <System/Types.h>

void PatchIOSOpen();
void PatchESForDI();
void ImportKoreanCommonKey();
bool IsWiiU();
bool ResetEspresso(u32 entry);

extern u32 ipcThreadPtr;
extern bool skipSignCheck;

// Matches found by PatchESForDI; each is patched only if there is exactly one
extern u32 esCallerPatchCount;
extern u32 esKeyPatchCount;

extern char g_iosOpenStr[64];
