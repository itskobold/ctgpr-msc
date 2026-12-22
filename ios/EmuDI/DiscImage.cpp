// DiscImage.cpp - Wii disc image files (ISO and WBFS, whole or split)
//
// SPDX-License-Identifier: MIT

#include "DiscImage.hpp"
#include "Endian.hpp"
#include <cstring>

// Largest disc there is (dual layer); WBFS tables are sized for it.
static constexpr u64 MaxDiscSize = u64(143432) * 2 * 0x8000;
static constexpr u32 WBFSMagic = 0x57424653; // "WBFS"
static constexpr u32 LinkMapWords = 64;
static constexpr u32 MaxLinkMapWords = 0x1000;

static bool EndsWith(const char* str, const char* suffix)
{
    u32 len = strlen(str), suffixLen = strlen(suffix);
    if (len < suffixLen)
        return false;

    for (str += len - suffixLen; *suffix; str++, suffix++) {
        char c = *str;
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
        if (c != *suffix)
            return false;
    }
    return true;
}

DiscImage::~DiscImage()
{
    Close();
}

void DiscImage::Close()
{
    for (u32 i = 0; i < m_partCount; i++) {
        f_close(&m_parts[i]->file);
        delete[] m_parts[i]->linkMap;
        delete m_parts[i];
        m_parts[i] = nullptr;
    }
    m_partCount = 0;
    m_fileSize = 0;

    delete[] m_wbfsTable;
    m_wbfsTable = nullptr;
}

FRESULT DiscImage::AddPart(const char* path)
{
    if (m_partCount >= MaxParts)
        return FR_TOO_MANY_OPEN_FILES;

    Part* part = new Part;
    memset(part, 0, sizeof(Part));

    FRESULT fret = f_open(&part->file, path, FA_READ);
    if (fret != FR_OK) {
        delete part;
        return fret;
    }

    // Build the link map; FatFS says how big it must be if it doesn't fit.
    u32 words = LinkMapWords;
    while (true) {
        part->linkMap = new DWORD[words];
        part->linkMap[0] = words;
        part->file.cltbl = part->linkMap;
        fret = f_lseek(&part->file, CREATE_LINKMAP);
        if (fret != FR_NOT_ENOUGH_CORE)
            break;

        u32 needed = part->linkMap[0];
        delete[] part->linkMap;
        part->linkMap = nullptr;
        if (needed <= words || needed > MaxLinkMapWords)
            break;
        words = needed;
    }

    part->start = m_fileSize;
    part->size = f_size(&part->file);

    if (fret != FR_OK || part->size == 0) {
        f_close(&part->file);
        delete[] part->linkMap;
        delete part;
        return fret != FR_OK ? fret : FR_INVALID_OBJECT;
    }

    m_parts[m_partCount++] = part;
    m_fileSize += part->size;
    return FR_OK;
}

// Stops at the first missing piece, so a stray one can't get mixed in.
void DiscImage::AddOtherParts(const char* path)
{
    u32 len = strlen(path);
    char* name = new char[len + 2];
    memset(name, 0, len + 2);
    memcpy(name, path, len);

    char* digit;
    if (EndsWith(name, ".part0.iso")) // x.part0.iso, x.part1.iso...
        digit = name + len - 5;
    else if (EndsWith(name, ".wbfs")) // x.wbfs, x.wbf1...
        digit = name + len - 1;
    else // x.iso, x.iso1...
        digit = name + len;

    for (u32 i = 1; i < MaxParts; i++) {
        *digit = '0' + i;
        if (AddPart(name) != FR_OK)
            break;
    }

    delete[] name;
}

FRESULT DiscImage::Open(const char* path)
{
    Close();

    FRESULT fret = AddPart(path);
    if (fret != FR_OK)
        return fret;
    AddOtherParts(path);

    if (!LoadWBFS()) {
        Close();
        return FR_INVALID_OBJECT;
    }
    return FR_OK;
}

// WBFS file: "WBFS", u32 sector count, u8 log2(sector), u8 log2(block), a byte
// per disc slot from 0xC. From sector 1, each slot has the disc's first 0x100
// bytes, then a u16 per disc block: the file block holding it (0 = none).
// Returns false only for a WBFS file that can't be used.
bool DiscImage::LoadWBFS()
{
    u8 head[0x200];
    if (!ReadFile(head, 0, sizeof(head)))
        return false;
    if (ReadBE32(head) != WBFSMagic)
        return true;

    u32 sectorShift = head[8];
    u32 blockShift = head[9];
    if (sectorShift < 9 || sectorShift > 12 || blockShift < 20 ||
        blockShift > 26)
        return false;

    u32 slot = 0;
    while (slot < sizeof(head) - 0xC && head[0xC + slot] == 0)
        slot++;
    if (slot >= sizeof(head) - 0xC)
        return false;

    u32 sectorSize = 1 << sectorShift;
    u32 count = MaxDiscSize >> blockShift;
    u32 slotSize = (0x100 + count * 2 + sectorSize - 1) & ~(sectorSize - 1);

    u16* table = new u16[count];
    if (!ReadFile(table, u64(sectorSize) + u64(slot) * slotSize + 0x100,
                  count * 2)) {
        delete[] table;
        return false;
    }
    for (u32 i = 0; i < count; i++)
        table[i] = ReadBE16(&table[i]);

    m_wbfsTable = table;
    m_wbfsBlockCount = count;
    m_wbfsBlockShift = blockShift;
    return true;
}

bool DiscImage::ReadFile(void* out, u64 offset, u32 length)
{
    u8* dest = reinterpret_cast<u8*>(out);

    for (u32 i = 0; i < m_partCount && length > 0; i++) {
        Part* part = m_parts[i];
        if (offset >= part->start + part->size)
            continue;

        u64 within = offset - part->start;
        u64 left = part->size - within;
        u32 chunk = length < left ? length : u32(left);

        if (f_tell(&part->file) != within &&
            f_lseek(&part->file, within) != FR_OK)
            return false;

        UINT read = 0;
        if (f_read(&part->file, dest, chunk, &read) != FR_OK || read != chunk)
            return false;

        dest += chunk;
        offset += chunk;
        length -= chunk;
    }

    return length == 0;
}

bool DiscImage::Read(void* out, u64 offset, u32 length)
{
    if (!IsWBFS())
        return ReadFile(out, offset, length);

    u8* dest = reinterpret_cast<u8*>(out);
    const u32 blockSize = u32(1) << m_wbfsBlockShift;

    while (length > 0) {
        u64 block = offset >> m_wbfsBlockShift;
        u32 within = u32(offset) & (blockSize - 1);
        u32 chunk = blockSize - within;
        if (chunk > length)
            chunk = length;

        if (block >= m_wbfsBlockCount)
            return false;

        u32 fileBlock = m_wbfsTable[block];
        if (fileBlock == 0)
            memset(dest, 0, chunk);
        else if (!ReadFile(dest, (u64(fileBlock) << m_wbfsBlockShift) + within,
                           chunk))
            return false;

        dest += chunk;
        offset += chunk;
        length -= chunk;
    }
    return true;
}
