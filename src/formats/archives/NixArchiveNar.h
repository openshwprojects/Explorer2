#pragma once
// NixArchiveNar.h — NixOS Deterministic Filesystem Archive (.nar — "nix-archive-1") Inspector & Extractor

namespace Explorer2::Formats {

namespace DetailNixNar {

inline bool ReadNarSlice(const uint8_t* data, size_t size, size_t& pos, const uint8_t*& outPtr, size_t& outLen) {
    if (size - pos < 8u) return false;
    const uint64_t len64 = ByteIO::RdU64LE(data + pos);
    pos += 8u;
    if (len64 > size - pos) return false;
    const size_t len = static_cast<size_t>(len64);
    const size_t pad = (8u - (len & 7u)) & 7u;
    if (pad > size - pos - len) return false;
    // Nix NAR mandates zero-byte padding
    for (size_t k = 0; k < pad; ++k) {
        if (data[pos + len + k] != 0u) return false;
    }
    outPtr = data + pos;
    outLen = len;
    pos += len + pad;
    return true;
}

inline bool ReadNarToken(const uint8_t* data, size_t size, size_t& pos, std::string_view& outStr) {
    const uint8_t* p = nullptr;
    size_t n = 0u;
    if (!ReadNarSlice(data, size, pos, p, n) || n > 4096u) return false;
    outStr = std::string_view(reinterpret_cast<const char*>(p), n);
    return true;
}

inline bool ParseNarNode(
    const uint8_t* data,
    size_t size,
    size_t& pos,
    const std::string& curRelPath,
    int depth,
    ArchiveSummaryInfo* outInfo,
    const std::wstring* normTarget,
    std::vector<uint8_t>* outBytes,
    bool& outExtracted)
{
    if (depth > 32) return false;
    std::string_view tok;
    if (!ReadNarToken(data, size, pos, tok) || tok != "(") return false;
    if (!ReadNarToken(data, size, pos, tok) || tok != "type") return false;
    std::string_view nodeType;
    if (!ReadNarToken(data, size, pos, nodeType)) return false;

    if (nodeType == "regular") {
        if (!ReadNarToken(data, size, pos, tok)) return false;
        if (tok == "executable") {
            std::string_view emptyVal;
            if (!ReadNarToken(data, size, pos, emptyVal) || !emptyVal.empty()) return false;
            if (!ReadNarToken(data, size, pos, tok)) return false;
        }
        if (tok != "contents") return false;
        const uint8_t* filePtr = nullptr;
        size_t fileLen = 0u;
        if (!ReadNarSlice(data, size, pos, filePtr, fileLen)) return false;
        if (!ReadNarToken(data, size, pos, tok) || tok != ")") return false;

        const std::string effPath = curRelPath.empty() ? "nar_root_file" : curRelPath;
        std::wstring wPath = ArchivePath::Normalize(PathUtils::Utf8ToWide(effPath));
        if (normTarget && outBytes) {
            if (DetailDiskAndGameArc::PathEqualsCI(wPath, *normTarget)) {
                outBytes->assign(filePtr, filePtr + fileLen);
                outExtracted = true;
            }
        } else if (outInfo && outInfo->entries.size() < 100000u) {
            ArchiveItemEntry e{};
            e.pathInArchive     = std::move(wPath);
            e.name              = ArchivePath::BaseName(e.pathInArchive);
            e.uncompressedSize  = fileLen;
            e.compressedSize    = fileLen;
            e.rawDataOffset     = static_cast<uint64_t>(filePtr - data);
            e.compressionMethod = 0u;
            outInfo->entries.push_back(std::move(e));
        }
        return true;
    }

    if (nodeType == "symlink") {
        if (!ReadNarToken(data, size, pos, tok) || tok != "target") return false;
        std::string_view targetStr;
        if (!ReadNarToken(data, size, pos, targetStr)) return false;
        if (!ReadNarToken(data, size, pos, tok) || tok != ")") return false;
        return true;
    }

    if (nodeType == "directory") {
        if (!curRelPath.empty() && outInfo && outInfo->entries.size() < 100000u) {
            ArchiveItemEntry de{};
            de.pathInArchive = ArchivePath::Normalize(PathUtils::Utf8ToWide(curRelPath));
            de.name          = ArchivePath::BaseName(de.pathInArchive);
            de.isDirectory   = true;
            outInfo->entries.push_back(std::move(de));
        }
        while (true) {
            if (!ReadNarToken(data, size, pos, tok)) return false;
            if (tok == ")") break;
            if (tok != "entry") return false;
            if (!ReadNarToken(data, size, pos, tok) || tok != "(") return false;
            if (!ReadNarToken(data, size, pos, tok) || tok != "name") return false;
            std::string_view segName;
            if (!ReadNarToken(data, size, pos, segName) || !GamePakCommon::IsSafeSegmentAscii(segName)) return false;
            if (!ReadNarToken(data, size, pos, tok) || tok != "node") return false;

            const std::string childPath = curRelPath.empty() ? std::string(segName) : (curRelPath + "/" + std::string(segName));
            if (!ParseNarNode(data, size, pos, childPath, depth + 1, outInfo, normTarget, outBytes, outExtracted)) {
                return false;
            }
            if (!ReadNarToken(data, size, pos, tok) || tok != ")") return false;
            if (outExtracted) return true;
        }
        return true;
    }

    return false;
}

inline bool ParseOrExtractNar(
    const uint8_t* data,
    size_t size,
    ArchiveSummaryInfo* outInfo,
    const std::wstring* normTarget,
    std::vector<uint8_t>* outBytes)
{
    // "nix-archive-1" token alone is 8 + 16 = 24 bytes
    if (!data || size < 56u || ByteIO::RdU64LE(data) != 13ULL || std::memcmp(data + 8u, "nix-archive-1", 13) != 0) {
        return false;
    }
    size_t pos = 0u;
    std::string_view magic;
    if (!ReadNarToken(data, size, pos, magic) || magic != "nix-archive-1") return false;

    if (outInfo) outInfo->formatName = L"Nix Archive (.nar)";
    bool extracted = false;
    if (!ParseNarNode(data, size, pos, "", 0, outInfo, normTarget, outBytes, extracted)) return false;
    if (normTarget && outBytes) return extracted;
    if (!outInfo || outInfo->entries.empty()) return false;
    DetailDiskAndGameArc::FinalizeArchiveTotals(*outInfo);
    outInfo->valid = true;
    return true;
}

} // namespace DetailNixNar

inline bool InspectNixArchiveNar(const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    return DetailNixNar::ParseOrExtractNar(data, size, &outInfo, nullptr, nullptr);
}

inline bool ExtractNixArchiveNarEntry(
    const uint8_t* data,
    size_t size,
    const std::wstring& normTarget,
    std::vector<uint8_t>& outBytes)
{
    outBytes.clear();
    return DetailNixNar::ParseOrExtractNar(data, size, nullptr, &normTarget, &outBytes);
}

} // namespace Explorer2::Formats
