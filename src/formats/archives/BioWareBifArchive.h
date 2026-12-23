#pragma once
// BioWareBifArchive.h — BioWare Infinity/Aurora/Odyssey BIFF Archive (.bif + companion .key).
#include "../common/ArchiveFormatCommon.h"
#define E2_BIOWARE_TOP_LEVEL 1
#include "../common/BioWareCommon.h"
#undef E2_BIOWARE_TOP_LEVEL

namespace Explorer2::Formats {

inline bool InspectBioWareBifArchive(const std::wstring& archivePath, const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    using namespace BioWareDetail;
    if (!data || size < 20) return false;
    // BIFF V1 / V1.1 (.bif — Infinity / Aurora / Odyssey BIF + optional companion .key resRef table)
    if (std::memcmp(data, "BIFF", 4) == 0 &&
        (std::memcmp(data + 4, "V1  ", 4) == 0 || std::memcmp(data + 4, "V1.1", 4) == 0))
    {
        const bool isV11 = (std::memcmp(data + 4, "V1.1", 4) == 0);
        const size_t varStride = isV11 ? 20u : 16u;
        uint32_t varCount = BwU32(data + 8);
        uint32_t varOff   = BwU32(data + 16);
        if (varCount == 0 || varCount > 500000 || varOff < 20) return false;
        if (varOff > size || static_cast<uint64_t>(varCount) * varStride > size - varOff) return false;

        // Optional companion KEY V1 lookup (same stem .key or chitin.key in same/parent folder). Its resource entries
        // are 14 bytes in Infinity Engine games (8-character resref, header 24 bytes) and 22 in Aurora / Odyssey ones
        // (16 characters, header 64 bytes); a locator's top 12 bits name the BIF it is in, bits 0-13 (Aurora 0-19)
        // its file index there and, in Infinity BIFs, bits 14-19 its tileset index
        std::unordered_map<uint32_t, std::wstring> keyNames;     // file index -> name
        std::unordered_map<uint32_t, std::wstring> tilesetNames;  // tileset index -> name (Infinity)
        uint32_t fileIndexMask = 0xFFFFFu;
        if (!archivePath.empty()) {
            const wchar_t kSep =
#ifdef _WIN32
                L'\\';
#else
                L'/';
#endif
            std::wstring dir = PathUtils::GetParentPath(archivePath);
            std::wstring stem = PathUtils::GetStem(PathUtils::GetFileName(archivePath), false);
            std::vector<uint8_t> kb;
            if (!dir.empty()) {
                if (!PathUtils::ReadFileBytes(dir + kSep + stem + L".key", 16 * 1024 * 1024, kb)) {
                    if (!PathUtils::ReadFileBytes(dir + kSep + L"chitin.key", 16 * 1024 * 1024, kb)) {
                        std::wstring parentDir = PathUtils::GetParentPath(dir);
                        if (!parentDir.empty()) {
                            PathUtils::ReadFileBytes(parentDir + kSep + L"chitin.key", 16 * 1024 * 1024, kb);
                        }
                    }
                }
            }
            if (kb.size() >= 24 && std::memcmp(kb.data(), "KEY V1  ", 8) == 0) {
                const uint32_t bifCount  = BwU32(kb.data() + 8);
                const uint32_t keyCount  = BwU32(kb.data() + 12);
                const uint32_t offBifTbl = BwU32(kb.data() + 16);
                const uint32_t offKeyTbl = BwU32(kb.data() + 20);
                const bool infinity = offBifTbl < 64; // the Aurora header is 64 bytes, Infinity's 24
                const size_t keyStride = infinity ? 14u : 22u;
                const size_t nameChars = infinity ? 8u : 16u;
                if (infinity) fileIndexMask = 0x3FFFu;
                // Which of the key's BIFs this file is (its BIF table: size, name offset, name length, flags)
                int64_t thisBif = -1;
                const std::wstring myName = PathUtils::ToLower(PathUtils::GetFileName(archivePath));
                for (uint32_t bi = 0; bi < bifCount && bi < 65536 && offBifTbl + (bi + 1ULL) * 12ULL <= kb.size(); ++bi) {
                    const uint8_t* be = kb.data() + offBifTbl + static_cast<size_t>(bi) * 12;
                    const uint32_t nOff = BwU32(be + 4);
                    const uint16_t nLen = BwU16(be + 8);
                    if (nOff > kb.size() || nLen > kb.size() - nOff) continue;
                    std::string bn(reinterpret_cast<const char*>(kb.data() + nOff), nLen);
                    while (!bn.empty() && bn.back() == '\0') bn.pop_back();
                    const size_t slash = bn.find_last_of("\\/:");
                    if (slash != std::string::npos) bn.erase(0, slash + 1);
                    if (PathUtils::ToLower(PathUtils::Utf8ToWide(bn)) == myName) { thisBif = bi; break; }
                }
                if (keyCount > 0 && keyCount <= 2000000 && offKeyTbl <= kb.size() &&
                    static_cast<uint64_t>(keyCount) * keyStride <= kb.size() - offKeyTbl)
                {
                    for (uint32_t ki = 0; ki < keyCount; ++ki) {
                        const uint8_t* ke = kb.data() + offKeyTbl + static_cast<size_t>(ki) * keyStride;
                        const std::wstring rname = ReadFixedResRef(ke, nameChars);
                        const uint16_t rtype = BwU16(ke + nameChars);
                        const uint32_t locator = BwU32(ke + nameChars + 2);
                        if (rname.empty()) continue;
                        if (thisBif >= 0 && static_cast<int64_t>(locator >> 20) != thisBif) continue; // another BIF's
                        if (infinity && rtype == 0x03EBu) tilesetNames[(locator >> 14) & 0x3Fu] = rname; // TIS
                        else keyNames[locator & fileIndexMask] = rname;
                    }
                }
            }
        }

        outInfo.entries.reserve(varCount);
        for (uint32_t i = 0; i < varCount; ++i) {
            const uint8_t* vp = data + varOff + static_cast<size_t>(i) * varStride;
            uint32_t resId   = BwU32(vp + 0);
            uint32_t dOff    = BwU32(vp + (isV11 ? 8 : 4));
            uint32_t dSz     = BwU32(vp + (isV11 ? 12 : 8));
            uint16_t resType = BwU16(vp + (isV11 ? 16 : 12));
            if (dSz > 0 && (dOff < 20 || dOff > size || dSz > size - dOff)) return false;

            std::wstring stem;
            auto it = keyNames.find(resId & fileIndexMask);
            if (it != keyNames.end()) {
                stem = it->second;
            } else {
                wchar_t fb[32] = {};
                swprintf_s(fb, L"bif_%04u", i);
                stem = fb;
            }
            std::wstring fileName = stem + ResTypeToExtension(resType);

            ArchiveItemEntry e;
            e.pathInArchive = fileName;
            e.name = fileName;
            e.uncompressedSize = dSz;
            e.compressedSize = dSz;
            e.rawDataOffset = dOff;
            e.compressionMethod = 0;
            outInfo.entries.push_back(std::move(e));
        }

        // Infinity Engine tilesets (.tis): their own table after the file entries (locator, offset, tile count,
        // tile size, type), the data as tiles in a row
        const uint32_t tilesetCount = isV11 ? 0u : BwU32(data + 12);
        const uint64_t tsOff = static_cast<uint64_t>(varOff) + static_cast<uint64_t>(varCount) * varStride;
        if (tilesetCount > 0 && tilesetCount <= 65536 && tsOff + static_cast<uint64_t>(tilesetCount) * 20u <= size) {
            for (uint32_t t = 0; t < tilesetCount; ++t) {
                const uint8_t* tp = data + static_cast<size_t>(tsOff) + static_cast<size_t>(t) * 20;
                const uint32_t loc = BwU32(tp), dOff = BwU32(tp + 4), nTiles = BwU32(tp + 8), tileSz = BwU32(tp + 12);
                const uint64_t dSz = static_cast<uint64_t>(nTiles) * tileSz;
                if (dSz == 0 || dOff < 20 || dOff > size || dSz > size - dOff) continue;
                const auto nit = tilesetNames.find((loc >> 14) & 0x3Fu);
                std::wstring stem;
                if (nit != tilesetNames.end()) {
                    stem = nit->second;
                } else {
                    wchar_t fb[32] = {};
                    swprintf_s(fb, L"tileset_%02u", t);
                    stem = fb;
                }
                ArchiveItemEntry e;
                e.pathInArchive = stem + L".tis";
                e.name = e.pathInArchive;
                e.uncompressedSize = dSz;
                e.compressedSize = dSz;
                e.rawDataOffset = dOff;
                e.compressionMethod = 0;
                outInfo.entries.push_back(std::move(e));
            }
        }

        if (outInfo.entries.empty()) return false;
        outInfo.formatName = L"BioWare Aurora BIFF Archive (.bif)";
        outInfo.valid = true;
        return true;
    }

    return false;
}

} // namespace Explorer2::Formats
