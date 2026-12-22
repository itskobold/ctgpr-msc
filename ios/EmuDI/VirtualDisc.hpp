// VirtualDisc.hpp - A Wii disc read from an image file
//
// SPDX-License-Identifier: MIT

#pragma once

#include "DiscImage.hpp"
#include <System/Types.h>
#include <System/Util.h>

class VirtualDisc
{
public:
    static constexpr u32 SectorSize = 0x8000;
    static constexpr u32 SectorDataOffset = 0x400;
    static constexpr u32 SectorDataSize = 0x7C00;
    static constexpr u32 TicketSize = 0x2A4;
    static constexpr u32 MaxTMDSize = 0x49E4;
    static constexpr u32 MaxCertsSize = 0x4000;

    enum class Error {
        OK,
        Read,
        BadPartition,
        NoMemory,
        Verify, // ES refused the title; see m_verifyResult
        WrongKey, // Decrypted data isn't a Wii partition
    };

    // What the disc needs from IOS; the host tests supply their own.
    struct Host {
        bool (*decrypt)(const u8* key, u8* iv, const void* in, u32 size,
                        void* out);
        // Make the running program the disc's title, as the DI module does
        s32 (*verifyTitle)(const void* ticket, const void* tmd, u32 tmdSize,
                           const void* certs, u32 certsSize);
        void* (*alloc)(u32 size); // 32-byte aligned
        void (*free)(void* ptr);
        // Copy to the caller's buffer, which may be in MEM1
        void (*copyOut)(void* out, const void* in, u32 size);
    };

    explicit VirtualDisc(const Host* host) : m_host(host)
    {
    }

    FRESULT Open(const char* path)
    {
        return m_image.Open(path);
    }

    const DiscImage& Image() const
    {
        return m_image;
    }

    // Raw disc bytes; offset and length are multiples of 4
    bool ReadRaw(void* out, u64 offset, u32 length);

    // tmdOut may be null; at most tmdOutSize bytes are written to it.
    Error OpenPartition(u64 offset, void* tmdOut, u32 tmdOutSize);
    void ClosePartition();

    bool IsPartitionOpen() const
    {
        return m_partitionOpen;
    }

    bool IsInPartition(u64 offset, u32 length) const
    {
        return offset + length <= m_dataSize;
    }

    // Decrypted partition data; offset and length are multiples of 4
    bool ReadPartition(void* out, u64 offset, u32 length);

    s32 VerifyResult() const
    {
        return m_verifyResult;
    }

private:
    static constexpr u32 CacheCount = 2;

    const u8* GetSector(u32 sector);

    const Host* m_host;
    DiscImage m_image;

    bool m_partitionOpen = false;
    s32 m_verifyResult = 0;
    u64 m_dataStart = 0; // On the disc
    u64 m_dataSize = 0; // Decrypted bytes
    u8 m_titleKey[16] ATTRIBUTE_ALIGN(32) = {};

    u32 m_cacheSector[CacheCount] = {};
    u32 m_cacheUse[CacheCount] = {};
    bool m_cacheValid[CacheCount] = {};
    u32 m_useCounter = 0;
};
