#pragma once
// ChromeExtensionCrx.h — Google Chrome Extension Signed Package (.crx — "Cr24" v2 & v3) Inspector & Extractor

namespace Explorer2::Formats {

namespace DetailPkgMiddlewareArc {

inline bool LocateCrxInnerZip(const uint8_t* data, size_t size, uint32_t& outCrxVer, size_t& outZipOff) {
    if (!data || size < 36u || std::memcmp(data, "Cr24", 4) != 0) return false;
    const uint32_t ver = ByteIO::RdU32LE(data + 4u);
    uint64_t zipOff64 = 0ULL;
    if (ver == 2u) {
        if (size < 38u) return false;
        const uint32_t pubKeyLen = ByteIO::RdU32LE(data + 8u);
        const uint32_t sigLen    = ByteIO::RdU32LE(data + 12u);
        if (pubKeyLen > 65536u || sigLen > 65536u) return false;
        zipOff64 = 16ULL + pubKeyLen + sigLen;
    } else if (ver == 3u) {
        const uint32_t hdrLen = ByteIO::RdU32LE(data + 8u);
        if (hdrLen == 0u || hdrLen > 4u * 1024u * 1024u) return false;
        zipOff64 = 12ULL + hdrLen;
    } else {
        return false;
    }

    if (zipOff64 + 22ULL > size) return false;
    const size_t zOff = static_cast<size_t>(zipOff64);
    if (data[zOff] != 'P' || data[zOff + 1u] != 'K' ||
        !((data[zOff + 2u] == 3u && data[zOff + 3u] == 4u) || (data[zOff + 2u] == 5u && data[zOff + 3u] == 6u)))
    {
        return false;
    }
    outCrxVer = ver;
    outZipOff = zOff;
    return true;
}

} // namespace DetailPkgMiddlewareArc

inline bool InspectChromeExtensionCrx(const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    uint32_t crxVer = 0u;
    size_t zipOff = 0u;
    if (!DetailPkgMiddlewareArc::LocateCrxInnerZip(data, size, crxVer, zipOff)) return false;

    std::vector<ZipDeflate::ArchiveItemMeta> zipEntries;
    if (!ZipDeflate::ListZipEntriesFromMemory(data + zipOff, size - zipOff, zipEntries) || zipEntries.empty()) {
        return false;
    }

    outInfo.formatName = L"Chrome Extension Package (.crx v" + std::to_wstring(crxVer) + L")";
    for (const auto& ze : zipEntries) {
        std::wstring norm = ArchivePath::Normalize(ze.pathInArchive);
        if (norm.empty()) continue;
        ArchiveItemEntry item{};
        item.pathInArchive     = std::move(norm);
        item.name              = ArchivePath::BaseName(item.pathInArchive);
        item.uncompressedSize  = ze.uncompressedSize;
        item.compressedSize    = ze.compressedSize;
        item.crc32             = ze.crc32;
        item.dosTime           = ze.dosTime;
        item.dosDate           = ze.dosDate;
        item.isDirectory       = ze.isDirectory;
        item.rawDataOffset     = zipOff + ze.localHeaderOffset;
        item.compressionMethod = ze.compressionMethod;
        outInfo.entries.push_back(std::move(item));
    }
    if (outInfo.entries.empty()) return false;
    DetailDiskAndGameArc::FinalizeArchiveTotals(outInfo);
    outInfo.valid = true;
    return true;
}

inline bool ExtractChromeExtensionCrxEntry(
    const uint8_t* data,
    size_t size,
    const std::wstring& normTarget,
    std::vector<uint8_t>& outBytes)
{
    outBytes.clear();
    uint32_t crxVer = 0u;
    size_t zipOff = 0u;
    if (!DetailPkgMiddlewareArc::LocateCrxInnerZip(data, size, crxVer, zipOff)) return false;

    std::vector<ZipDeflate::ArchiveItemMeta> zipEntries;
    if (!ZipDeflate::ListZipEntriesFromMemory(data + zipOff, size - zipOff, zipEntries)) return false;
    for (const auto& ze : zipEntries) {
        if (ze.isDirectory) continue;
        std::wstring norm = ArchivePath::Normalize(ze.pathInArchive);
        if (DetailDiskAndGameArc::PathEqualsCI(norm, normTarget)) {
            return ZipDeflate::ExtractZipEntryFromMemory(data + zipOff, size - zipOff, ze, outBytes);
        }
    }
    return false;
}

} // namespace Explorer2::Formats
