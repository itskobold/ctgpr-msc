// VirtualDisc.cpp - A Wii disc read from an image file
//
// SPDX-License-Identifier: MIT

#include "VirtualDisc.hpp"
#include "Endian.hpp"
#include <cstring>

// Only one disc exists, and these are too big for the system heap.
static u8 s_raw[VirtualDisc::SectorSize] ATTRIBUTE_ALIGN(32);
static u8 s_cache[2][VirtualDisc::SectorDataSize] ATTRIBUTE_ALIGN(32);

static constexpr u32 WiiDiscMagic = 0x5D1C9EA3;

// Offsets in the ticket
static constexpr u32 TicketTitleKey = 0x1BF;
static constexpr u32 TicketTitleID = 0x1DC;
static constexpr u32 TicketCommonKeyIndex = 0x1F1;

static const u8 CommonKeys[2][16] ATTRIBUTE_ALIGN(32) = {
    {0xEB, 0xE4, 0x2A, 0x22, 0x5E, 0x85, 0x93, 0xE4, 0x48, 0xD9, 0xC5, 0x45,
     0x73, 0x81, 0xAA, 0xF7},
    // Korean
    {0x63, 0xB8, 0x2B, 0xB4, 0xF4, 0x61, 0x4E, 0x2E, 0x13, 0xF2, 0xFE, 0xFB,
     0xBA, 0x4C, 0x9B, 0x7E},
};

static_assert(sizeof(s_cache) / sizeof(s_cache[0]) == 2);

bool VirtualDisc::ReadRaw(void* out, u64 offset, u32 length)
{
    u8* dest = reinterpret_cast<u8*>(out);

    // s_raw may be needed for this, but nothing in it is kept between calls.
    while (length > 0) {
        u32 chunk = length < SectorSize ? length : SectorSize;
        if (!m_image.Read(s_raw, offset, chunk))
            return false;
        m_host->copyOut(dest, s_raw, chunk);
        dest += chunk;
        offset += chunk;
        length -= chunk;
    }
    return true;
}

void VirtualDisc::ClosePartition()
{
    m_partitionOpen = false;
    m_dataStart = 0;
    m_dataSize = 0;
    memset(m_titleKey, 0, sizeof(m_titleKey));
    for (u32 i = 0; i < CacheCount; i++)
        m_cacheValid[i] = false;
}

VirtualDisc::Error VirtualDisc::OpenPartition(u64 offset, void* tmdOut,
                                              u32 tmdOutSize)
{
    ClosePartition();

    // Ticket, then: TMD size and offset, certificates size and offset, H3
    // offset, data offset and size (offsets and the data size are in words)
    static u8 header[0x2C0] ATTRIBUTE_ALIGN(32);
    if (!m_image.Read(header, offset, sizeof(header)))
        return Error::Read;

    const u32 tmdSize = ReadBE32(header + 0x2A4);
    const u64 tmdOffset = offset + (u64(ReadBE32(header + 0x2A8)) << 2);
    const u32 certsSize = ReadBE32(header + 0x2AC);
    const u64 certsOffset = offset + (u64(ReadBE32(header + 0x2B0)) << 2);
    const u64 dataStart = offset + (u64(ReadBE32(header + 0x2B8)) << 2);
    const u64 dataSize = u64(ReadBE32(header + 0x2BC)) << 2;

    if (tmdSize < 0x1E4 || tmdSize > MaxTMDSize || certsSize == 0 ||
        certsSize > MaxCertsSize || header[TicketCommonKeyIndex] > 1)
        return Error::BadPartition;

    u8* tmd = reinterpret_cast<u8*>(m_host->alloc(tmdSize));
    u8* certs = reinterpret_cast<u8*>(m_host->alloc(certsSize));
    Error error = Error::OK;

    if (tmd == nullptr || certs == nullptr) {
        error = Error::NoMemory;
    } else if (!m_image.Read(tmd, tmdOffset, tmdSize) ||
               !m_image.Read(certs, certsOffset, certsSize)) {
        error = Error::Read;
    } else {
        m_verifyResult =
            m_host->verifyTitle(header, tmd, tmdSize, certs, certsSize);
        if (m_verifyResult < 0)
            error = Error::Verify;
        else if (tmdOut != nullptr)
            m_host->copyOut(tmdOut, tmd,
                            tmdSize < tmdOutSize ? tmdSize : tmdOutSize);
    }

    if (tmd != nullptr)
        m_host->free(tmd);
    if (certs != nullptr)
        m_host->free(certs);
    if (error != Error::OK)
        return error;

    static u8 key[32] ATTRIBUTE_ALIGN(32);
    static u8 iv[32] ATTRIBUTE_ALIGN(32);
    static u8 title[32] ATTRIBUTE_ALIGN(32);
    memcpy(key, CommonKeys[header[TicketCommonKeyIndex]], 16);
    memset(iv, 0, 16);
    memcpy(iv, header + TicketTitleID, 8);
    memcpy(title, header + TicketTitleKey, 16);
    if (!m_host->decrypt(key, iv, title, 16, title))
        return Error::WrongKey;
    memcpy(m_titleKey, title, 16);

    m_dataStart = dataStart;
    m_dataSize = dataSize / SectorSize * SectorDataSize;

    // The partition starts with a copy of the disc header.
    const u8* first = GetSector(0);
    if (first == nullptr) {
        ClosePartition();
        return Error::Read;
    }
    if (ReadBE32(first + 0x18) != WiiDiscMagic) {
        ClosePartition();
        return Error::WrongKey;
    }

    m_partitionOpen = true;
    return Error::OK;
}

const u8* VirtualDisc::GetSector(u32 sector)
{
    u32 slot = 0;
    for (u32 i = 0; i < CacheCount; i++) {
        if (m_cacheValid[i] && m_cacheSector[i] == sector) {
            m_cacheUse[i] = ++m_useCounter;
            return s_cache[i];
        }
        if (!m_cacheValid[i])
            slot = i;
        else if (m_cacheValid[slot] && m_cacheUse[i] < m_cacheUse[slot])
            slot = i;
    }

    // Not valid again until it has been read and decrypted in full
    m_cacheValid[slot] = false;
    if (!m_image.Read(s_raw, m_dataStart + u64(sector) * SectorSize,
                      SectorSize))
        return nullptr;

    static u8 iv[32] ATTRIBUTE_ALIGN(32);
    memcpy(iv, s_raw + 0x3D0, 16);
    if (!m_host->decrypt(m_titleKey, iv, s_raw + SectorDataOffset,
                         SectorDataSize, s_cache[slot]))
        return nullptr;

    m_cacheSector[slot] = sector;
    m_cacheUse[slot] = ++m_useCounter;
    m_cacheValid[slot] = true;
    return s_cache[slot];
}

bool VirtualDisc::ReadPartition(void* out, u64 offset, u32 length)
{
    if (!m_partitionOpen || !IsInPartition(offset, length))
        return false;

    u8* dest = reinterpret_cast<u8*>(out);
    while (length > 0) {
        const u32 within = u32(offset % SectorDataSize);
        u32 chunk = SectorDataSize - within;
        if (chunk > length)
            chunk = length;

        const u8* data = GetSector(u32(offset / SectorDataSize));
        if (data == nullptr)
            return false;
        m_host->copyOut(dest, data + within, chunk);

        dest += chunk;
        offset += chunk;
        length -= chunk;
    }
    return true;
}
