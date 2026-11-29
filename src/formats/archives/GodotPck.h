#pragma once
// GodotPck.h — Godot Engine v1/v2/v3 Resource Pack & Embedded Self-Contained PCK Reader (.pck — "GDPC").

#include "../common/ArchiveFormatCommon.h"

namespace Explorer2::Formats {

namespace DetailUnixAndLegacyArc {

inline bool ParseGodotPck(const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    if (!data || size < 96u) return false;

    size_t packStart = 0u;
    if (std::memcmp(data, "GDPC", 4) != 0) {
        // Check Godot self-contained executable trailer: [pckSize:u64][magic:"GDPC"] at EOF
        if (size < 108u || std::memcmp(data + size - 4u, "GDPC", 4) != 0) return false;
        const uint64_t embSize = RdU64LE(data + size - 12u);
        if (embSize < 96u || embSize > size - 12u) return false;
        const size_t cand = size - 12u - static_cast<size_t>(embSize);
        if (std::memcmp(data + cand, "GDPC", 4) != 0) return false;
        packStart = cand;
    }

    const size_t avail = size - packStart;
    if (avail < 96u) return false;

    const uint32_t packVer = RdU32LE(data + packStart + 4u);
    if (packVer > 4u) return false;
    const uint32_t maj = RdU32LE(data + packStart + 8u);
    const uint32_t minV = RdU32LE(data + packStart + 12u);
    const uint32_t patch = RdU32LE(data + packStart + 16u);
    outInfo.formatName = L"Godot Engine PCK (v" + std::to_wstring(maj) + L"." +
                         std::to_wstring(minV) + L"." + std::to_wstring(patch) + L")";

    size_t pos = packStart + 20u;
    uint64_t fileBase = packStart;
    uint32_t packFlags = 0u;
    if (packVer >= 2u) {
        if (size - pos < 80u) return false;
        packFlags = RdU32LE(data + pos); pos += 4u;
        if ((packFlags & 1u) != 0u) return false; // PACK_DIR_ENCRYPTED cannot be listed without key
        const uint64_t hdrBase = RdU64LE(data + pos); pos += 8u;
        // PCK v3 / PACK_REL_FILEBASE (bit 1): fileBase is relative to packStart
        if (packVer >= 3u || (packFlags & 2u) != 0u) {
            if (hdrBase > size - packStart) return false;
            fileBase = packStart + hdrBase;
        } else {
            fileBase = hdrBase;
        }
        pos += 64u; // 16 reserved uint32s
    } else {
        if (size - pos < 68u) return false;
        fileBase = packStart;
        pos += 64u; // 16 reserved uint32s in PCK v0/v1
    }

    if (size - pos < 4u) return false;
    const uint32_t fileCount = RdU32LE(data + pos); pos += 4u;
    if (fileCount == 0u || fileCount > 250000u) return false;

    for (uint32_t i = 0; i < fileCount; ++i) {
        if (size - pos < 4u) return false;
        const uint32_t pathLen = RdU32LE(data + pos); pos += 4u;
        if (pathLen > 4096u || pathLen > size - pos || size - pos - pathLen < 32u) return false;
        std::string rawP(reinterpret_cast<const char*>(data + pos),
                         strnlen(reinterpret_cast<const char*>(data + pos), pathLen));
        pos += pathLen;
        if (rawP.rfind("res://", 0) == 0) rawP.erase(0, 6);
        else if (rawP.rfind("uid://", 0) == 0) rawP.erase(0, 6);

        const uint64_t fOff  = RdU64LE(data + pos); pos += 8u;
        const uint64_t fSize = RdU64LE(data + pos); pos += 8u;
        pos += 16u; // MD5[16]
        uint32_t entryFlags = 0u;
        if (packVer >= 2u) {
            if (size - pos < 4u) return false;
            entryFlags = RdU32LE(data + pos); pos += 4u;
        }

        // Skip PACK_FILE_REMOVAL (bit 1) delta-patch tombstone entries
        if ((entryFlags & 2u) != 0u) continue;

        if (fOff > UINT64_MAX - fileBase) return false;
        const uint64_t rawOff = fileBase + fOff;
        if ((entryFlags & 1u) == 0u) {
            if (rawOff > size || fSize > size - rawOff) return false;
        }

        std::wstring normP = ArchivePath::Normalize(PathUtils::Utf8ToWide(rawP));
        if (!normP.empty()) {
            ArchiveItemEntry item;
            item.pathInArchive     = std::move(normP);
            item.name              = ArchivePath::BaseName(item.pathInArchive);
            item.uncompressedSize  = fSize;
            item.compressedSize    = fSize;
            item.rawDataOffset     = rawOff;
            item.compressionMethod = (entryFlags & 1u) ? 99u : 0u; // 0 = stored raw, 99 = encrypted
            outInfo.entries.push_back(std::move(item));
        }
    }

    if (outInfo.entries.empty()) return false;
    DetailDiskAndGameArc::FinalizeArchiveTotals(outInfo);
    outInfo.valid = true;
    return true;
}

} // namespace DetailUnixAndLegacyArc

inline bool InspectGodotPck(const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    return DetailUnixAndLegacyArc::ParseGodotPck(data, size, outInfo);
}

inline bool ExtractGodotPckEntry(
    const uint8_t* data,
    size_t size,
    const std::wstring& normTarget,
    std::vector<uint8_t>& outBytes)
{
    outBytes.clear();
    ArchiveSummaryInfo info;
    if (!InspectGodotPck(data, size, info)) return false;
    for (const auto& e : info.entries) {
        if (!e.isDirectory && e.compressionMethod == 0u &&
            _wcsicmp(e.pathInArchive.c_str(), normTarget.c_str()) == 0 &&
            e.rawDataOffset <= size && e.uncompressedSize <= size - e.rawDataOffset)
        {
            const uint8_t* p = data + static_cast<size_t>(e.rawDataOffset);
            outBytes.assign(p, p + static_cast<size_t>(e.uncompressedSize));
            return true;
        }
    }
    return false;
}

} // namespace Explorer2::Formats
