// Endian.hpp - Big-endian reads that also work in the host tests
//
// SPDX-License-Identifier: MIT

#pragma once

#include <System/Types.h>

static inline u32 ReadBE32(const void* data)
{
    const u8* b = reinterpret_cast<const u8*>(data);
    return (u32(b[0]) << 24) | (u32(b[1]) << 16) | (u32(b[2]) << 8) | b[3];
}

static inline u16 ReadBE16(const void* data)
{
    const u8* b = reinterpret_cast<const u8*>(data);
    return (u16(b[0]) << 8) | b[1];
}
