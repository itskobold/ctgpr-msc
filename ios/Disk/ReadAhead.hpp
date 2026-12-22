// ReadAhead.hpp - Read-ahead for small sequential reads
//
// SPDX-License-Identifier: MIT

#pragma once

#include <System/Types.h>
#include <cstring>

// CTGP-R reads the SD card 4 KB at a time, even all 13 MB or so of the FAT that
// it goes through at each of its three starts. A card takes about as long for
// 4 KB as for 32 KB.
class ReadAhead
{
public:
    static constexpr u32 SectorSize = 512;
    static constexpr u32 BufferSectors = 64;
    // Larger reads gain nothing
    static constexpr u32 MaxSectors = 16;

    typedef bool (*ReadFunc)(u32 sector, u32 count, void* data);

    // buffer: BufferSectors sectors, aligned for DMA
    explicit ReadAhead(u8* buffer) : m_buffer(buffer)
    {
    }

    // Returns false if the caller should read the card itself.
    bool Read(u32 sector, u32 count, void* data, ReadFunc read)
    {
        const bool sequential = sector == m_next;
        m_next = sector + count;

        if (count == 0 || count > MaxSectors)
            return false;

        if (!Contains(sector, count)) {
            if (!sequential)
                return false;

            // This fails at the end of the card, for one
            m_valid = false;
            if (!read(sector, BufferSectors, m_buffer))
                return false;
            m_sector = sector;
            m_valid = true;
        }

        memcpy(data, m_buffer + (sector - m_sector) * SectorSize,
               count * SectorSize);
        return true;
    }

    // Must be called for any write, and when the card may have changed
    void Invalidate()
    {
        m_valid = false;
    }

private:
    bool Contains(u32 sector, u32 count) const
    {
        return m_valid && sector >= m_sector &&
               sector - m_sector <= BufferSectors - count;
    }

    u8* m_buffer;
    u32 m_sector = 0;
    u32 m_next = 0;
    bool m_valid = false;
};
