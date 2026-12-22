// DiscLog.hpp - Log for the disc emulation, kept on the SD card
//
// SPDX-License-Identifier: MIT

#pragma once

#include <System/Types.h>

// Writes to /ctgpr-disc.log if it already exists, and never past its size.
// Only the file's own sectors are written: no FAT or directory entry changes,
// so it's safe while CTGP-R uses the same card.
namespace DiscLog
{

void Open(u32 devId);

// Notes kept in memory until Flush, for places that can't write to the card
void NoteOpen(const char* path);
void NoteTransfer(bool write, u32 sector, u32 count, bool ok);
void Flush();

void Print(const char* format, ...) __attribute__((format(printf, 1, 2)));

} // namespace DiscLog
