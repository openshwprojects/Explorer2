#pragma once
// WinAceArchive.h - ACE archives (.ace, "**ACE**"), version 1.0 to 2.0, also in several parts (.ace, .c00, .c01 ...).

#include "../common/ArchiveFormatCommon.h"
#include "AceUnpack.h"
#include "RarVolumes.h"
#include "SolidProgress.h"

namespace Explorer2::Formats {

namespace DetailAce {

struct File {
    ArchiveItemEntry item;
    uint8_t method = 0;         // 0 = stored, 1 = LZ77, 2 = blocked
    bool encrypted = false;
    bool splitBefore = false;   // goes on from the part before
    bool splitAfter = false;    // goes on in the next part
    RarPacked packed;

    // Only the last piece has the checksum of the whole file
    void TakeEnd(const File& end) {
        item.crc32 = end.item.crc32;
        item.compressedSize += end.item.compressedSize;
    }
};

struct Listing {
    std::vector<File> files;
    uint8_t version = 10;       // needed to unpack
    bool solid = false;         // every file refers to those before it
    bool more = false;          // another part follows
};

inline uint32_t AceCrc(const uint8_t* data, size_t size) { return ~::Explorer2::Checksum::Crc32(data, size); }

inline bool ListPart(const uint8_t* data, size_t size, std::vector<File>& files, Listing& all) {
    if (!data || size < 32u || std::memcmp(data + 7u, "**ACE**", 7) != 0) return false;
    all.version = data[14u];
    all.solid = (ByteIO::RdU16LE(data + 5u) & 0x8000u) != 0u;

    size_t pos = 0u;
    while (size - pos >= 7u && files.size() < 50000u) {
        const uint16_t hdrCrc = ByteIO::RdU16LE(data + pos);
        const uint16_t hdrSz = ByteIO::RdU16LE(data + pos + 2u);
        if (hdrSz < 3u || hdrSz > size - pos - 4u) break;
        const uint8_t* h = data + pos + 4u;
        if (hdrCrc != 0u && hdrCrc != static_cast<uint16_t>(AceCrc(h, hdrSz))) {
            if (pos == 0u) return false;
            break;
        }
        const uint8_t type = h[0];
        const uint16_t flags = ByteIO::RdU16LE(h + 1u);
        const bool large = (flags & 0x0004u) != 0u;     // 64-bit sizes
        const size_t sizeBytes = large ? 8u : 4u;
        uint64_t addSz = 0u;
        if ((flags & 0x0001u) != 0u) {
            if (hdrSz < 3u + sizeBytes) break;
            addSz = large ? ByteIO::RdU64LE(h + 3u) : ByteIO::RdU32LE(h + 3u);
        }
        const size_t dataStart = pos + 4u + hdrSz;
        if (addSz > size - dataStart) break;

        const size_t fixedEnd = 3u + 2u * sizeBytes + 20u;
        if ((type == 1u || type == 3u) && (flags & 0x0001u) != 0u && hdrSz > fixedEnd) {
            const uint8_t* f = h + 3u + 2u * sizeBytes;
            const size_t nameLen = std::min<size_t>(ByteIO::RdU16LE(f + 18u), hdrSz - fixedEnd);
            const std::string_view raw(reinterpret_cast<const char*>(h + fixedEnd), nameLen);
            const std::string narrow(raw.substr(0, raw.find('\0')));
            std::wstring path = ArchivePath::Normalize(PathUtils::OemNameToWide(narrow));
            if (!path.empty()) {
                File file;
                file.method = f[12u];
                file.splitBefore = (flags & 0x1000u) != 0u;
                file.splitAfter = (flags & 0x2000u) != 0u;
                file.encrypted = (flags & 0x4000u) != 0u;
                all.solid = all.solid || (flags & 0x8000u) != 0u;
                file.packed.first = { data + dataStart, static_cast<size_t>(addSz) };
                ArchiveItemEntry& item = file.item;
                item.pathInArchive = std::move(path);
                item.name = ArchivePath::BaseName(item.pathInArchive);
                item.compressedSize = addSz;
                item.uncompressedSize = large ? ByteIO::RdU64LE(h + 11u) : ByteIO::RdU32LE(h + 7u);
                item.dosTime = ByteIO::RdU16LE(f);
                item.dosDate = ByteIO::RdU16LE(f + 2u);
                item.isDirectory = (ByteIO::RdU32LE(f + 4u) & 0x10u) != 0u;
                item.crc32 = ByteIO::RdU32LE(f + 8u);
                item.rawDataOffset = dataStart;
                item.compressionMethod = file.encrypted ? 99u : file.method;
                files.push_back(std::move(file));
            }
        }
        pos = dataStart + static_cast<size_t>(addSz);
    }
    all.more = !files.empty() && files.back().splitAfter;
    return true;
}

inline bool ListFiles(std::span<const RarBytes> parts, Listing& all) {
    for (const RarBytes& part : parts) {
        std::vector<File> found;
        if (!ListPart(part.data, part.size, found, all)) return false;
        AppendRarPart(all.files, std::move(found));
    }
    return !all.files.empty();
}

} // namespace DetailAce

inline bool IsAceArchive(const uint8_t* data, size_t size) {
    return data && size >= 32u && std::memcmp(data + 7u, "**ACE**", 7) == 0;
}

inline bool ParseAceHeaders(std::span<const RarBytes> parts, ArchiveSummaryInfo& outInfo, bool& more) {
    DetailAce::Listing all;
    if (!DetailAce::ListFiles(parts, all)) return false;
    more = all.more;
    outInfo.formatName = all.version >= 20u ? L"WinACE 2.0 Archive (.ace)" : L"WinACE Archive (.ace)";
    for (DetailAce::File& f : all.files) outInfo.entries.push_back(std::move(f.item));
    outInfo.valid = true;
    return true;
}

inline bool ExtractAceEntryInProcess(const std::wstring& archivePath, std::span<const RarBytes> parts, const std::wstring& normTarget,
                                     std::vector<uint8_t>& outBytes) {
    using namespace DetailAce;
    constexpr uint64_t kMaxOut = 128u * 1024u * 1024u; // as for RAR and 7z
    outBytes.clear();
    Listing all;
    if (!ListFiles(parts, all)) return false;
    const std::vector<File>& files = all.files;
    size_t hit = 0;
    while (hit < files.size() && (files[hit].item.isDirectory || _wcsicmp(files[hit].item.pathInArchive.c_str(), normTarget.c_str()) != 0)) ++hit;
    if (hit == files.size()) return false;
    size_t size = 0;
    for (const RarBytes& part : parts) size += part.size;

    const size_t first = all.solid ? 0u : hit;
    auto progress = SolidProgress<Unpacker>::Take(archivePath, size, first, hit);
    std::vector<uint8_t> joined;
    const auto unpackFrom = [&](size_t from) {
        for (size_t i = from; i <= hit; ++i) {
            const File& f = files[i];
            if (f.item.isDirectory) continue;
            if (f.encrypted || f.splitBefore || f.splitAfter || f.item.uncompressedSize > kMaxOut) return false;
            const RarBytes bytes = f.packed.Joined(joined);
            if (!progress.unpacker->Unpack(bytes.data, bytes.size, static_cast<size_t>(f.item.uncompressedSize), f.method, outBytes)) return false;
        }
        if (AceCrc(outBytes.data(), outBytes.size()) == files[hit].item.crc32) return true;
        outBytes.clear();
        return false;
    };
    // Goes on from the last extraction, or starts over if the archive has been replaced since
    if (!progress.unpacker || !unpackFrom(progress.next)) {
        progress.unpacker = std::make_unique<Unpacker>();
        if (!unpackFrom(first)) {
            outBytes.clear();
            return false;
        }
    }
    if (all.solid && hit + 1u < files.size()) {
        progress.next = hit + 1u;
        progress.Keep(archivePath, size);
    }
    return true;
}

} // namespace Explorer2::Formats
