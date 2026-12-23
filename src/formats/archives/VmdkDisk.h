#pragma once
// VmdkDisk.h — VMware Sparse VMDK virtual disk reader (.vmdk — "KDMV").

#include "../common/ArchiveFormatCommon.h"
#include "../common/VirtualDiskCommon.h"

namespace Explorer2::Formats {

namespace DetailDiskAndGameArc {

inline bool BuildVmdkDiskReader(
    const uint8_t* data,
    size_t size,
    VirtualDiskReader& outReader)
{
    outReader = {};
    if (!data || size < 512) return false;

    // VMware Sparse VMDK ("KDMV")
    if (size >= 512 && std::memcmp(data, "KDMV", 4) == 0) {
        uint32_t flags        = RdU32LE(data + 8);
        uint64_t capacitySec  = RdU64LE(data + 12);
        uint64_t grainSec     = RdU64LE(data + 20);
        uint32_t numGtesPerGt = RdU32LE(data + 44);
        uint64_t rgdSec       = RdU64LE(data + 48);
        uint64_t gdSec        = RdU64LE(data + 56);
        if (gdSec == 0xFFFFFFFFFFFFFFFFULL) {
            // GD_AT_END: a stream-optimized disk (the kind inside .ova exports) is written in one pass, so the grain
            // directory comes last and its offset is in the footer, a copy of this header 1024 bytes before the end
            // (footer marker, footer, end-of-stream marker); look a little further back for padded files
            uint64_t footGd = 0;
            for (size_t back = 1024; back <= 64u * 1024u && back + 512 <= size && size >= 1536; back += 512) {
                const uint8_t* f = data + size - back;
                if (std::memcmp(f, "KDMV", 4) == 0) {
                    const uint64_t g = RdU64LE(f + 56);
                    if (g != 0xFFFFFFFFFFFFFFFFULL && g != 0) { footGd = g; flags = RdU32LE(f + 8); }
                    break;
                }
            }
            gdSec = footGd ? footGd : rgdSec;
        }
        if (gdSec == 0) return false;
        if (capacitySec == 0 || capacitySec > (UINT64_MAX / 512ULL)) return false;
        if (grainSec == 0 || grainSec > (256ULL * 1024 * 1024 / 512ULL) || numGtesPerGt == 0) return false;
        if (gdSec >= size / 512ULL) return false;

        uint64_t virtSize   = capacitySec * 512ULL;
        uint64_t grainBytes = grainSec * 512ULL;
        uint64_t gdByteOff  = gdSec * 512ULL;
        bool compressedGrains = (flags & 0x10000u) != 0;

        outReader.virtualSize = virtSize;
        outReader.formatName  = L"VMware VMDK Disk";
        outReader.readBytes = [=](uint64_t diskOff, uint8_t* dst, size_t len) -> bool {
            if (diskOff > virtSize || len > virtSize - diskOff) return false;
            size_t done = 0;
            while (done < len) {
                uint64_t cur = diskOff + done;
                uint64_t grainIdx = cur / grainBytes;
                uint64_t offInGrain = cur % grainBytes;
                size_t chunk = static_cast<size_t>(std::min<uint64_t>(len - done, grainBytes - offInGrain));
                uint64_t gtIdx  = grainIdx / numGtesPerGt;
                uint64_t gteIdx = grainIdx % numGtesPerGt;
                bool filled = false;
                if ((gtIdx + 1ULL) * 4ULL <= size - gdByteOff) {
                    uint32_t gtSec = RdU32LE(data + static_cast<size_t>(gdByteOff + gtIdx * 4ULL));
                    uint64_t gtByteOff = static_cast<uint64_t>(gtSec) * 512ULL;
                    if (gtSec > 0 && gtByteOff <= size && (gteIdx + 1ULL) * 4ULL <= size - gtByteOff) {
                        uint32_t gSec = RdU32LE(data + static_cast<size_t>(gtByteOff + gteIdx * 4ULL));
                        uint64_t gByteOff = static_cast<uint64_t>(gSec) * 512ULL;
                        // 0: not allocated, 1: a zeroed grain (sector 1 is header / descriptor space, never data)
                        if (gSec > 1 && gByteOff < size) {
                            if (!compressedGrains) {
                                if (offInGrain <= size - gByteOff && chunk <= size - gByteOff - offInGrain) {
                                    std::memcpy(dst + done, data + static_cast<size_t>(gByteOff + offInGrain), chunk);
                                    filled = true;
                                }
                            } else if (size - gByteOff >= 12) {
                                uint32_t cmpSz = RdU32LE(data + static_cast<size_t>(gByteOff + 8));
                                if (cmpSz <= size - gByteOff - 12) {
                                    std::vector<uint8_t> dec;
                                    if (ZipDeflate::InflateZlib(data + static_cast<size_t>(gByteOff + 12), cmpSz, dec, static_cast<size_t>(grainBytes)) &&
                                        offInGrain <= dec.size() && chunk <= dec.size() - static_cast<size_t>(offInGrain))
                                    {
                                        std::memcpy(dst + done, dec.data() + static_cast<size_t>(offInGrain), chunk);
                                        filled = true;
                                    }
                                }
                            }
                        }
                    }
                }
                if (!filled) std::memset(dst + done, 0, chunk);
                done += chunk;
            }
            return true;
        };
        return true;
    }

    return false;
}

} // namespace DetailDiskAndGameArc

inline bool ParseOrExtractVmdkDisk(
    const uint8_t* data,
    size_t size,
    ArchiveSummaryInfo* outInfo,
    const std::wstring* extractTargetNorm = nullptr,
    std::vector<uint8_t>* outExtracted = nullptr)
{
    DetailDiskAndGameArc::VirtualDiskReader reader;
    if (!DetailDiskAndGameArc::BuildVmdkDiskReader(data, size, reader)) return false;
    return DetailDiskAndGameArc::InspectOrExtractVirtualDiskReader(reader, size, outInfo, extractTargetNorm, outExtracted);
}

inline bool InspectVmdkDisk(const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    return ParseOrExtractVmdkDisk(data, size, &outInfo, nullptr, nullptr);
}

inline bool ExtractVmdkDiskEntry(
    const uint8_t* data,
    size_t size,
    const std::wstring& normTarget,
    std::vector<uint8_t>& outBytes)
{
    return ParseOrExtractVmdkDisk(data, size, nullptr, &normTarget, &outBytes);
}

} // namespace Explorer2::Formats
