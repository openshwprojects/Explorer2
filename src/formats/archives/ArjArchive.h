#pragma once
// ArjArchive.h — ARJ archive reader & method 0..4 extractor, also over several volumes (.arj, .a01, ... — 0x60 0xEA).

#include "../common/ArchiveFormatCommon.h"

namespace Explorer2::Formats {

namespace DetailUnixAndLegacyArc {

inline bool DecodeArjMethod4(const uint8_t* src, size_t compSize, uint64_t uncompSize, std::vector<uint8_t>& outBytes) {
    outBytes.clear();
    if (uncompSize == 0) return true;
    if (!src || compSize == 0 || uncompSize > 256ULL * 1024 * 1024) return false;

    outBytes.reserve(static_cast<size_t>(std::min<uint64_t>(uncompSize, static_cast<uint64_t>(compSize) * 16ULL + 4096ULL)));
    LhaMsbBitReader br(src, compSize);

    while (outBytes.size() < uncompSize) {
        uint32_t w = 0;
        while (w < 7u) {
            uint32_t b = br.ReadBits(1u);
            if (br.overread) { outBytes.clear(); return false; }
            if (b == 0u) break;
            ++w;
        }
        uint32_t lenVal = (w > 0u ? br.ReadBits(w) : 0u) + ((1u << w) - 1u);
        if (br.overread) { outBytes.clear(); return false; }

        if (lenVal == 0u) {
            uint8_t lit = static_cast<uint8_t>(br.ReadBits(8u));
            if (br.overread) { outBytes.clear(); return false; }
            outBytes.push_back(lit);
        } else {
            const size_t matchLen = static_cast<size_t>(lenVal) + 2u;
            uint32_t pw = 0;
            while (pw < 4u) {
                uint32_t b = br.ReadBits(1u);
                if (br.overread) { outBytes.clear(); return false; }
                if (b == 0u) break;
                ++pw;
            }
            const uint32_t ptrBits = 9u + pw;
            const uint32_t dist0 = br.ReadBits(ptrBits) + (((1u << pw) - 1u) << 9u);
            if (br.overread) { outBytes.clear(); return false; }
            const size_t dist = static_cast<size_t>(dist0) + 1u;
            for (size_t k = 0; k < matchLen && outBytes.size() < uncompSize; ++k) {
                const uint8_t ch = (outBytes.size() < dist) ? 0x20u : outBytes[outBytes.size() - dist];
                outBytes.push_back(ch);
            }
        }
    }
    return outBytes.size() == uncompSize;
}

struct ArjRecord {
    std::wstring path;
    uint64_t offset = 0;
    uint32_t compSize = 0;
    uint32_t origSize = 0;
    uint32_t crc32 = 0;
    uint32_t time = 0;
    uint8_t  method = 0;
    uint8_t  type = 0;
    bool unixTime = false;
    bool encrypted = false;
    bool goesOn = false;    // the next volume has more of this file
    bool continued = false; // the volume before has the start of this file
};

// Headers of one volume. Each: 60 EA, size, basic header, CRC-32, extended headers. Basic header: 0 size of the
// fixed part, 3 system (0 DOS, 2 Unix, ...), 4 flags, 5 method, 6 file type, 8 time, 12 packed, 16 original,
// 20 CRC-32, then name and comment. The first one describes the archive.
inline bool ReadArjRecords(const uint8_t* data, size_t size, std::vector<ArjRecord>& out) {
    out.clear();
    if (!data || size < 34u || data[0] != 0x60 || data[1] != 0xEA) return false;
    size_t pos = 0;
    bool first = true;
    while (size - pos >= 4u && out.size() < 40000u && data[pos] == 0x60 && data[pos + 1u] == 0xEA) {
        const size_t basic = RdU16LE(data + pos + 2u);
        if (basic == 0u) break; // end of the archive
        if (basic < 30u || basic > 2600u || basic + 8u > size - pos) break;
        const uint8_t* h = data + pos + 4u;
        if (::Explorer2::Checksum::Crc32(h, basic) != RdU32LE(h + basic)) break;

        size_t next = pos + basic + 8u;
        bool extended = true;
        while (extended) {
            if (size - next < 2u) return !out.empty();
            const size_t extSize = RdU16LE(data + next);
            next += 2u;
            extended = extSize != 0u;
            if (extended && extSize + 4u > size - next) return !out.empty();
            if (extended) next += extSize + 4u;
        }
        const uint8_t type = h[6];
        if (first || type == 2u) {
            first = false;
            pos = next;
            continue;
        }

        ArjRecord r;
        r.offset   = next;
        r.time     = RdU32LE(h + 8);
        r.compSize = RdU32LE(h + 12);
        r.origSize = RdU32LE(h + 16);
        r.crc32    = RdU32LE(h + 20);
        r.method   = h[5];
        r.type     = type;
        const uint8_t system = h[3], flags = h[4];
        r.unixTime  = system == 2u || system == 8u;
        r.encrypted = (flags & 0x01u) != 0u;
        r.goesOn    = (flags & 0x04u) != 0u;
        r.continued = (flags & 0x08u) != 0u;
        if (r.compSize > size - next) break;
        pos = next + r.compSize;
        if (type > 3u || h[0] >= basic) continue; // volume and chapter labels
        const std::string_view name(reinterpret_cast<const char*>(h + h[0]), strnlen(reinterpret_cast<const char*>(h + h[0]), basic - h[0]));
        const bool ansi = (flags & 0x02u) != 0u;
        r.path = ArchivePath::Normalize(r.unixTime || ansi ? PathUtils::Utf8ToWide(name) : PathUtils::OemNameToWide(name));
        if (!r.path.empty()) out.push_back(std::move(r));
    }
    return !out.empty();
}

// name.arj goes on in name.a01, name.a02, ... while the last file of a volume does
inline bool OpenNextArjVolume(const std::wstring& archivePath, int number, std::vector<uint8_t>& bytes) {
    if (archivePath.size() < 4u || number > 99 || _wcsicmp(archivePath.c_str() + archivePath.size() - 4u, L".arj") != 0) return false;
    std::wstring path = archivePath.substr(0, archivePath.size() - 2u);
    path.push_back(static_cast<wchar_t>(L'0' + number / 10));
    path.push_back(static_cast<wchar_t>(L'0' + number % 10));
    uint64_t total = 0;
    return PathUtils::ReadFileBytes(path, 512u * 1024u * 1024u, bytes, &total) && bytes.size() == total;
}

inline bool ParseArjArchive(const std::wstring& archivePath, const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    std::vector<ArjRecord> records;
    if (!ReadArjRecords(data, size, records)) return false;
    outInfo.formatName = L"ARJ Archive (.arj)";
    std::vector<uint8_t> volume;
    for (int number = 1; ; ++number) {
        bool goesOn = false;
        for (const ArjRecord& r : records) {
            goesOn = r.goesOn;
            if (r.continued && number > 1 && !outInfo.entries.empty() && outInfo.entries.back().pathInArchive == r.path) {
                outInfo.entries.back().uncompressedSize += r.origSize;
                outInfo.entries.back().compressedSize   += r.compSize;
                continue;
            }
            ArchiveItemEntry item;
            item.pathInArchive     = r.path;
            item.name              = ArchivePath::BaseName(r.path);
            item.isDirectory       = r.type == 3u;
            item.compressedSize    = r.compSize;
            item.uncompressedSize  = r.origSize;
            item.crc32             = r.crc32;
            if (r.unixTime) {
                DetailDiskAndGameArc::UnixTimeU32ToDos(r.time, item.dosDate, item.dosTime);
            } else {
                item.dosTime = static_cast<uint16_t>(r.time & 0xFFFFu);
                item.dosDate = static_cast<uint16_t>(r.time >> 16);
            }
            const bool whole = number == 1 && !r.goesOn && !r.continued;
            item.rawDataOffset     = whole ? r.offset : 0u;
            item.compressionMethod = r.encrypted ? 99u : (whole || r.method != 0u) ? r.method : 1u;
            outInfo.entries.push_back(std::move(item));
        }
        if (!goesOn || !OpenNextArjVolume(archivePath, number, volume) || !ReadArjRecords(volume.data(), volume.size(), records)) break;
    }
    outInfo.valid = !outInfo.entries.empty();
    return outInfo.valid;
}

} // namespace DetailUnixAndLegacyArc

inline bool InspectArjArchive(const std::wstring& archivePath, const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    return DetailUnixAndLegacyArc::ParseArjArchive(archivePath, data, size, outInfo);
}

inline bool ExtractArjArchiveEntry(
    const std::wstring& archivePath,
    const uint8_t* data,
    size_t size,
    const std::wstring& want,
    std::vector<uint8_t>& outBytes)
{
    using namespace DetailUnixAndLegacyArc;
    constexpr uint64_t kMaxOut = 256ULL * 1024 * 1024;
    outBytes.clear();
    std::vector<ArjRecord> records;
    if (!ReadArjRecords(data, size, records)) return false;
    std::vector<uint8_t> volume, part;
    bool started = false;
    for (int number = 1; ; ++number) {
        bool goesOn = false;
        for (const ArjRecord& r : records) {
            goesOn = r.goesOn;
            if (r.type == 3u || r.continued != started || _wcsicmp(r.path.c_str(), want.c_str()) != 0) continue;
            const uint8_t* p = data + static_cast<size_t>(r.offset);
            bool ok = !r.encrypted && r.origSize <= kMaxOut - outBytes.size();
            if (ok && r.method == 0u) {
                ok = r.compSize == r.origSize;
                part.assign(p, p + r.compSize);
            } else if (ok && r.method <= 3u) {
                ok = DecodeLhaArjBlockHuff(p, r.compSize, r.origSize, 17u, 5u, part);
            } else if (ok) {
                ok = r.method == 4u && DecodeArjMethod4(p, r.compSize, r.origSize, part);
            }
            if (!ok || ::Explorer2::Checksum::Crc32(part.data(), part.size()) != r.crc32) {
                outBytes.clear();
                return false;
            }
            outBytes.insert(outBytes.end(), part.begin(), part.end());
            started = true;
            if (!r.goesOn) return true;
        }
        std::vector<uint8_t> next;
        if (!goesOn || !OpenNextArjVolume(archivePath, number, next) || !ReadArjRecords(next.data(), next.size(), records)) break;
        volume = std::move(next);
        data = volume.data();
        size = volume.size();
    }
    outBytes.clear(); // not there, or a volume is missing
    return false;
}

} // namespace Explorer2::Formats
