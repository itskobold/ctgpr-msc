// DiscImage.hpp - Wii disc image files (ISO and WBFS, whole or split)
//
// SPDX-License-Identifier: MIT

#pragma once

#include <FAT/ff.h>
#include <System/Types.h>

// The image is only ever read. Every piece gets a FatFS cluster link map when
// it's opened, so later reads never look at the FAT, which CTGP-R may be
// changing on the same card through the emulated SD slot.
class DiscImage
{
public:
    static constexpr u32 MaxParts = 10;

    ~DiscImage();

    // Path including the FatFS drive ("0:/wbfs/x.wbfs"). Other pieces of a
    // split image are found from the first one's name.
    FRESULT Open(const char* path);

    // Read from the disc the game sees. Blocks missing from a WBFS file read
    // as zeros.
    bool Read(void* out, u64 offset, u32 length);

    bool IsWBFS() const
    {
        return m_wbfsTable != nullptr;
    }

    u32 PartCount() const
    {
        return m_partCount;
    }

    u64 FileSize() const
    {
        return m_fileSize;
    }

private:
    struct Part {
        FIL file;
        DWORD* linkMap;
        u64 start;
        u64 size;
    };

    FRESULT AddPart(const char* path);
    void AddOtherParts(const char* path);
    bool LoadWBFS();
    bool ReadFile(void* out, u64 offset, u32 length);
    void Close();

    Part* m_parts[MaxParts] = {};
    u32 m_partCount = 0;
    u64 m_fileSize = 0;

    u16* m_wbfsTable = nullptr;
    u32 m_wbfsBlockCount = 0;
    u32 m_wbfsBlockShift = 0;
};
