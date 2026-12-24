// FormatTestsDocs.cpp: self-tests of the office, data and text document readers (SpreadsheetDocViewer, formats/), stage 15 ("15.docs.office" runs these alone)
#include "SelfTestCommon.h"
#include "TestBytes.h"
#include "SpreadsheetDocViewer.h"
#include "FileContentPane.h"
#include "PathUtils.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Explorer2::SelfTestSuite {

namespace {

// ============================================================================
// Binary Writer & Checksum Helpers
// ============================================================================
using namespace ::Explorer2::TestBytes; // byte writers (TestBytes.h)





inline uint32_t ComputeCrc32(const uint8_t* data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

// Raw RFC 1951 Stored Deflate stream (valid for any size)
inline std::vector<uint8_t> MakeDeflateStored(const std::vector<uint8_t>& raw) {
    std::vector<uint8_t> out;
    if (raw.empty()) {
        out = { 0x01, 0x00, 0x00, 0xFF, 0xFF };
        return out;
    }
    size_t pos = 0;
    while (pos < raw.size()) {
        size_t chunk = std::min<size_t>(raw.size() - pos, 32768);
        bool isLast = (pos + chunk == raw.size());
        AppendU8(out, isLast ? 0x01u : 0x00u);
        uint16_t clen = static_cast<uint16_t>(chunk);
        AppendU16LE(out, clen);
        AppendU16LE(out, static_cast<uint16_t>(~clen));
        AppendBytes(out, raw.data() + pos, chunk);
        pos += chunk;
    }
    return out;
}

// RFC 1952 GZIP wrapper around Stored Deflate blocks
inline std::vector<uint8_t> MakeGzipStored(const std::vector<uint8_t>& raw) {
    std::vector<uint8_t> gz = { 0x1F, 0x8B, 0x08, 0x00, 0, 0, 0, 0, 0x00, 0x03 };
    std::vector<uint8_t> def = MakeDeflateStored(raw);
    AppendBytes(gz, def.data(), def.size());
    AppendU32LE(gz, ComputeCrc32(raw.data(), raw.size()));
    AppendU32LE(gz, static_cast<uint32_t>(raw.size()));
    return gz;
}

// Uncompressed PKZIP archive builder (Store method 0 + Central Directory + EOCD)
inline std::vector<uint8_t> MakeZipStoreArchive(const std::vector<std::pair<std::string, std::vector<uint8_t>>>& files) {
    std::vector<uint8_t> zip;
    struct CdRec {
        std::string name;
        uint32_t crc = 0;
        uint32_t sz = 0;
        uint32_t localOff = 0;
    };
    std::vector<CdRec> cdRecs;

    for (const auto& kv : files) {
        CdRec r;
        r.name = kv.first;
        r.crc = ComputeCrc32(kv.second.data(), kv.second.size());
        r.sz = static_cast<uint32_t>(kv.second.size());
        r.localOff = static_cast<uint32_t>(zip.size());

        AppendU32LE(zip, 0x04034B50u);
        AppendU16LE(zip, 20); // version needed
        AppendU16LE(zip, 0);  // flags
        AppendU16LE(zip, 0);  // method = Store
        AppendU16LE(zip, 0);  // time
        AppendU16LE(zip, 0);  // date
        AppendU32LE(zip, r.crc);
        AppendU32LE(zip, r.sz);
        AppendU32LE(zip, r.sz);
        AppendU16LE(zip, static_cast<uint16_t>(r.name.size()));
        AppendU16LE(zip, 0);
        AppendStr(zip, r.name);
        AppendBytes(zip, kv.second.data(), kv.second.size());
        cdRecs.push_back(std::move(r));
    }

    uint32_t cdOff = static_cast<uint32_t>(zip.size());
    for (const auto& r : cdRecs) {
        AppendU32LE(zip, 0x02014B50u);
        AppendU16LE(zip, 20);
        AppendU16LE(zip, 20);
        AppendU16LE(zip, 0);
        AppendU16LE(zip, 0);
        AppendU16LE(zip, 0);
        AppendU16LE(zip, 0);
        AppendU32LE(zip, r.crc);
        AppendU32LE(zip, r.sz);
        AppendU32LE(zip, r.sz);
        AppendU16LE(zip, static_cast<uint16_t>(r.name.size()));
        AppendU16LE(zip, 0);
        AppendU16LE(zip, 0);
        AppendU16LE(zip, 0);
        AppendU16LE(zip, 0);
        AppendU32LE(zip, 0);
        AppendU32LE(zip, r.localOff);
        AppendStr(zip, r.name);
    }
    uint32_t cdSize = static_cast<uint32_t>(zip.size()) - cdOff;

    AppendU32LE(zip, 0x06054B50u);
    AppendU16LE(zip, 0);
    AppendU16LE(zip, 0);
    AppendU16LE(zip, static_cast<uint16_t>(cdRecs.size()));
    AppendU16LE(zip, static_cast<uint16_t>(cdRecs.size()));
    AppendU32LE(zip, cdSize);
    AppendU32LE(zip, cdOff);
    AppendU16LE(zip, 0);
    return zip;
}

// Minimal 512B-sector OLE2 Compound File Binary (MS-CFB v3) wrapping a single named stream
inline std::vector<uint8_t> MakeOle2SingleStream(std::wstring_view streamName, const std::vector<uint8_t>& streamData) {
    const size_t dataSectors = std::max<size_t>(1, (streamData.size() + 511) / 512);
    // Sector 0 = FAT, Sector 1 = Directory, Sectors 2..2+dataSectors-1 = Stream payload
    const size_t totalSectors = 2 + dataSectors;
    std::vector<uint8_t> cfb((1 + totalSectors) * 512, 0);

    static const uint8_t kMagic[8] = { 0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1 };
    std::memcpy(cfb.data(), kMagic, 8);
    PutU16LE(cfb.data() + 24, 0x003Eu); // minor version
    PutU16LE(cfb.data() + 26, 0x0003u); // major version 3 (512B sectors)
    PutU16LE(cfb.data() + 28, 0xFFFEu); // little-endian byte order
    PutU16LE(cfb.data() + 30, 9);       // sector shift = 9 (512)
    PutU16LE(cfb.data() + 32, 6);       // mini-sector shift = 6 (64)
    PutU32LE(cfb.data() + 44, 1);       // 1 FAT sector
    PutU32LE(cfb.data() + 48, 1);       // first Directory sector = 1
    PutU32LE(cfb.data() + 56, 4096);    // mini-stream cutoff = 4096
    PutU32LE(cfb.data() + 60, 0xFFFFFFFEu); // no MiniFAT
    PutU32LE(cfb.data() + 68, 0xFFFFFFFEu); // no extra DIFAT
    for (int i = 0; i < 109; ++i) PutU32LE(cfb.data() + 76 + i * 4, 0xFFFFFFFFu);
    PutU32LE(cfb.data() + 76, 0); // DIFAT[0] = Sector 0

    // Sector 0 (offset 512): FAT
    uint8_t* fat = cfb.data() + 512;
    for (size_t i = 0; i < 128; ++i) PutU32LE(fat + i * 4, 0xFFFFFFFFu);
    PutU32LE(fat + 0 * 4, 0xFFFFFFFDu); // FATSECT
    PutU32LE(fat + 1 * 4, 0xFFFFFFFEu); // Directory ENDOFCHAIN
    for (size_t s = 0; s < dataSectors; ++s) {
        uint32_t nextSec = (s + 1 < dataSectors) ? static_cast<uint32_t>(2 + s + 1) : 0xFFFFFFFEu;
        PutU32LE(fat + (2 + s) * 4, nextSec);
    }

    // Sector 1 (offset 1024): Directory
    uint8_t* dir = cfb.data() + 1024;
    auto writeDirName = [](uint8_t* ent, std::wstring_view nm) {
        size_t n = std::min<size_t>(nm.size(), 31);
        for (size_t i = 0; i < n; ++i) PutU16LE(ent + i * 2, static_cast<uint16_t>(nm[i]));
        PutU16LE(ent + n * 2, 0);
        PutU16LE(ent + 64, static_cast<uint16_t>((n + 1) * 2));
    };

    // Entry 0: Root Entry (size = 0 so miniStream is empty and streams read directly from FAT sectors)
    writeDirName(dir, L"Root Entry");
    dir[66] = 5; // Root Storage
    dir[67] = 1; // Black
    PutU32LE(dir + 68, 0xFFFFFFFFu);
    PutU32LE(dir + 72, 0xFFFFFFFFu);
    PutU32LE(dir + 76, 1); // childId = 1
    PutU32LE(dir + 116, 0xFFFFFFFEu);
    PutU32LE(dir + 120, 0);

    // Entry 1: Stream
    uint8_t* ent1 = dir + 128;
    writeDirName(ent1, streamName);
    ent1[66] = 2; // Stream
    ent1[67] = 1;
    PutU32LE(ent1 + 68, 0xFFFFFFFFu);
    PutU32LE(ent1 + 72, 0xFFFFFFFFu);
    PutU32LE(ent1 + 76, 0xFFFFFFFFu);
    PutU32LE(ent1 + 116, 2); // startSector = 2
    PutU32LE(ent1 + 120, static_cast<uint32_t>(streamData.size()));

    if (!streamData.empty()) {
        std::memcpy(cfb.data() + 1536, streamData.data(), streamData.size());
    }
    return cfb;
}

// A version 4 compound file (4096-byte sectors) holding one stream, its directory and the stream after padSectors
// unused sectors: past the 32 MB a reader is handed when padSectors is large enough
inline std::vector<uint8_t> MakeOle2V4SingleStreamAt(std::wstring_view streamName, const std::vector<uint8_t>& streamData, uint32_t padSectors) {
    const uint32_t kSec = 4096, kPerFat = kSec / 4;
    const uint32_t dataSectors = std::max<uint32_t>(1, static_cast<uint32_t>((streamData.size() + kSec - 1) / kSec));
    uint32_t fatSectors = 1;
    while (static_cast<uint64_t>(fatSectors) * kPerFat < static_cast<uint64_t>(fatSectors) + padSectors + 1 + dataSectors) ++fatSectors;
    const uint32_t dirSec = fatSectors + padSectors, firstData = dirSec + 1;
    std::vector<uint8_t> cfb((static_cast<size_t>(firstData) + dataSectors + 1) * kSec, 0);
    auto sectorAt = [&](uint32_t sec) { return cfb.data() + (static_cast<size_t>(sec) + 1) * kSec; };

    static const uint8_t kMagic[8] = { 0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1 };
    std::memcpy(cfb.data(), kMagic, 8);
    PutU16LE(cfb.data() + 24, 0x003Eu);
    PutU16LE(cfb.data() + 26, 0x0004u); // major version 4 (4096-byte sectors)
    PutU16LE(cfb.data() + 28, 0xFFFEu);
    PutU16LE(cfb.data() + 30, 12);
    PutU16LE(cfb.data() + 32, 6);
    PutU32LE(cfb.data() + 40, 1);       // directory sectors
    PutU32LE(cfb.data() + 44, fatSectors);
    PutU32LE(cfb.data() + 48, dirSec);
    PutU32LE(cfb.data() + 56, 4096);
    PutU32LE(cfb.data() + 60, 0xFFFFFFFEu);
    PutU32LE(cfb.data() + 68, 0xFFFFFFFEu);
    for (uint32_t i = 0; i < 109; ++i) PutU32LE(cfb.data() + 76 + i * 4, i < fatSectors ? i : 0xFFFFFFFFu);

    auto setFat = [&](uint32_t sec, uint32_t value) { PutU32LE(sectorAt(sec / kPerFat) + (sec % kPerFat) * 4, value); };
    for (uint32_t s = 0; s < fatSectors * kPerFat; ++s) setFat(s, s < fatSectors ? 0xFFFFFFFDu : 0xFFFFFFFFu);
    setFat(dirSec, 0xFFFFFFFEu);
    for (uint32_t s = 0; s < dataSectors; ++s) setFat(firstData + s, s + 1 < dataSectors ? firstData + s + 1 : 0xFFFFFFFEu);

    auto writeEntry = [](uint8_t* ent, std::wstring_view nm, uint8_t type, uint32_t child, uint32_t start, uint64_t size) {
        const size_t n = std::min<size_t>(nm.size(), 31);
        for (size_t i = 0; i < n; ++i) PutU16LE(ent + i * 2, static_cast<uint16_t>(nm[i]));
        PutU16LE(ent + 64, static_cast<uint16_t>((n + 1) * 2));
        ent[66] = type;
        ent[67] = 1;
        PutU32LE(ent + 68, 0xFFFFFFFFu);
        PutU32LE(ent + 72, 0xFFFFFFFFu);
        PutU32LE(ent + 76, child);
        PutU32LE(ent + 116, start);
        PutU32LE(ent + 120, static_cast<uint32_t>(size));
        PutU32LE(ent + 124, static_cast<uint32_t>(size >> 32));
    };
    writeEntry(sectorAt(dirSec), L"Root Entry", 5, 1, 0xFFFFFFFEu, 0);
    writeEntry(sectorAt(dirSec) + 128, streamName, 2, 0xFFFFFFFFu, firstData, streamData.size());
    if (!streamData.empty()) std::memcpy(sectorAt(firstData), streamData.data(), streamData.size());
    return cfb;
}

// Multi-stream 512B-sector OLE2 Compound File Binary (MS-CFB v3) for .doc ("WordDocument" + "1Table") & .ppt
inline std::vector<uint8_t> MakeOle2MultiStream(const std::vector<std::pair<std::wstring, std::vector<uint8_t>>>& streams) {
    const size_t dirEntries = 1 + streams.size();
    const size_t dirSectors = (dirEntries + 3) / 4;
    size_t dataSectorsTotal = 0;
    std::vector<size_t> streamStartSec(streams.size(), 0);
    std::vector<size_t> streamSecCount(streams.size(), 0);
    for (size_t i = 0; i < streams.size(); ++i) {
        streamStartSec[i] = 1 + dirSectors + dataSectorsTotal;
        streamSecCount[i] = std::max<size_t>(1, (streams[i].second.size() + 511) / 512);
        dataSectorsTotal += streamSecCount[i];
    }
    const size_t totalSectors = 1 + dirSectors + dataSectorsTotal; // Sector 0 = FAT (supports up to 128 sectors = 64 KB)
    std::vector<uint8_t> cfb((1 + totalSectors) * 512, 0);

    static const uint8_t kMagic[8] = { 0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1 };
    std::memcpy(cfb.data(), kMagic, 8);
    PutU16LE(cfb.data() + 24, 0x003Eu);
    PutU16LE(cfb.data() + 26, 0x0003u);
    PutU16LE(cfb.data() + 28, 0xFFFEu);
    PutU16LE(cfb.data() + 30, 9);
    PutU16LE(cfb.data() + 32, 6);
    PutU32LE(cfb.data() + 44, 1); // 1 FAT sector
    PutU32LE(cfb.data() + 48, 1); // first Directory sector = 1
    PutU32LE(cfb.data() + 56, 4096);
    PutU32LE(cfb.data() + 60, 0xFFFFFFFEu);
    PutU32LE(cfb.data() + 68, 0xFFFFFFFEu);
    for (int i = 0; i < 109; ++i) PutU32LE(cfb.data() + 76 + i * 4, 0xFFFFFFFFu);
    PutU32LE(cfb.data() + 76, 0);

    uint8_t* fat = cfb.data() + 512;
    for (size_t i = 0; i < 128; ++i) PutU32LE(fat + i * 4, 0xFFFFFFFFu);
    PutU32LE(fat + 0 * 4, 0xFFFFFFFDu); // FATSECT
    for (size_t ds = 0; ds < dirSectors; ++ds) {
        uint32_t next = (ds + 1 < dirSectors) ? static_cast<uint32_t>(1 + ds + 1) : 0xFFFFFFFEu;
        PutU32LE(fat + (1 + ds) * 4, next);
    }
    for (size_t i = 0; i < streams.size(); ++i) {
        for (size_t s = 0; s < streamSecCount[i]; ++s) {
            const size_t secIdx = streamStartSec[i] + s;
            uint32_t next = (s + 1 < streamSecCount[i]) ? static_cast<uint32_t>(secIdx + 1) : 0xFFFFFFFEu;
            PutU32LE(fat + secIdx * 4, next);
        }
    }

    auto writeDirName = [](uint8_t* ent, std::wstring_view nm) {
        size_t n = std::min<size_t>(nm.size(), 31);
        for (size_t i = 0; i < n; ++i) PutU16LE(ent + i * 2, static_cast<uint16_t>(nm[i]));
        PutU16LE(ent + n * 2, 0);
        PutU16LE(ent + 64, static_cast<uint16_t>((n + 1) * 2));
    };

    uint8_t* dir = cfb.data() + 1024;
    writeDirName(dir, L"Root Entry");
    dir[66] = 5;
    dir[67] = 1;
    PutU32LE(dir + 68, 0xFFFFFFFFu);
    PutU32LE(dir + 72, 0xFFFFFFFFu);
    PutU32LE(dir + 76, streams.empty() ? 0xFFFFFFFFu : 1u);
    PutU32LE(dir + 116, 0xFFFFFFFEu);
    PutU32LE(dir + 120, 0);

    for (size_t i = 0; i < streams.size(); ++i) {
        uint8_t* ent = dir + (1 + i) * 128;
        writeDirName(ent, streams[i].first);
        ent[66] = 2; // Stream
        ent[67] = 1;
        PutU32LE(ent + 68, 0xFFFFFFFFu);
        PutU32LE(ent + 72, (i + 1 < streams.size()) ? static_cast<uint32_t>(1 + i + 1) : 0xFFFFFFFFu);
        PutU32LE(ent + 76, 0xFFFFFFFFu);
        PutU32LE(ent + 116, static_cast<uint32_t>(streamStartSec[i]));
        PutU32LE(ent + 120, static_cast<uint32_t>(streams[i].second.size()));

        if (!streams[i].second.empty()) {
            std::memcpy(cfb.data() + (1 + streamStartSec[i]) * 512, streams[i].second.data(), streams[i].second.size());
        }
    }
    return cfb;
}

// ============================================================================
// Inspection & Hashing Helpers
// ============================================================================
struct TempFileRegistry {
    std::wstring dir;
    std::vector<std::wstring> files;

    explicit TempFileRegistry(const std::wstring& subName) {
        dir = ScratchTestDir() + L"\\" + subName;
        CreateDirectoryW(dir.c_str(), nullptr);
    }

    std::wstring Write(const std::wstring& fileName, const std::vector<uint8_t>& bytes) {
        std::wstring p = dir + L"\\" + fileName;
        PathUtils::WriteFileBytes(p, bytes.data(), bytes.size());
        files.push_back(p);
        return p;
    }

    std::wstring WriteText(const std::wstring& fileName, std::string_view utf8) {
        std::wstring p = dir + L"\\" + fileName;
        PathUtils::WriteFileBytes(p, utf8.data(), utf8.size());
        files.push_back(p);
        return p;
    }

    void Cleanup() {
        for (const auto& f : files) DeleteFileW(f.c_str());
        RemoveDirectoryW(dir.c_str());
    }
};

inline uint64_t HashParsedDoc(const ParsedOfficeDocument& d) {
    uint64_t h = 14695981039346656037ULL;
    auto mixByte = [&](uint8_t b) {
        h ^= b;
        h *= 1099511628211ULL;
    };
    auto mixWStr = [&](std::wstring_view w) {
        for (wchar_t ch : w) {
            uint16_t u = static_cast<uint16_t>(ch);
            mixByte(static_cast<uint8_t>(u & 0xFFu));
            mixByte(static_cast<uint8_t>(u >> 8));
        }
        mixByte(0xFFu);
    };
    auto mixDouble = [&](double v) {
        int64_t q = std::isfinite(v) ? static_cast<int64_t>(std::llround(v * 1e6)) : 0;
        for (int i = 0; i < 8; ++i) mixByte(static_cast<uint8_t>((static_cast<uint64_t>(q) >> (i * 8)) & 0xFFu));
    };

    mixByte(static_cast<uint8_t>(d.kind));
    mixByte(d.isSpreadsheet ? 1u : 0u);
    for (const auto& s : d.sheets) {
        mixWStr(s.name);
        for (const auto& r : s.rows) {
            for (const auto& c : r) mixWStr(c);
            mixByte(0xFEu);
        }
    }
    for (const auto& p : d.paragraphs) {
        mixByte(static_cast<uint8_t>(p.headingLevel));
        mixByte(p.isBullet ? 1u : 0u);
        mixWStr(p.text);
    }
    for (const auto& gp : d.geoPoints) {
        mixDouble(gp.lat);
        mixDouble(gp.lon);
        mixDouble(gp.elevM);
        mixWStr(gp.label);
    }
    return h;
}

inline bool DocContains(const ParsedOfficeDocument& d, std::wstring_view needle) {
    if (d.formatTitle.find(needle) != std::wstring::npos) return true;
    for (const auto& s : d.sheets) {
        if (s.name.find(needle) != std::wstring::npos) return true;
        for (const auto& r : s.rows) {
            for (const auto& c : r) {
                if (c.find(needle) != std::wstring::npos) return true;
            }
        }
    }
    for (const auto& p : d.paragraphs) {
        if (p.text.find(needle) != std::wstring::npos) return true;
    }
    for (const auto& gp : d.geoPoints) {
        if (gp.label.find(needle) != std::wstring::npos) return true;
    }
    return false;
}

inline bool DocContainsCI(const ParsedOfficeDocument& d, std::wstring_view needle) {
    const std::wstring nl = PathUtils::ToLower(needle);
    if (PathUtils::ToLower(d.formatTitle).find(nl) != std::wstring::npos) return true;
    for (const auto& s : d.sheets) {
        if (PathUtils::ToLower(s.name).find(nl) != std::wstring::npos) return true;
        for (const auto& r : s.rows) {
            for (const auto& c : r) {
                if (PathUtils::ToLower(c).find(nl) != std::wstring::npos) return true;
            }
        }
    }
    for (const auto& p : d.paragraphs) {
        if (PathUtils::ToLower(p.text).find(nl) != std::wstring::npos) return true;
    }
    return false;
}

inline bool SheetContains(const ParsedOfficeDocument& d, std::wstring_view sheetName, std::wstring_view needle) {
    for (const auto& s : d.sheets) {
        if (s.name == sheetName) {
            for (const auto& r : s.rows) {
                for (const auto& c : r) {
                    if (c.find(needle) != std::wstring::npos) return true;
                }
            }
        }
    }
    return false;
}

inline bool InspectFails(const std::wstring& path) {
    ParsedOfficeDocument doc;
    return !SpreadsheetDocViewer::InspectOfficeFile(path, doc) || !doc.valid;
}

// ============================================================================
// Wire Protocol Mini-Builders (Thrift Compact, Protobuf, FlatBuffers)
// ============================================================================
struct ThriftCompactWriter {
    std::vector<uint8_t> buf;
    std::vector<int16_t> fieldStack = { 0 };

    void WriteVarint(uint64_t v) {
        while (v >= 0x80u) {
            buf.push_back(static_cast<uint8_t>((v & 0x7Fu) | 0x80u));
            v >>= 7;
        }
        buf.push_back(static_cast<uint8_t>(v));
    }
    void WriteZigZag32(int32_t v) {
        uint32_t zz = (static_cast<uint32_t>(v) << 1) ^ static_cast<uint32_t>(v >> 31);
        WriteVarint(zz);
    }
    void WriteZigZag64(int64_t v) {
        uint64_t zz = (static_cast<uint64_t>(v) << 1) ^ static_cast<uint64_t>(v >> 63);
        WriteVarint(zz);
    }
    void FieldHdr(int16_t fid, uint8_t ctype) {
        int16_t prev = fieldStack.back();
        int16_t delta = static_cast<int16_t>(fid - prev);
        if (delta > 0 && delta <= 15) {
            buf.push_back(static_cast<uint8_t>((delta << 4) | (ctype & 0x0Fu)));
        } else {
            buf.push_back(static_cast<uint8_t>(ctype & 0x0Fu));
            uint32_t zz = (static_cast<uint32_t>(static_cast<int32_t>(fid)) << 1) ^ static_cast<uint32_t>(static_cast<int32_t>(fid) >> 31);
            WriteVarint(zz);
        }
        fieldStack.back() = fid;
    }
    void WriteI32(int16_t fid, int32_t v) { FieldHdr(fid, 5); WriteZigZag32(v); }
    void WriteI64(int16_t fid, int64_t v) { FieldHdr(fid, 6); WriteZigZag64(v); }
    void WriteBinary(int16_t fid, std::string_view s) {
        FieldHdr(fid, 8);
        WriteVarint(s.size());
        AppendStr(buf, s);
    }
    void BeginStructField(int16_t fid) { FieldHdr(fid, 12); fieldStack.push_back(0); }
    void BeginListElemStruct() { fieldStack.push_back(0); }
    void EndStruct() { buf.push_back(0x00); fieldStack.pop_back(); }
    void BeginList(int16_t fid, uint8_t elemType, uint32_t count) {
        FieldHdr(fid, 9);
        if (count < 15) {
            buf.push_back(static_cast<uint8_t>((count << 4) | (elemType & 0x0Fu)));
        } else {
            buf.push_back(static_cast<uint8_t>(0xF0u | (elemType & 0x0Fu)));
            WriteVarint(count);
        }
    }
};

struct ProtoWriter {
    std::vector<uint8_t> buf;
    void WriteVarint(uint64_t v) {
        while (v >= 0x80u) {
            buf.push_back(static_cast<uint8_t>((v & 0x7Fu) | 0x80u));
            v >>= 7;
        }
        buf.push_back(static_cast<uint8_t>(v));
    }
    void WriteTag(uint32_t fieldNum, uint8_t wireType) {
        WriteVarint((static_cast<uint64_t>(fieldNum) << 3) | (wireType & 0x07u));
    }
    void AddVarint(uint32_t fn, uint64_t v) { WriteTag(fn, 0); WriteVarint(v); }
    void AddZigZag(uint32_t fn, int64_t v) {
        uint64_t zz = (static_cast<uint64_t>(v) << 1) ^ static_cast<uint64_t>(v >> 63);
        AddVarint(fn, zz);
    }
    void AddString(uint32_t fn, std::string_view s) {
        WriteTag(fn, 2);
        WriteVarint(s.size());
        AppendStr(buf, s);
    }
    void AddBytes(uint32_t fn, const void* p, size_t n) {
        WriteTag(fn, 2);
        WriteVarint(n);
        AppendBytes(buf, p, n);
    }
    void AddMsg(uint32_t fn, const ProtoWriter& sub) {
        AddBytes(fn, sub.buf.data(), sub.buf.size());
    }
};

// Forward-patching FlatBuffer builder: vtables precede tables, child objects follow parent uoffset slots
struct ForwardFbBuilder {
    std::vector<uint8_t> buf;

    explicit ForwardFbBuilder(const char* fileId4 = nullptr) {
        buf.resize(8, 0);
        if (fileId4) std::memcpy(buf.data() + 4, fileId4, 4);
    }

    void Align(size_t a) {
        while ((buf.size() % a) != 0) buf.push_back(0);
    }

    void PatchRoot(size_t rootTablePos) {
        PutU32LE(buf.data(), static_cast<uint32_t>(rootTablePos));
    }

    void PatchUOffset(size_t slotAddr, size_t targetPos) {
        PutU32LE(buf.data() + slotAddr, static_cast<uint32_t>(targetPos - slotAddr));
    }

    size_t EmitString(std::string_view s) {
        Align(4);
        size_t pos = buf.size();
        AppendU32LE(buf, static_cast<uint32_t>(s.size()));
        AppendStr(buf, s);
        AppendU8(buf, 0);
        return pos;
    }

    size_t EmitBytesVec(const uint8_t* p, size_t n) {
        Align(4);
        size_t pos = buf.size();
        AppendU32LE(buf, static_cast<uint32_t>(n));
        if (n > 0) AppendBytes(buf, p, n);
        return pos;
    }

    size_t EmitI32Vec(const std::vector<int32_t>& vals) {
        Align(4);
        size_t pos = buf.size();
        AppendU32LE(buf, static_cast<uint32_t>(vals.size()));
        for (int32_t v : vals) AppendI32LE(buf, v);
        return pos;
    }

    // Emits a vector of N placeholder uoffset_t slots; returns {vecPos, firstSlotAddr}
    std::pair<size_t, size_t> EmitOffsetVec(uint32_t count) {
        Align(4);
        size_t pos = buf.size();
        AppendU32LE(buf, count);
        size_t firstSlot = buf.size();
        for (uint32_t i = 0; i < count; ++i) AppendU32LE(buf, 0);
        return { pos, firstSlot };
    }

    // Emits a vtable + table with fixed 8-byte aligned slots for every present slot index in `presentSlots`
    struct BuiltTable {
        size_t tablePos = 0;
        std::vector<size_t> slotAddrs; // indexed by slot number
    };

    BuiltTable EmitTable(uint16_t numSlots, const std::vector<std::pair<uint16_t, uint8_t>>& slotSizes) {
        std::vector<uint16_t> relOffs(numSlots, 0);
        uint16_t curOff = 4; // after 4B vtable soffset_t
        for (const auto& kv : slotSizes) {
            uint16_t slot = kv.first;
            uint8_t sz = kv.second;
            uint16_t align = std::min<uint16_t>(sz, 8);
            if (align > 1) {
                while ((curOff % align) != 0) ++curOff;
            }
            relOffs[slot] = curOff;
            curOff = static_cast<uint16_t>(curOff + sz);
        }
        while ((curOff % 4) != 0) ++curOff;

        Align(4);
        size_t vtPos = buf.size();
        uint16_t vtSize = static_cast<uint16_t>(4 + numSlots * 2);
        AppendU16LE(buf, vtSize);
        AppendU16LE(buf, curOff);
        for (uint16_t r : relOffs) AppendU16LE(buf, r);

        Align(8);
        BuiltTable bt;
        bt.tablePos = buf.size();
        bt.slotAddrs.resize(numSlots, 0);
        buf.resize(bt.tablePos + curOff, 0);
        PutU32LE(buf.data() + bt.tablePos, static_cast<uint32_t>(bt.tablePos - vtPos));
        for (uint16_t s = 0; s < numSlots; ++s) {
            if (relOffs[s] != 0) bt.slotAddrs[s] = bt.tablePos + relOffs[s];
        }
        return bt;
    }
};

// ============================================================================
// Synthetic Binary Format Builders
// ============================================================================

// 1. Legacy Excel OLE2 BIFF8 Workbook (.xls) with SST CONTINUE boundary spanning
static std::vector<uint8_t> BuildBiff8Workbook(
    std::string_view sheetNameAscii,
    std::string_view sstStr0,
    std::string_view sstSplitPartA,
    std::string_view sstSplitPartB,
    double numVal,
    int32_t rkIntVal,
    std::string_view formulaCachedStr,
    bool boolVal)
{
    std::vector<uint8_t> wb;
    auto emitRec = [&](uint16_t id, const std::vector<uint8_t>& pay) {
        AppendU16LE(wb, id);
        AppendU16LE(wb, static_cast<uint16_t>(pay.size()));
        AppendBytes(wb, pay.data(), pay.size());
    };

    // BOF (0x0809): BIFF8 Workbook Globals (ver=0x0600, type=0x0005)
    {
        std::vector<uint8_t> p(16, 0);
        PutU16LE(p.data(), 0x0600);
        PutU16LE(p.data() + 2, 0x0005);
        emitRec(0x0809, p);
    }

    // BOUNDSHEET (0x0085) — placeholder bofOffset patched once Globals EOF is emitted
    size_t boundSheetBofPatch = wb.size() + 4;
    {
        std::vector<uint8_t> p;
        AppendU32LE(p, 0); // bofOffset placeholder
        AppendU8(p, 0);    // visible
        AppendU8(p, 0);    // worksheet
        AppendU8(p, static_cast<uint8_t>(sheetNameAscii.size()));
        AppendU8(p, 0x00); // compressed Latin1
        AppendStr(p, sheetNameAscii);
        emitRec(0x0085, p);
    }

    // SST (0x00FC) + CONTINUE (0x003C): String #1 spans across the SST -> CONTINUE record boundary!
    {
        std::vector<uint8_t> sstPay;
        AppendU32LE(sstPay, 2); // cstTotal
        AppendU32LE(sstPay, 2); // cstUnique
        // String 0 (fits inside SST)
        AppendU16LE(sstPay, static_cast<uint16_t>(sstStr0.size()));
        AppendU8(sstPay, 0x00); // fHighByte = 0
        AppendStr(sstPay, sstStr0);
        // String 1 header + Part A (truncated right at end of SST record!)
        uint16_t totalSplitLen = static_cast<uint16_t>(sstSplitPartA.size() + sstSplitPartB.size());
        AppendU16LE(sstPay, totalSplitLen);
        AppendU8(sstPay, 0x00); // fHighByte = 0 in SST
        AppendStr(sstPay, sstSplitPartA);
        emitRec(0x00FC, sstPay);

        // CONTINUE (0x003C): byte 0 = new compression flag (0x01 = UTF-16LE!) for Part B!
        std::vector<uint8_t> contPay;
        AppendU8(contPay, 0x01); // switch to UTF-16LE across CONTINUE boundary to test flag transition!
        for (char c : sstSplitPartB) {
            AppendU16LE(contPay, static_cast<uint16_t>(static_cast<unsigned char>(c)));
        }
        emitRec(0x003C, contPay);
    }

    // Globals EOF (0x000A)
    emitRec(0x000A, {});

    // Patch BOUNDSHEET offset to point at Worksheet BOF
    uint32_t wsBofOffset = static_cast<uint32_t>(wb.size());
    PutU32LE(wb.data() + boundSheetBofPatch, wsBofOffset);

    // Worksheet BOF (0x0809, ver=0x0600, type=0x0010)
    {
        std::vector<uint8_t> p(16, 0);
        PutU16LE(p.data(), 0x0600);
        PutU16LE(p.data() + 2, 0x0010);
        emitRec(0x0809, p);
    }

    // Row 0, Col 0: LABELSST (0x00FD) -> SST[0]
    {
        std::vector<uint8_t> p;
        AppendU16LE(p, 0); AppendU16LE(p, 0); AppendU16LE(p, 0); AppendU32LE(p, 0);
        emitRec(0x00FD, p);
    }
    // Row 0, Col 1: LABELSST (0x00FD) -> SST[1] (CONTINUE-spanning string!)
    {
        std::vector<uint8_t> p;
        AppendU16LE(p, 0); AppendU16LE(p, 1); AppendU16LE(p, 0); AppendU32LE(p, 1);
        emitRec(0x00FD, p);
    }
    // Row 1, Col 0: NUMBER (0x0203)
    {
        std::vector<uint8_t> p;
        AppendU16LE(p, 1); AppendU16LE(p, 0); AppendU16LE(p, 0); AppendF64LE(p, numVal);
        emitRec(0x0203, p);
    }
    // Row 1, Col 1: RK (0x027E) -> 30-bit signed int (bit1=1, bit0=0)
    {
        std::vector<uint8_t> p;
        AppendU16LE(p, 1); AppendU16LE(p, 1); AppendU16LE(p, 0);
        uint32_t rk = (static_cast<uint32_t>(rkIntVal) << 2) | 0x02u;
        AppendU32LE(p, rk);
        emitRec(0x027E, p);
    }
    // Row 1, Col 2..3: MULRK (0x00BD) -> two cent-scaled ints (bit1=1, bit0=1 -> /100.0)
    {
        std::vector<uint8_t> p;
        AppendU16LE(p, 1); // row 1
        AppendU16LE(p, 2); // colFirst = 2
        AppendU16LE(p, 0); AppendU32LE(p, (static_cast<uint32_t>(12345) << 2) | 0x03u); // 123.45
        AppendU16LE(p, 0); AppendU32LE(p, (static_cast<uint32_t>(67800) << 2) | 0x03u); // 678
        AppendU16LE(p, 3); // colLast = 3
        emitRec(0x00BD, p);
    }
    // Row 2, Col 0: FORMULA (0x0006) with cached string result + STRING (0x0207)
    {
        std::vector<uint8_t> fp(20, 0);
        PutU16LE(fp.data(), 2);     // row 2
        PutU16LE(fp.data() + 2, 0); // col 0
        fp[6] = 0x00;               // string result marker
        PutU16LE(fp.data() + 12, 0xFFFFu);
        emitRec(0x0006, fp);

        std::vector<uint8_t> sp;
        AppendU16LE(sp, static_cast<uint16_t>(formulaCachedStr.size()));
        AppendU8(sp, 0x00);
        AppendStr(sp, formulaCachedStr);
        emitRec(0x0207, sp);
    }
    // Row 2, Col 1: BOOLERR (0x0205)
    {
        std::vector<uint8_t> bp = { 2, 0, 1, 0, 0, 0, static_cast<uint8_t>(boolVal ? 1 : 0), 0 };
        emitRec(0x0205, bp);
    }

    // Worksheet EOF
    emitRec(0x000A, {});
    return wb;
}

static std::vector<uint8_t> BuildBiff8Xls(std::string_view sheetNameAscii, std::string_view sstStr0, std::string_view sstSplitPartA,
                                          std::string_view sstSplitPartB, double numVal, int32_t rkIntVal,
                                          std::string_view formulaCachedStr, bool boolVal) {
    return MakeOle2SingleStream(L"Workbook", BuildBiff8Workbook(sheetNameAscii, sstStr0, sstSplitPartA, sstSplitPartB, numVal,
                                                                rkIntVal, formulaCachedStr, boolVal));
}

// 2. SQLite 3 Multi-Page B-Tree Database (.sqlite & .gpkg)
static void AppendSqliteVarint(std::vector<uint8_t>& out, uint64_t v) {
    if (v <= 0x7FULL) {
        out.push_back(static_cast<uint8_t>(v));
        return;
    }
    uint8_t tmp[9] = {};
    int n = 0;
    uint64_t cur = v;
    while (cur > 0 && n < 8) {
        tmp[n++] = static_cast<uint8_t>(cur & 0x7Fu);
        cur >>= 7;
    }
    for (int i = n - 1; i >= 1; --i) out.push_back(static_cast<uint8_t>(tmp[i] | 0x80u));
    out.push_back(tmp[0]);
}

static std::vector<uint8_t> MakeSqliteRecord(const std::vector<std::pair<uint64_t, std::vector<uint8_t>>>& cols) {
    std::vector<uint8_t> hdrBody;
    std::vector<uint8_t> payBody;
    for (const auto& c : cols) {
        AppendSqliteVarint(hdrBody, c.first);
        AppendBytes(payBody, c.second.data(), c.second.size());
    }
    // Total header size includes the varint length of hdrSize itself (1 byte for < 127)
    uint64_t hdrSize = 1 + hdrBody.size();
    std::vector<uint8_t> rec;
    AppendSqliteVarint(rec, hdrSize);
    AppendBytes(rec, hdrBody.data(), hdrBody.size());
    AppendBytes(rec, payBody.data(), payBody.size());
    return rec;
}

static void WriteSqliteLeafPageCells(uint8_t* pageBase, size_t hdrOff, const std::vector<std::pair<uint64_t, std::vector<uint8_t>>>& cells) {
    size_t cellWritePos = 4096;
    std::vector<uint16_t> ptrs;
    for (const auto& kv : cells) {
        std::vector<uint8_t> cell;
        AppendSqliteVarint(cell, kv.second.size());
        AppendSqliteVarint(cell, kv.first); // rowid
        AppendBytes(cell, kv.second.data(), kv.second.size());
        cellWritePos -= cell.size();
        std::memcpy(pageBase + cellWritePos, cell.data(), cell.size());
        ptrs.push_back(static_cast<uint16_t>(cellWritePos));
    }
    pageBase[hdrOff + 0] = 0x0Du; // Table B-Tree Leaf Page
    PutU16BE(pageBase + hdrOff + 1, 0);
    PutU16BE(pageBase + hdrOff + 3, static_cast<uint16_t>(ptrs.size()));
    PutU16BE(pageBase + hdrOff + 5, static_cast<uint16_t>(cellWritePos));
    pageBase[hdrOff + 7] = 0;
    for (size_t i = 0; i < ptrs.size(); ++i) {
        PutU16BE(pageBase + hdrOff + 8 + i * 2, ptrs[i]);
    }
}

static std::vector<uint8_t> BuildSqliteBtreeDb(
    std::string_view tableName,
    std::string_view label0, double val0,
    std::string_view label1, double val1)
{
    std::vector<uint8_t> db(8192, 0); // 2 pages x 4096B
    std::memcpy(db.data(), "SQLite format 3\0", 16);
    PutU16BE(db.data() + 16, 4096); // pageSize
    db[18] = 1; db[19] = 1; db[20] = 0; db[21] = 64; db[22] = 32; db[23] = 32;
    PutU32BE(db.data() + 28, 2);       // pageCount = 2
    PutU32BE(db.data() + 40, 7);       // schema cookie
    PutU32BE(db.data() + 44, 4);       // schema format 4
    PutU32BE(db.data() + 56, 1);       // UTF-8 encoding
    PutU32BE(db.data() + 96, 3045000); // SQLite 3.45.0

    std::string ddl = "CREATE TABLE " + std::string(tableName) + " (id INTEGER PRIMARY KEY, label TEXT, reading REAL)";
    auto textCol = [](std::string_view s) -> std::pair<uint64_t, std::vector<uint8_t>> {
        return { 13ULL + 2ULL * s.size(), std::vector<uint8_t>(s.begin(), s.end()) };
    };
    auto realCol = [](double d) -> std::pair<uint64_t, std::vector<uint8_t>> {
        std::vector<uint8_t> b; AppendF64BE(b, d); return { 7ULL, std::move(b) };
    };

    // Page 1 (hdrOff = 100): sqlite_master row (type='table', name, tbl_name, rootpage=2, sql=ddl)
    std::vector<uint8_t> masterRec = MakeSqliteRecord({
        textCol("table"),
        textCol(tableName),
        textCol(tableName),
        { 1ULL, { 2 } }, // int8 rootpage = 2
        textCol(ddl)
    });
    WriteSqliteLeafPageCells(db.data(), 100, { { 1, masterRec } });

    // Page 2 (hdrOff = 0): user table rows (id is INTEGER PRIMARY KEY -> NULL serial type 0 aliases rowid!)
    std::vector<uint8_t> r0 = MakeSqliteRecord({ { 0ULL, {} }, textCol(label0), realCol(val0) });
    std::vector<uint8_t> r1 = MakeSqliteRecord({ { 0ULL, {} }, textCol(label1), realCol(val1) });
    WriteSqliteLeafPageCells(db.data() + 4096, 0, { { 101, r0 }, { 102, r1 } });
    return db;
}

// A WITHOUT ROWID table: an index b-tree of an interior page (one row in its cell) over two leaves, the last row
// long enough to spill to an overflow page by the index-page rule; the records keep the primary key column first
static std::vector<uint8_t> BuildSqliteWithoutRowidDb(const std::string& longNote) {
    const uint32_t U = 4096;
    std::vector<uint8_t> db(5 * 4096, 0);
    std::memcpy(db.data(), "SQLite format 3\0", 16);
    PutU16BE(db.data() + 16, 4096);
    db[18] = 1; db[19] = 1; db[20] = 0; db[21] = 64; db[22] = 32; db[23] = 32;
    PutU32BE(db.data() + 28, 5);
    PutU32BE(db.data() + 40, 3);
    PutU32BE(db.data() + 44, 4);
    PutU32BE(db.data() + 56, 1);
    PutU32BE(db.data() + 96, 3045000);
    auto textCol = [](std::string_view t) -> std::pair<uint64_t, std::vector<uint8_t>> {
        return { 13ULL + 2ULL * t.size(), std::vector<uint8_t>(t.begin(), t.end()) };
    };
    const std::string ddl = "CREATE TABLE kv (val TEXT, k INTEGER, note TEXT, PRIMARY KEY (k)) WITHOUT ROWID";
    std::vector<uint8_t> masterRec = MakeSqliteRecord({ textCol("table"), textCol("kv"), textCol("kv"), { 1ULL, { 2 } }, textCol(ddl) });
    WriteSqliteLeafPageCells(db.data(), 100, { { 1, masterRec } });

    auto rec = [&](uint8_t k, std::string_view val, std::string_view note) {
        return MakeSqliteRecord({ { 1ULL, { k } }, textCol(val), textCol(note) });
    };
    auto be32 = [](std::vector<uint8_t>& v, uint32_t x) {
        for (int sh = 24; sh >= 0; sh -= 8) v.push_back(static_cast<uint8_t>(x >> sh));
    };
    auto putIndexPage = [](uint8_t* pg, uint8_t type, uint32_t rightMost, const std::vector<std::vector<uint8_t>>& cells) {
        const size_t hdr = (type == 0x02) ? 12 : 8;
        size_t w = 4096;
        std::vector<uint16_t> ptrs;
        for (const auto& c : cells) {
            w -= c.size();
            std::memcpy(pg + w, c.data(), c.size());
            ptrs.push_back(static_cast<uint16_t>(w));
        }
        pg[0] = type;
        PutU16BE(pg + 3, static_cast<uint16_t>(ptrs.size()));
        PutU16BE(pg + 5, static_cast<uint16_t>(w));
        if (type == 0x02) PutU32BE(pg + 8, rightMost);
        for (size_t i = 0; i < ptrs.size(); ++i) PutU16BE(pg + hdr + i * 2, ptrs[i]);
    };

    // page 2: interior index page, its one cell holds row k=2 between leaf 3 (k=1) and the right-most leaf 4 (k=3)
    std::vector<uint8_t> r2 = rec(2, "two", "mid"), ic;
    be32(ic, 3);
    AppendSqliteVarint(ic, r2.size());
    AppendBytes(ic, r2.data(), r2.size());
    putIndexPage(db.data() + 4096, 0x02, 4, { ic });

    std::vector<uint8_t> r1 = rec(1, "one", "first"), lc1;
    AppendSqliteVarint(lc1, r1.size());
    AppendBytes(lc1, r1.data(), r1.size());
    putIndexPage(db.data() + 2 * 4096, 0x0A, 0, { lc1 });

    // page 4: the long row keeps M bytes on the page (index pages: X = ((U-12)*64/255)-23), the rest on page 5
    std::vector<uint8_t> r3 = rec(3, "three", longNote), lc3;
    const uint32_t X = ((U - 12) * 64 / 255) - 23, M = ((U - 12) * 32 / 255) - 23;
    const size_t P = r3.size();
    const size_t K = M + (P - M) % (U - 4);
    const size_t local = (K <= X) ? K : M;
    AppendSqliteVarint(lc3, P);
    AppendBytes(lc3, r3.data(), local);
    be32(lc3, 5);
    putIndexPage(db.data() + 3 * 4096, 0x0A, 0, { lc3 });
    uint8_t* ov = db.data() + 4 * 4096;
    PutU32BE(ov, 0);
    std::memcpy(ov + 4, r3.data() + local, P - local);
    return db;
}

static std::vector<uint8_t> BuildGeoPackageDb(
    std::string_view name0, double lat0, double lon0,
    std::string_view name1, double lat1, double lon1)
{
    std::vector<uint8_t> db(8192, 0);
    std::memcpy(db.data(), "SQLite format 3\0", 16);
    PutU16BE(db.data() + 16, 4096);
    db[18] = 1; db[19] = 1;
    PutU32BE(db.data() + 28, 2);
    PutU32BE(db.data() + 56, 1);
    std::memcpy(db.data() + 68, "GP10", 4); // GeoPackage 1.0 application_id

    auto textCol = [](std::string_view s) -> std::pair<uint64_t, std::vector<uint8_t>> {
        return { 13ULL + 2ULL * s.size(), std::vector<uint8_t>(s.begin(), s.end()) };
    };
    auto gpkgPointCol = [](double lon, double lat) -> std::pair<uint64_t, std::vector<uint8_t>> {
        std::vector<uint8_t> b;
        // GeoPackage Binary Header: 'G','P', version=0, flags=0x01 (little-endian, no envelope), srs_id=4326
        AppendU8(b, 'G'); AppendU8(b, 'P'); AppendU8(b, 0x00); AppendU8(b, 0x01);
        AppendI32LE(b, 4326);
        // Standard WKB Point (LE=1, wkbType=1, X=lon, Y=lat)
        AppendU8(b, 0x01);
        AppendU32LE(b, 1);
        AppendF64LE(b, lon);
        AppendF64LE(b, lat);
        return { 12ULL + 2ULL * b.size(), std::move(b) };
    };

    std::string ddl = "CREATE TABLE landmarks (fid INTEGER PRIMARY KEY, title TEXT, geom POINT)";
    std::vector<uint8_t> masterRec = MakeSqliteRecord({
        textCol("table"), textCol("landmarks"), textCol("landmarks"), { 1ULL, { 2 } }, textCol(ddl)
    });
    WriteSqliteLeafPageCells(db.data(), 100, { { 1, masterRec } });

    std::vector<uint8_t> r0 = MakeSqliteRecord({ { 0ULL, {} }, textCol(name0), gpkgPointCol(lon0, lat0) });
    std::vector<uint8_t> r1 = MakeSqliteRecord({ { 0ULL, {} }, textCol(name1), gpkgPointCol(lon1, lat1) });
    WriteSqliteLeafPageCells(db.data() + 4096, 0, { { 1, r0 }, { 2, r1 } });
    return db;
}

// 3. Apache Parquet (.parquet — Thrift Compact Footer + PLAIN Data Pages)
static std::vector<uint8_t> BuildParquetFile(
    int32_t id0, double temp0, std::string_view tag0,
    int32_t id1, double temp1, std::string_view tag1)
{
    std::vector<uint8_t> out;
    AppendStr(out, "PAR1");

    auto appendDataPage = [&](const std::vector<uint8_t>& plainBytes, int32_t nVals) -> std::pair<int64_t, int64_t> {
        int64_t pageOff = static_cast<int64_t>(out.size());
        ThriftCompactWriter ph;
        ph.WriteI32(1, 0); // DATA_PAGE
        ph.WriteI32(2, static_cast<int32_t>(plainBytes.size()));
        ph.WriteI32(3, static_cast<int32_t>(plainBytes.size()));
        ph.BeginStructField(5); // DataPageHeader
        ph.WriteI32(1, nVals);
        ph.WriteI32(2, 0); // PLAIN
        ph.WriteI32(3, 0);
        ph.WriteI32(4, 0);
        ph.EndStruct();
        ph.EndStruct();
        AppendBytes(out, ph.buf.data(), ph.buf.size());
        AppendBytes(out, plainBytes.data(), plainBytes.size());
        int64_t totalSz = static_cast<int64_t>(out.size()) - pageOff;
        return { pageOff, totalSz };
    };

    std::vector<uint8_t> col0; AppendI32LE(col0, id0); AppendI32LE(col0, id1);
    std::vector<uint8_t> col1; AppendF64LE(col1, temp0); AppendF64LE(col1, temp1);
    std::vector<uint8_t> col2;
    AppendU32LE(col2, static_cast<uint32_t>(tag0.size())); AppendStr(col2, tag0);
    AppendU32LE(col2, static_cast<uint32_t>(tag1.size())); AppendStr(col2, tag1);

    auto [off0, sz0] = appendDataPage(col0, 2);
    auto [off1, sz1] = appendDataPage(col1, 2);
    auto [off2, sz2] = appendDataPage(col2, 2);

    ThriftCompactWriter fm;
    fm.WriteI32(1, 2); // version = 2
    fm.BeginList(2, 12, 4); // schema: root + 3 REQUIRED leaf columns
    // Root
    fm.BeginListElemStruct();
    fm.WriteBinary(4, "telemetry_schema");
    fm.WriteI32(5, 3); // num_children = 3
    fm.EndStruct();
    // Leaf 0: sensor_id (INT32 = 1)
    fm.BeginListElemStruct();
    fm.WriteI32(1, 1); fm.WriteI32(3, 0); fm.WriteBinary(4, "sensor_id");
    fm.EndStruct();
    // Leaf 1: celsius (DOUBLE = 5)
    fm.BeginListElemStruct();
    fm.WriteI32(1, 5); fm.WriteI32(3, 0); fm.WriteBinary(4, "celsius");
    fm.EndStruct();
    // Leaf 2: unit_tag (BYTE_ARRAY = 6, UTF8 = 0)
    fm.BeginListElemStruct();
    fm.WriteI32(1, 6); fm.WriteI32(3, 0); fm.WriteBinary(4, "unit_tag"); fm.WriteI32(6, 0);
    fm.EndStruct();

    fm.WriteI64(3, 2); // num_rows = 2
    fm.BeginList(4, 12, 1); // 1 RowGroup
    fm.BeginListElemStruct();
    fm.BeginList(1, 12, 3); // 3 ColumnChunks

    auto writeChunk = [&](int32_t physType, std::string_view colName, int64_t off, int64_t sz) {
        fm.BeginListElemStruct();
        fm.WriteI64(2, off);
        fm.BeginStructField(3); // ColumnMetaData
        fm.WriteI32(1, physType);
        fm.BeginList(2, 5, 1); fm.WriteZigZag32(0); // PLAIN
        fm.BeginList(3, 8, 1); fm.WriteVarint(colName.size()); AppendStr(fm.buf, colName);
        fm.WriteI32(4, 0); // UNCOMPRESSED
        fm.WriteI64(5, 2); // num_values = 2
        fm.WriteI64(6, sz);
        fm.WriteI64(7, sz);
        fm.WriteI64(9, off);
        fm.EndStruct();
        fm.EndStruct();
    };
    writeChunk(1, "sensor_id", off0, sz0);
    writeChunk(5, "celsius", off1, sz1);
    writeChunk(6, "unit_tag", off2, sz2);

    fm.WriteI64(2, sz0 + sz1 + sz2);
    fm.WriteI64(3, 2);
    fm.EndStruct(); // End RowGroup
    fm.WriteBinary(6, "Explorer2Stage15ParquetWriter");
    fm.EndStruct(); // End FileMetaData

    AppendBytes(out, fm.buf.data(), fm.buf.size());
    AppendU32LE(out, static_cast<uint32_t>(fm.buf.size()));
    AppendStr(out, "PAR1");
    return out;
}

// Parquet columns whose numbers stand for something else, one row: DATE (INT32, logicalType DATE),
// TIMESTAMP(MICROS) (INT64, logicalType TIMESTAMP {isAdjustedToUTC, unit MICROS}), DECIMAL(9,2) as INT32 with the
// old convertedType + scale, and DECIMAL(9,3) as FIXED_LEN_BYTE_ARRAY(4) with logicalType DECIMAL {scale, precision}
static std::vector<uint8_t> BuildParquetLogicalFile() {
    std::vector<uint8_t> out;
    AppendStr(out, "PAR1");
    auto appendDataPage = [&](const std::vector<uint8_t>& plainBytes) -> std::pair<int64_t, int64_t> {
        const int64_t pageOff = static_cast<int64_t>(out.size());
        ThriftCompactWriter ph;
        ph.WriteI32(1, 0);
        ph.WriteI32(2, static_cast<int32_t>(plainBytes.size()));
        ph.WriteI32(3, static_cast<int32_t>(plainBytes.size()));
        ph.BeginStructField(5);
        ph.WriteI32(1, 1); ph.WriteI32(2, 0); ph.WriteI32(3, 0); ph.WriteI32(4, 0);
        ph.EndStruct();
        ph.EndStruct();
        AppendBytes(out, ph.buf.data(), ph.buf.size());
        AppendBytes(out, plainBytes.data(), plainBytes.size());
        return { pageOff, static_cast<int64_t>(out.size()) - pageOff };
    };
    std::vector<uint8_t> cDate; AppendI32LE(cDate, 19723);                  // 2024-01-01
    std::vector<uint8_t> cTs;   AppendI64LE(cTs, 1704112496789012LL);       // 2024-01-01 12:34:56.789012
    std::vector<uint8_t> cDec;  AppendI32LE(cDec, -12345);                  // -123.45
    const std::vector<uint8_t> cFix = { 0x00, 0x12, 0xD6, 0x87 };           // 1234567 -> 1234.567
    const auto p0 = appendDataPage(cDate), p1 = appendDataPage(cTs), p2 = appendDataPage(cDec), p3 = appendDataPage(cFix);

    ThriftCompactWriter fm;
    fm.WriteI32(1, 2);
    fm.BeginList(2, 12, 5);
    fm.BeginListElemStruct(); fm.WriteBinary(4, "orders"); fm.WriteI32(5, 4); fm.EndStruct();
    fm.BeginListElemStruct(); fm.WriteI32(1, 1); fm.WriteI32(3, 0); fm.WriteBinary(4, "day");
    fm.BeginStructField(10); fm.BeginStructField(6); fm.EndStruct(); fm.EndStruct(); fm.EndStruct();
    fm.BeginListElemStruct(); fm.WriteI32(1, 2); fm.WriteI32(3, 0); fm.WriteBinary(4, "at");
    fm.BeginStructField(10); fm.BeginStructField(8); fm.FieldHdr(1, 1); fm.BeginStructField(2); fm.BeginStructField(2); fm.EndStruct();
    fm.EndStruct(); fm.EndStruct(); fm.EndStruct(); fm.EndStruct();
    fm.BeginListElemStruct(); fm.WriteI32(1, 1); fm.WriteI32(3, 0); fm.WriteBinary(4, "amount"); fm.WriteI32(6, 5); fm.WriteI32(7, 2);
    fm.WriteI32(8, 9); fm.EndStruct();
    fm.BeginListElemStruct(); fm.WriteI32(1, 7); fm.WriteI32(2, 4); fm.WriteI32(3, 0); fm.WriteBinary(4, "weight");
    fm.BeginStructField(10); fm.BeginStructField(5); fm.WriteI32(1, 3); fm.WriteI32(2, 9); fm.EndStruct(); fm.EndStruct(); fm.EndStruct();
    fm.WriteI64(3, 1);
    fm.BeginList(4, 12, 1);
    fm.BeginListElemStruct();
    fm.BeginList(1, 12, 4);
    auto writeChunk = [&](int32_t physType, std::string_view colName, std::pair<int64_t, int64_t> pg) {
        fm.BeginListElemStruct();
        fm.WriteI64(2, pg.first);
        fm.BeginStructField(3);
        fm.WriteI32(1, physType);
        fm.BeginList(2, 5, 1); fm.WriteZigZag32(0);
        fm.BeginList(3, 8, 1); fm.WriteVarint(colName.size()); AppendStr(fm.buf, colName);
        fm.WriteI32(4, 0);
        fm.WriteI64(5, 1);
        fm.WriteI64(6, pg.second);
        fm.WriteI64(7, pg.second);
        fm.WriteI64(9, pg.first);
        fm.EndStruct();
        fm.EndStruct();
    };
    writeChunk(1, "day", p0);
    writeChunk(2, "at", p1);
    writeChunk(1, "amount", p2);
    writeChunk(7, "weight", p3);
    fm.WriteI64(2, p0.second + p1.second + p2.second + p3.second);
    fm.WriteI64(3, 1);
    fm.EndStruct();
    fm.EndStruct();
    AppendBytes(out, fm.buf.data(), fm.buf.size());
    AppendU32LE(out, static_cast<uint32_t>(fm.buf.size()));
    AppendStr(out, "PAR1");
    return out;
}

// 4. Apache Avro OCF (.avro — "null" and "deflate" codecs)
static void AppendAvroZigZag(std::vector<uint8_t>& b, int64_t v) {
    uint64_t zz = (static_cast<uint64_t>(v) << 1) ^ static_cast<uint64_t>(v >> 63);
    while (zz >= 0x80u) {
        b.push_back(static_cast<uint8_t>((zz & 0x7Fu) | 0x80u));
        zz >>= 7;
    }
    b.push_back(static_cast<uint8_t>(zz));
}
static void AppendAvroBytes(std::vector<uint8_t>& b, std::string_view s) {
    AppendAvroZigZag(b, static_cast<int64_t>(s.size()));
    AppendStr(b, s);
}

static std::vector<uint8_t> BuildAvroOcfFile(
    bool useDeflate,
    int64_t seq0, std::string_view host0, double cpu0,
    int64_t seq1, std::string_view host1, double cpu1)
{
    std::vector<uint8_t> out = { 'O', 'b', 'j', 0x01 };
    std::string schemaJson =
        R"({"type":"record","name":"NodeMetric","fields":[{"name":"seq","type":"long"},{"name":"host","type":"string"},{"name":"cpu","type":"double"}]})";

    // Header metadata map with 2 entries: avro.schema & avro.codec
    AppendAvroZigZag(out, 2);
    AppendAvroBytes(out, "avro.schema");
    AppendAvroBytes(out, schemaJson);
    AppendAvroBytes(out, "avro.codec");
    AppendAvroBytes(out, useDeflate ? "deflate" : "null");
    AppendAvroZigZag(out, 0); // end of map

    uint8_t sync[16] = { 0xA1,0xB2,0xC3,0xD4,0xE5,0xF6,0x17,0x28,0x39,0x4A,0x5B,0x6C,0x7D,0x8E,0x9F,0x10 };
    AppendBytes(out, sync, 16);

    std::vector<uint8_t> blockRaw;
    AppendAvroZigZag(blockRaw, seq0); AppendAvroBytes(blockRaw, host0); AppendF64LE(blockRaw, cpu0);
    AppendAvroZigZag(blockRaw, seq1); AppendAvroBytes(blockRaw, host1); AppendF64LE(blockRaw, cpu1);

    std::vector<uint8_t> blockPay = useDeflate ? MakeDeflateStored(blockRaw) : blockRaw;
    AppendAvroZigZag(out, 2); // 2 objects
    AppendAvroZigZag(out, static_cast<int64_t>(blockPay.size()));
    AppendBytes(out, blockPay.data(), blockPay.size());
    AppendBytes(out, sync, 16);
    return out;
}

// 5. MongoDB BSON (.bson — Nested Document, Array, ObjectId, UTC Datetime, Double, Int32)
static std::vector<uint8_t> BuildBsonDoc(std::string_view svcName, int32_t portVal, double latencyMs, uint8_t oidTail) {
    std::vector<uint8_t> body;
    // 0x07 ObjectId "_id"
    AppendU8(body, 0x07); AppendStr(body, "_id"); AppendU8(body, 0);
    uint8_t oid[12] = { 0x65,0xA0,0x11,0x22,0x33,0x44,0x55,0x66,0x77,0x88,0x99, oidTail };
    AppendBytes(body, oid, 12);

    // 0x02 UTF-8 "service"
    AppendU8(body, 0x02); AppendStr(body, "service"); AppendU8(body, 0);
    AppendI32LE(body, static_cast<int32_t>(svcName.size() + 1));
    AppendStr(body, svcName); AppendU8(body, 0);

    // 0x10 Int32 "port"
    AppendU8(body, 0x10); AppendStr(body, "port"); AppendU8(body, 0);
    AppendI32LE(body, portVal);

    // 0x09 UTC Datetime "created_at" (2025-01-15 00:00:00 UTC = 1736899200000 ms)
    AppendU8(body, 0x09); AppendStr(body, "created_at"); AppendU8(body, 0);
    AppendI64LE(body, 1736899200000LL);

    // 0x03 Nested Document "metrics" { "latency_ms": double }
    std::vector<uint8_t> sub;
    AppendU8(sub, 0x01); AppendStr(sub, "latency_ms"); AppendU8(sub, 0);
    AppendF64LE(sub, latencyMs);
    std::vector<uint8_t> subDoc;
    AppendI32LE(subDoc, static_cast<int32_t>(4 + sub.size() + 1));
    AppendBytes(subDoc, sub.data(), sub.size());
    AppendU8(subDoc, 0);

    AppendU8(body, 0x03); AppendStr(body, "metrics"); AppendU8(body, 0);
    AppendBytes(body, subDoc.data(), subDoc.size());

    std::vector<uint8_t> doc;
    AppendI32LE(doc, static_cast<int32_t>(4 + body.size() + 1));
    AppendBytes(doc, body.data(), body.size());
    AppendU8(doc, 0x00);
    return doc;
}

// 6. NumPy .npy (v1.0 2D float64 matrix)
static std::vector<uint8_t> BuildNpy2D(double a00, double a01, double a10, double a11) {
    std::string hdr = "{'descr': '<f8', 'fortran_order': False, 'shape': (2, 2), }";
    while (((10 + hdr.size() + 1) % 64) != 0) hdr.push_back(' ');
    hdr.push_back('\n');

    std::vector<uint8_t> out = { 0x93, 'N', 'U', 'M', 'P', 'Y', 1, 0 };
    AppendU16LE(out, static_cast<uint16_t>(hdr.size()));
    AppendStr(out, hdr);
    AppendF64LE(out, a00); AppendF64LE(out, a01);
    AppendF64LE(out, a10); AppendF64LE(out, a11);
    return out;
}

// 7. RFC 8949 CBOR Array of 2 Maps
static std::vector<uint8_t> BuildCborArray(std::string_view dev0, uint16_t rpm0, std::string_view dev1, uint16_t rpm1) {
    std::vector<uint8_t> b;
    auto putText = [&](std::string_view s) {
        AppendU8(b, static_cast<uint8_t>(0x60u | s.size())); // major 3, len < 24
        AppendStr(b, s);
    };
    AppendU8(b, 0x82u); // array(2)
    for (int i = 0; i < 2; ++i) {
        std::string_view dv = (i == 0) ? dev0 : dev1;
        uint16_t rv = (i == 0) ? rpm0 : rpm1;
        AppendU8(b, 0xA2u); // map(2)
        putText("device");
        putText(dv);
        putText("rpm");
        AppendU8(b, 0x19u); // uint16 BE
        AppendU16BE(b, rv);
    }
    return b;
}

// 8. MessagePack Array of 2 Maps
static std::vector<uint8_t> BuildMsgPackArray(std::string_view ch0, double gain0, std::string_view ch1, double gain1) {
    std::vector<uint8_t> b;
    auto putStr = [&](std::string_view s) {
        AppendU8(b, static_cast<uint8_t>(0xA0u | s.size())); // fixstr
        AppendStr(b, s);
    };
    AppendU8(b, 0x92u); // fixarray(2)
    for (int i = 0; i < 2; ++i) {
        AppendU8(b, 0x82u); // fixmap(2)
        putStr("channel");
        putStr(i == 0 ? ch0 : ch1);
        putStr("gain_db");
        AppendU8(b, 0xCBu); // float64 BE
        AppendF64BE(b, i == 0 ? gain0 : gain1);
    }
    return b;
}

// 9. ONNX Protobuf Model (.onnx)
static std::vector<uint8_t> BuildOnnxModel(std::string_view graphName, std::string_view opType, float w0, float w1) {
    ProtoWriter node;
    node.AddString(1, "input_x");
    node.AddString(1, "weight_w");
    node.AddString(2, "output_y");
    node.AddString(3, "layer0_op");
    node.AddString(4, opType);

    ProtoWriter initTensor;
    initTensor.AddVarint(1, 2); // dims = [2]
    initTensor.AddVarint(2, 1); // FLOAT32
    initTensor.AddString(8, "weight_w");
    std::vector<uint8_t> rawFloats;
    AppendF32LE(rawFloats, w0);
    AppendF32LE(rawFloats, w1);
    initTensor.AddBytes(9, rawFloats.data(), rawFloats.size());

    ProtoWriter dim0; dim0.AddVarint(1, 1);
    ProtoWriter dim1; dim1.AddVarint(1, 2);
    ProtoWriter shape; shape.AddMsg(1, dim0); shape.AddMsg(1, dim1);
    ProtoWriter ttype; ttype.AddVarint(1, 1); ttype.AddMsg(2, shape);
    ProtoWriter typeProto; typeProto.AddMsg(1, ttype);
    ProtoWriter inVi; inVi.AddString(1, "input_x"); inVi.AddMsg(2, typeProto);

    ProtoWriter graph;
    graph.AddMsg(1, node);
    graph.AddString(2, graphName);
    graph.AddMsg(5, initTensor);
    graph.AddMsg(11, inVi);

    ProtoWriter opset;
    opset.AddString(1, "ai.onnx");
    opset.AddVarint(2, 18);

    ProtoWriter model;
    model.AddVarint(1, 9); // ir_version = 9
    model.AddString(2, "Explorer2TestSuite");
    model.AddString(3, "2.4");
    model.AddMsg(7, graph);
    model.AddMsg(8, opset);
    return model.buf;
}

// 10. PyTorch ZIP + Pickle VM Checkpoint (.pt)
static std::vector<uint8_t> BuildPyTorchCheckpoint(std::string_view paramName, float w0, float w1, float w2, float w3) {
    // Pickle Protocol 4 building state_dict = { paramName: _rebuild_tensor_v2(BINPERSID, 0, (2, 2), (2, 1), False, ()) }
    std::vector<uint8_t> pkl;
    auto putShortStr = [&](std::string_view s) {
        AppendU8(pkl, 0x8Cu);
        AppendU8(pkl, static_cast<uint8_t>(s.size()));
        AppendStr(pkl, s);
    };

    AppendU8(pkl, 0x80u); AppendU8(pkl, 4); // PROTO 4
    AppendU8(pkl, '}');                     // EMPTY_DICT
    putShortStr(paramName);                 // key

    // GLOBAL torch._utils._rebuild_tensor_v2
    AppendU8(pkl, 'c');
    AppendStr(pkl, "torch._utils\n_rebuild_tensor_v2\n");

    // Args tuple: (BINPERSID(("storage", FloatStorage, "0", "cpu", 4)), 0, (2, 2), (2, 1), False, ())
    AppendU8(pkl, '('); // MARK for args tuple
    AppendU8(pkl, '('); // MARK for persistent_id tuple
    putShortStr("storage");
    AppendU8(pkl, 'c'); AppendStr(pkl, "torch\nFloatStorage\n");
    putShortStr("0");
    putShortStr("cpu");
    AppendU8(pkl, 'K'); AppendU8(pkl, 4);
    AppendU8(pkl, 't'); // TUPLE -> persistent_id
    AppendU8(pkl, 'Q'); // BINPERSID -> Storage

    AppendU8(pkl, 'K'); AppendU8(pkl, 0); // storage_offset = 0
    AppendU8(pkl, 'K'); AppendU8(pkl, 2); AppendU8(pkl, 'K'); AppendU8(pkl, 2); AppendU8(pkl, 0x86u); // shape (2, 2)
    AppendU8(pkl, 'K'); AppendU8(pkl, 2); AppendU8(pkl, 'K'); AppendU8(pkl, 1); AppendU8(pkl, 0x86u); // stride (2, 1)
    AppendU8(pkl, 0x89u); // NEWFALSE
    AppendU8(pkl, ')');   // EMPTY_TUPLE
    AppendU8(pkl, 't');   // TUPLE -> args
    AppendU8(pkl, 'R');   // REDUCE -> Tensor
    AppendU8(pkl, 's');   // SETITEM -> records into state_dict!
    AppendU8(pkl, '.');   // STOP

    std::vector<uint8_t> weights;
    AppendF32LE(weights, w0); AppendF32LE(weights, w1);
    AppendF32LE(weights, w2); AppendF32LE(weights, w3);

    return MakeZipStoreArchive({
        { "archive/version", { '3', '\n' } },
        { "archive/data.pkl", std::move(pkl) },
        { "archive/data/0", std::move(weights) }
    });
}

// 11. TensorFlow Lite FlatBuffer Model (.tflite)
static std::vector<uint8_t> BuildTfLiteModel(std::string_view tensorName, int32_t builtinOpCode, float firstWeight) {
    ForwardFbBuilder fb("TFL3");

    // Root Model table: slots 0(u32), 1(off), 2(off), 3(off), 4(off)
    auto model = fb.EmitTable(5, { {0, 4}, {1, 4}, {2, 4}, {3, 4}, {4, 4} });
    fb.PatchRoot(model.tablePos);
    PutU32LE(fb.buf.data() + model.slotAddrs[0], 3);
    fb.PatchUOffset(model.slotAddrs[3], fb.EmitString("Stage15_TFLite"));

    // OperatorCodes vector (1 element)
    auto [ocVec, ocSlot0] = fb.EmitOffsetVec(1);
    fb.PatchUOffset(model.slotAddrs[1], ocVec);
    auto oc0 = fb.EmitTable(4, { {0, 1}, {3, 4} });
    fb.PatchUOffset(ocSlot0, oc0.tablePos);
    fb.buf[oc0.slotAddrs[0]] = static_cast<uint8_t>(builtinOpCode);
    PutU32LE(fb.buf.data() + oc0.slotAddrs[3], static_cast<uint32_t>(builtinOpCode));

    // Buffers vector (2 elements: buffer 0 empty, buffer 1 has 2 float32 weights)
    auto [bufVec, bufSlot0] = fb.EmitOffsetVec(2);
    fb.PatchUOffset(model.slotAddrs[4], bufVec);
    auto b0 = fb.EmitTable(1, {});
    fb.PatchUOffset(bufSlot0, b0.tablePos);
    auto b1 = fb.EmitTable(1, { {0, 4} });
    fb.PatchUOffset(bufSlot0 + 4, b1.tablePos);
    std::vector<uint8_t> wbytes;
    AppendF32LE(wbytes, firstWeight);
    AppendF32LE(wbytes, firstWeight + 1.0f);
    fb.PatchUOffset(b1.slotAddrs[0], fb.EmitBytesVec(wbytes.data(), wbytes.size()));

    // SubGraphs vector (1 element)
    auto [sgVec, sgSlot0] = fb.EmitOffsetVec(1);
    fb.PatchUOffset(model.slotAddrs[2], sgVec);
    auto sg = fb.EmitTable(5, { {0, 4}, {3, 4}, {4, 4} });
    fb.PatchUOffset(sgSlot0, sg.tablePos);
    fb.PatchUOffset(sg.slotAddrs[4], fb.EmitString("main"));

    // Tensor 0 inside SubGraph
    auto [tVec, tSlot0] = fb.EmitOffsetVec(1);
    fb.PatchUOffset(sg.slotAddrs[0], tVec);
    auto t0 = fb.EmitTable(4, { {0, 4}, {1, 1}, {2, 4}, {3, 4} });
    fb.PatchUOffset(tSlot0, t0.tablePos);
    fb.PatchUOffset(t0.slotAddrs[0], fb.EmitI32Vec({ 1, 2 }));
    fb.buf[t0.slotAddrs[1]] = 0; // FLOAT32
    PutU32LE(fb.buf.data() + t0.slotAddrs[2], 1); // buffer #1
    fb.PatchUOffset(t0.slotAddrs[3], fb.EmitString(tensorName));

    // Operator 0 inside SubGraph
    auto [opVec, opSlot0] = fb.EmitOffsetVec(1);
    fb.PatchUOffset(sg.slotAddrs[3], opVec);
    auto op0 = fb.EmitTable(3, { {0, 4}, {1, 4}, {2, 4} });
    fb.PatchUOffset(opSlot0, op0.tablePos);
    PutU32LE(fb.buf.data() + op0.slotAddrs[0], 0);
    fb.PatchUOffset(op0.slotAddrs[1], fb.EmitI32Vec({ 0 }));
    fb.PatchUOffset(op0.slotAddrs[2], fb.EmitI32Vec({ 0 }));
    return fb.buf;
}

// A quantized TFLite model: operators past the old short name list (GELU = 150 behind the deprecated 127 placeholder,
// RESIZE_NEAREST_NEIGHBOR = 97), an INT8 input with scale / zero point, a UINT16 output (type 16), the subgraph's
// inputs and outputs, a signature def and a min_runtime_version metadata entry
static std::vector<uint8_t> BuildTfLiteQuantModel() {
    ForwardFbBuilder fb("TFL3");
    auto model = fb.EmitTable(8, { {0, 4}, {1, 4}, {2, 4}, {3, 4}, {4, 4}, {6, 4}, {7, 4} });
    fb.PatchRoot(model.tablePos);
    PutU32LE(fb.buf.data() + model.slotAddrs[0], 3);
    fb.PatchUOffset(model.slotAddrs[3], fb.EmitString("quant"));

    auto [ocVec, ocSlot0] = fb.EmitOffsetVec(2);
    fb.PatchUOffset(model.slotAddrs[1], ocVec);
    auto ocA = fb.EmitTable(4, { {0, 1}, {3, 4} });
    fb.PatchUOffset(ocSlot0, ocA.tablePos);
    fb.buf[ocA.slotAddrs[0]] = 127; // PLACEHOLDER_FOR_GREATER_OP_CODES
    PutU32LE(fb.buf.data() + ocA.slotAddrs[3], 150);
    auto ocB = fb.EmitTable(4, { {0, 1} });
    fb.PatchUOffset(ocSlot0 + 4, ocB.tablePos);
    fb.buf[ocB.slotAddrs[0]] = 97;

    auto [bufVec, bufSlot0] = fb.EmitOffsetVec(2);
    fb.PatchUOffset(model.slotAddrs[4], bufVec);
    auto b0 = fb.EmitTable(1, {});
    fb.PatchUOffset(bufSlot0, b0.tablePos);
    auto b1 = fb.EmitTable(1, { {0, 4} });
    fb.PatchUOffset(bufSlot0 + 4, b1.tablePos);
    const char ver[] = "1.14.0";
    fb.PatchUOffset(b1.slotAddrs[0], fb.EmitBytesVec(reinterpret_cast<const uint8_t*>(ver), 7)); // with its NUL

    auto [sgVec, sgSlot0] = fb.EmitOffsetVec(1);
    fb.PatchUOffset(model.slotAddrs[2], sgVec);
    auto sg = fb.EmitTable(5, { {0, 4}, {1, 4}, {2, 4}, {3, 4}, {4, 4} });
    fb.PatchUOffset(sgSlot0, sg.tablePos);
    fb.PatchUOffset(sg.slotAddrs[4], fb.EmitString("main"));
    fb.PatchUOffset(sg.slotAddrs[1], fb.EmitI32Vec({ 0 }));
    fb.PatchUOffset(sg.slotAddrs[2], fb.EmitI32Vec({ 1 }));

    auto [tVec, tSlot0] = fb.EmitOffsetVec(2);
    fb.PatchUOffset(sg.slotAddrs[0], tVec);
    auto t0 = fb.EmitTable(5, { {0, 4}, {1, 1}, {3, 4}, {4, 4} });
    fb.PatchUOffset(tSlot0, t0.tablePos);
    fb.PatchUOffset(t0.slotAddrs[0], fb.EmitI32Vec({ 1, 8 }));
    fb.buf[t0.slotAddrs[1]] = 9; // INT8
    fb.PatchUOffset(t0.slotAddrs[3], fb.EmitString("input"));
    auto q = fb.EmitTable(6, { {2, 4}, {3, 4} });
    fb.PatchUOffset(t0.slotAddrs[4], q.tablePos);
    fb.Align(4);
    const size_t scaleVec = fb.buf.size();
    AppendU32LE(fb.buf, 1);
    AppendF32LE(fb.buf, 0.5f);
    fb.PatchUOffset(q.slotAddrs[2], scaleVec);
    while (((fb.buf.size() + 4) % 8) != 0) fb.buf.push_back(0);
    const size_t zeroVec = fb.buf.size();
    AppendU32LE(fb.buf, 1);
    AppendI64LE(fb.buf, -3);
    fb.PatchUOffset(q.slotAddrs[3], zeroVec);
    auto t1 = fb.EmitTable(4, { {0, 4}, {1, 1}, {3, 4} });
    fb.PatchUOffset(tSlot0 + 4, t1.tablePos);
    fb.PatchUOffset(t1.slotAddrs[0], fb.EmitI32Vec({ 1, 8 }));
    fb.buf[t1.slotAddrs[1]] = 16; // UINT16
    fb.PatchUOffset(t1.slotAddrs[3], fb.EmitString("output"));

    auto [opVec, opSlot0] = fb.EmitOffsetVec(2);
    fb.PatchUOffset(sg.slotAddrs[3], opVec);
    for (uint32_t k = 0; k < 2; ++k) {
        auto op = fb.EmitTable(3, { {0, 4}, {1, 4}, {2, 4} });
        fb.PatchUOffset(opSlot0 + k * 4, op.tablePos);
        PutU32LE(fb.buf.data() + op.slotAddrs[0], k);
        fb.PatchUOffset(op.slotAddrs[1], fb.EmitI32Vec({ 0 }));
        fb.PatchUOffset(op.slotAddrs[2], fb.EmitI32Vec({ 1 }));
    }

    auto [mdVec, mdSlot0] = fb.EmitOffsetVec(1);
    fb.PatchUOffset(model.slotAddrs[6], mdVec);
    auto md = fb.EmitTable(2, { {0, 4}, {1, 4} });
    fb.PatchUOffset(mdSlot0, md.tablePos);
    fb.PatchUOffset(md.slotAddrs[0], fb.EmitString("min_runtime_version"));
    PutU32LE(fb.buf.data() + md.slotAddrs[1], 1);

    auto [sdVec, sdSlot0] = fb.EmitOffsetVec(1);
    fb.PatchUOffset(model.slotAddrs[7], sdVec);
    auto sd = fb.EmitTable(5, { {0, 4}, {1, 4}, {2, 4}, {4, 4} });
    fb.PatchUOffset(sdSlot0, sd.tablePos);
    fb.PatchUOffset(sd.slotAddrs[2], fb.EmitString("serving_default"));
    PutU32LE(fb.buf.data() + sd.slotAddrs[4], 0);
    const char* mapNames[2] = { "x", "y" };
    for (uint16_t side = 0; side < 2; ++side) {
        auto [mVec, mSlot0] = fb.EmitOffsetVec(1);
        fb.PatchUOffset(sd.slotAddrs[side], mVec);
        auto tm = fb.EmitTable(2, { {0, 4}, {1, 4} });
        fb.PatchUOffset(mSlot0, tm.tablePos);
        fb.PatchUOffset(tm.slotAddrs[0], fb.EmitString(mapNames[side]));
        PutU32LE(fb.buf.data() + tm.slotAddrs[1], side);
    }
    return fb.buf;
}

// 12. Apache Arrow IPC Random-Access File (.arrow — "ARROW1" + RecordBatch + Footer)
static std::vector<uint8_t> BuildArrowIpcFile(std::string_view colName, int32_t i0, int32_t i1, double d0, double d1) {
    // Build RecordBatch Message FlatBuffer
    ForwardFbBuilder msgFb;
    auto msg = msgFb.EmitTable(4, { {0, 2}, {1, 1}, {2, 4}, {3, 8} });
    msgFb.PatchRoot(msg.tablePos);
    PutU16LE(msgFb.buf.data() + msg.slotAddrs[0], 4);
    msgFb.buf[msg.slotAddrs[1]] = 3; // RecordBatch
    PutU64LE(msgFb.buf.data() + msg.slotAddrs[3], 32); // bodyLength = 32

    auto rb = msgFb.EmitTable(3, { {0, 8}, {1, 4}, {2, 4} });
    msgFb.PatchUOffset(msg.slotAddrs[2], rb.tablePos);
    PutU64LE(msgFb.buf.data() + rb.slotAddrs[0], 2); // 2 rows

    // 2 FieldNodes (16B each)
    msgFb.Align(8);
    size_t fnVec = msgFb.buf.size();
    AppendU32LE(msgFb.buf, 2);
    for (int k = 0; k < 2; ++k) { AppendI64LE(msgFb.buf, 2); AppendI64LE(msgFb.buf, 0); }
    msgFb.PatchUOffset(rb.slotAddrs[1], fnVec);

    // 4 Buffers (16B each: validity0, data0 [8B], validity1, data1 [16B])
    msgFb.Align(8);
    size_t bfVec = msgFb.buf.size();
    AppendU32LE(msgFb.buf, 4);
    AppendI64LE(msgFb.buf, 0);  AppendI64LE(msgFb.buf, 0);
    AppendI64LE(msgFb.buf, 0);  AppendI64LE(msgFb.buf, 8);
    AppendI64LE(msgFb.buf, 16); AppendI64LE(msgFb.buf, 0);
    AppendI64LE(msgFb.buf, 16); AppendI64LE(msgFb.buf, 16);
    msgFb.PatchUOffset(rb.slotAddrs[2], bfVec);
    msgFb.Align(8);

    std::vector<uint8_t> file = { 'A', 'R', 'R', 'O', 'W', '1', 0, 0 };
    int64_t blkOff = static_cast<int64_t>(file.size());
    AppendU32LE(file, 0xFFFFFFFFu);
    AppendU32LE(file, static_cast<uint32_t>(msgFb.buf.size()));
    AppendBytes(file, msgFb.buf.data(), msgFb.buf.size());
    int32_t metaLen = static_cast<int32_t>(8 + msgFb.buf.size());

    // 32-byte RecordBatch body: [0..7] = 2 x int32, [8..15] = pad, [16..31] = 2 x float64
    AppendI32LE(file, i0); AppendI32LE(file, i1);
    AppendU64LE(file, 0);
    AppendF64LE(file, d0); AppendF64LE(file, d1);

    // Footer FlatBuffer
    ForwardFbBuilder footFb;
    auto foot = footFb.EmitTable(4, { {0, 2}, {1, 4}, {3, 4} });
    footFb.PatchRoot(foot.tablePos);
    PutU16LE(footFb.buf.data() + foot.slotAddrs[0], 4);

    auto schema = footFb.EmitTable(2, { {1, 4} });
    footFb.PatchUOffset(foot.slotAddrs[1], schema.tablePos);
    auto [fVec, fSlot0] = footFb.EmitOffsetVec(2);
    footFb.PatchUOffset(schema.slotAddrs[1], fVec);

    // Field 0: Int32
    auto fld0 = footFb.EmitTable(4, { {0, 4}, {1, 1}, {2, 1}, {3, 4} });
    footFb.PatchUOffset(fSlot0, fld0.tablePos);
    footFb.PatchUOffset(fld0.slotAddrs[0], footFb.EmitString(colName));
    footFb.buf[fld0.slotAddrs[1]] = 0;
    footFb.buf[fld0.slotAddrs[2]] = 2; // Int
    auto intTbl = footFb.EmitTable(2, { {0, 4}, {1, 1} });
    footFb.PatchUOffset(fld0.slotAddrs[3], intTbl.tablePos);
    PutU32LE(footFb.buf.data() + intTbl.slotAddrs[0], 32);
    footFb.buf[intTbl.slotAddrs[1]] = 1;

    // Field 1: Float64
    auto fld1 = footFb.EmitTable(4, { {0, 4}, {1, 1}, {2, 1}, {3, 4} });
    footFb.PatchUOffset(fSlot0 + 4, fld1.tablePos);
    footFb.PatchUOffset(fld1.slotAddrs[0], footFb.EmitString("score_f64"));
    footFb.buf[fld1.slotAddrs[1]] = 0;
    footFb.buf[fld1.slotAddrs[2]] = 3; // FloatingPoint
    auto fpTbl = footFb.EmitTable(1, { {0, 2} });
    footFb.PatchUOffset(fld1.slotAddrs[3], fpTbl.tablePos);
    PutU16LE(footFb.buf.data() + fpTbl.slotAddrs[0], 2); // DOUBLE

    // recordBatches Block struct vector (24B: int64 offset, int32 metaLen, int32 pad, int64 bodyLen)
    footFb.Align(8);
    size_t rbBlkVec = footFb.buf.size();
    AppendU32LE(footFb.buf, 1);
    AppendI64LE(footFb.buf, blkOff);
    AppendI32LE(footFb.buf, metaLen);
    AppendI32LE(footFb.buf, 0);
    AppendI64LE(footFb.buf, 32);
    footFb.PatchUOffset(foot.slotAddrs[3], rbBlkVec);

    AppendBytes(file, footFb.buf.data(), footFb.buf.size());
    AppendU32LE(file, static_cast<uint32_t>(footFb.buf.size()));
    AppendStr(file, "ARROW1");
    return file;
}

// 13. Apache ORC (.orc — Protobuf Footer + PostScript)
static std::vector<uint8_t> BuildOrcFile(std::string_view colName, uint64_t rowCount, int64_t minInt, int64_t maxInt) {
    std::vector<uint8_t> out = { 'O', 'R', 'C' };

    ProtoWriter stripe;
    stripe.AddVarint(1, 3);  // offset
    stripe.AddVarint(2, 16); // indexLen
    stripe.AddVarint(3, 64); // dataLen
    stripe.AddVarint(4, 24); // footerLen
    stripe.AddVarint(5, rowCount);

    ProtoWriter tRoot;
    tRoot.AddVarint(1, 12); // STRUCT
    tRoot.AddVarint(2, 1);
    tRoot.AddString(3, colName);

    ProtoWriter tCol1;
    tCol1.AddVarint(1, 4); // LONG

    ProtoWriter stRoot; stRoot.AddVarint(1, rowCount);
    ProtoWriter intStat; intStat.AddZigZag(1, minInt); intStat.AddZigZag(2, maxInt);
    ProtoWriter stCol1; stCol1.AddVarint(1, rowCount); stCol1.AddMsg(2, intStat);

    ProtoWriter footer;
    footer.AddMsg(3, stripe);
    footer.AddMsg(4, tRoot);
    footer.AddMsg(4, tCol1);
    footer.AddVarint(6, rowCount);
    footer.AddMsg(7, stRoot);
    footer.AddMsg(7, stCol1);

    ProtoWriter ps;
    ps.AddVarint(1, footer.buf.size());
    ps.AddVarint(2, 0); // NONE
    ps.AddVarint(3, 65536);
    ps.AddVarint(4, 0); ps.AddVarint(4, 12);
    ps.AddString(8000, "ORC");

    AppendBytes(out, footer.buf.data(), footer.buf.size());
    AppendBytes(out, ps.buf.data(), ps.buf.size());
    AppendU8(out, static_cast<uint8_t>(ps.buf.size()));
    return out;
}

// 14. HDF5 v2 (.h5 — Superblock v2 + OHDR v2 Root Group + Link + Contiguous Float64 Dataset)
static std::vector<uint8_t> BuildHdf5File(std::string_view dsName, double v0, double v1, double v2, double v3) {
    std::vector<uint8_t> h5(512, 0);
    static const uint8_t kSig[8] = { 0x89, 'H', 'D', 'F', '\r', '\n', 0x1A, '\n' };
    std::memcpy(h5.data(), kSig, 8);
    h5[8] = 2; // Superblock v2
    h5[9] = 8; // offSize = 8
    h5[10] = 8; // lenSize = 8
    PutU64LE(h5.data() + 12, 0);          // baseAddr
    PutU64LE(h5.data() + 20, UINT64_MAX); // extAddr
    PutU64LE(h5.data() + 28, 512);        // eofAddr
    PutU64LE(h5.data() + 36, 64);         // rootObjAddr = 64

    // Root Group OHDR v2 at offset 64: Link message -> Dataset at offset 160
    std::vector<uint8_t> linkMsg;
    AppendU8(linkMsg, 1); // version 1
    AppendU8(linkMsg, 0); // flags = 0 (1B name len, hard link)
    AppendU8(linkMsg, static_cast<uint8_t>(dsName.size()));
    AppendStr(linkMsg, dsName);
    AppendU64LE(linkMsg, 160); // target OHDR at 160

    uint8_t* rg = h5.data() + 64;
    std::memcpy(rg, "OHDR", 4);
    rg[4] = 2; rg[5] = 0;
    rg[6] = static_cast<uint8_t>(4 + linkMsg.size());
    rg[7] = 0x06; // Link message
    PutU16LE(rg + 8, static_cast<uint16_t>(linkMsg.size()));
    rg[10] = 0;
    std::memcpy(rg + 11, linkMsg.data(), linkMsg.size());

    // Dataset OHDR v2 at offset 160: Dataspace [2,2], Datatype float64 LE, Contiguous Layout @ 320
    std::vector<uint8_t> chunk;
    // Msg 1: Dataspace (0x01), ver=2, rank=2, dims=[2, 2]
    AppendU8(chunk, 0x01); AppendU16LE(chunk, 20); AppendU8(chunk, 0);
    AppendU8(chunk, 2); AppendU8(chunk, 2); AppendU8(chunk, 0); AppendU8(chunk, 1);
    AppendU64LE(chunk, 2); AppendU64LE(chunk, 2);
    // Msg 2: Datatype (0x03), float v1 (0x11), LE, size=8
    AppendU8(chunk, 0x03); AppendU16LE(chunk, 20); AppendU8(chunk, 0);
    AppendU8(chunk, 0x11); AppendU8(chunk, 0x20); AppendU8(chunk, 0); AppendU8(chunk, 0);
    AppendU32LE(chunk, 8);
    for (int i = 0; i < 12; ++i) AppendU8(chunk, 0);
    // Msg 3: Data Layout (0x08), ver=3, class=1 (Contiguous), addr=320, size=32
    AppendU8(chunk, 0x08); AppendU16LE(chunk, 18); AppendU8(chunk, 0);
    AppendU8(chunk, 3); AppendU8(chunk, 1);
    AppendU64LE(chunk, 320); AppendU64LE(chunk, 32);

    uint8_t* ds = h5.data() + 160;
    std::memcpy(ds, "OHDR", 4);
    ds[4] = 2; ds[5] = 0;
    ds[6] = static_cast<uint8_t>(chunk.size());
    std::memcpy(ds + 7, chunk.data(), chunk.size());

    PutF64LE(h5.data() + 320, v0);
    PutF64LE(h5.data() + 328, v1);
    PutF64LE(h5.data() + 336, v2);
    PutF64LE(h5.data() + 344, v3);
    return h5;
}

// 15. MATLAB Level 5 MAT-File (.mat — Column-Major mxDOUBLE_CLASS 2x2 Matrix)
static std::vector<uint8_t> BuildMatlabMat5(std::string_view varName, double r0c0, double r1c0, double r0c1, double r1c1) {
    std::vector<uint8_t> mat(128, ' ');
    std::string desc = "MATLAB 5.0 MAT-file, Explorer2 Stage 15";
    std::memcpy(mat.data(), desc.data(), desc.size());
    PutU16LE(mat.data() + 124, 0x0100);
    mat[126] = 'I'; mat[127] = 'M';

    std::vector<uint8_t> body;
    // 1. Array Flags (miUINT32 = 6, 8 bytes): mxDOUBLE_CLASS = 6
    AppendU32LE(body, 6); AppendU32LE(body, 8);
    AppendU32LE(body, 6); AppendU32LE(body, 0);
    // 2. Dimensions (miINT32 = 5, 8 bytes): [2, 2]
    AppendU32LE(body, 5); AppendU32LE(body, 8);
    AppendI32LE(body, 2); AppendI32LE(body, 2);
    // 3. Array Name (miINT8 = 1, 8-byte padded)
    AppendU32LE(body, 1); AppendU32LE(body, static_cast<uint32_t>(varName.size()));
    AppendStr(body, varName);
    while ((body.size() % 8) != 0) AppendU8(body, 0);
    // 4. Real Part (miDOUBLE = 9, 32 bytes, column-major: (1,1), (2,1), (1,2), (2,2))
    AppendU32LE(body, 9); AppendU32LE(body, 32);
    AppendF64LE(body, r0c0); AppendF64LE(body, r1c0);
    AppendF64LE(body, r0c1); AppendF64LE(body, r1c1);

    AppendU32LE(mat, 14); // miMATRIX
    AppendU32LE(mat, static_cast<uint32_t>(body.size()));
    AppendBytes(mat, body.data(), body.size());
    return mat;
}

// 16. SPSS System File (.sav — $FL2 + Variable Records + Bytecode-Compressed Cases)
static std::vector<uint8_t> BuildSpssSav(int32_t score0, std::string_view city0, int32_t score1, std::string_view city1) {
    std::vector<uint8_t> sav(176, ' ');
    std::memcpy(sav.data(), "$FL2@(#) SPSS DATA FILE", 23);
    PutU32LE(sav.data() + 60, 2);  // layout_code = 2 (LE)
    PutU32LE(sav.data() + 64, 2);  // nominal_case_size = 2 slots
    PutU32LE(sav.data() + 68, 1);  // compressed = 1 (bytecode)
    PutU32LE(sav.data() + 72, 0);
    PutU32LE(sav.data() + 76, 2);  // ncases = 2
    PutF64LE(sav.data() + 80, 100.0); // bias = 100.0
    std::memcpy(sav.data() + 88, "15 NOV 2612:00:00Stage15 Survey", 31);

    auto emitVar = [&](int32_t width, const char name8[8]) {
        AppendI32LE(sav, 2);     // recType = 2
        AppendI32LE(sav, width); // 0 = numeric, 8 = A8 string
        AppendI32LE(sav, 0);     // hasLabel = 0
        AppendI32LE(sav, 0);     // nMissing = 0
        AppendI32LE(sav, 0x050800);
        AppendI32LE(sav, 0x050800);
        AppendBytes(sav, name8, 8);
    };
    emitVar(0, "SCORE   ");
    emitVar(8, "CITY    ");

    AppendI32LE(sav, 999);
    AppendI32LE(sav, 0);

    // Bytecode cluster of 8 opcodes: [score0+100, 253(literal city0), score1+100, 253(literal city1), 252(EOF), 0, 0, 0]
    uint8_t cluster[8] = {
        static_cast<uint8_t>(score0 + 100), 253,
        static_cast<uint8_t>(score1 + 100), 253,
        252, 0, 0, 0
    };
    AppendBytes(sav, cluster, 8);
    auto pad8 = [](std::string_view s) {
        std::array<uint8_t, 8> a = { ' ',' ',' ',' ',' ',' ',' ',' ' };
        std::memcpy(a.data(), s.data(), std::min<size_t>(s.size(), 8));
        return a;
    };
    auto c0 = pad8(city0); AppendBytes(sav, c0.data(), 8);
    auto c1 = pad8(city1); AppendBytes(sav, c1.data(), 8);
    return sav;
}

// 17. Stata Dataset (.dta — Modern Release 118 <stata_dta>)
static std::vector<uint8_t> BuildStataDta118(double gdp0, std::string_view iso0, double gdp1, std::string_view iso1) {
    std::vector<uint8_t> b;
    AppendStr(b, "<stata_dta><header><release>118</release><byteorder>LSF</byteorder><K>");
    AppendU16LE(b, 2);
    AppendStr(b, "</K><N>");
    AppendU64LE(b, 2);
    AppendStr(b, "</N><label>");
    AppendU16LE(b, 5); AppendStr(b, "Macro");
    AppendStr(b, "</label></header><variable_types>");
    AppendU16LE(b, 65526); // double
    AppendU16LE(b, 8);     // str8
    AppendStr(b, "</variable_types><varnames>");
    std::vector<uint8_t> vn(258, 0);
    std::memcpy(vn.data(), "gdp_usd", 7);
    std::memcpy(vn.data() + 129, "country", 7);
    AppendBytes(b, vn.data(), vn.size());
    AppendStr(b, "</varnames><varlabels>");
    std::vector<uint8_t> vl(642, 0);
    AppendBytes(b, vl.data(), vl.size());
    AppendStr(b, "</varlabels><data>");

    auto writeStr8 = [&](std::string_view s) {
        uint8_t s8[8] = {};
        std::memcpy(s8, s.data(), std::min<size_t>(s.size(), 8));
        AppendBytes(b, s8, 8);
    };
    AppendF64LE(b, gdp0); writeStr8(iso0);
    AppendF64LE(b, gdp1); writeStr8(iso1);
    AppendStr(b, "</data></stata_dta>");
    return b;
}

// 18. SAS7BDAT Binary Dataset (.sas7bdat — 32-bit LE MIX Page)
static std::vector<uint8_t> BuildSas7bdat(std::string_view dsName, double dose0, std::string_view arm0, double dose1, std::string_view arm1) {
    std::vector<uint8_t> sas(2048, 0); // 1024B header + 1024B Page 0
    static const uint8_t kMagic[32] = {
        0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00,0xC2,0xEA,0x81,0x60,
        0xB3,0x14,0x11,0xCF,0xBD,0x92,0x08,0x00, 0x09,0xC7,0x31,0x8C,0x18,0x1F,0x10,0x11
    };
    std::memcpy(sas.data(), kMagic, 32);
    sas[32] = 0x22; sas[35] = 0x22; sas[37] = 0x01; // 32-bit, little-endian
    std::memcpy(sas.data() + 92, dsName.data(), std::min<size_t>(dsName.size(), 32));
    PutU32LE(sas.data() + 196, 1024); // headerLen
    PutU32LE(sas.data() + 200, 1024); // pageSize
    PutU32LE(sas.data() + 204, 1);    // pageCount

    uint8_t* pg = sas.data() + 1024;
    PutU16LE(pg + 16, 512); // MIX page
    PutU16LE(pg + 18, 7);   // blockCount
    PutU16LE(pg + 20, 5);   // subCount = 5

    // Place 5 subheaders starting at page offset 512 (rows live at page offset 88)
    size_t curSh = 512;
    auto addSub = [&](size_t idx, const std::vector<uint8_t>& sh) {
        std::memcpy(pg + curSh, sh.data(), sh.size());
        uint8_t* ptr = pg + 24 + idx * 12;
        PutU32LE(ptr, static_cast<uint32_t>(curSh));
        PutU32LE(ptr + 4, static_cast<uint32_t>(sh.size()));
        curSh += (sh.size() + 7u) & ~size_t(7u);
    };

    // Sub 0: RowSize (0xF7F7F7F7, 64B)
    std::vector<uint8_t> shRow(64, 0);
    PutU32LE(shRow.data(), 0xF7F7F7F7u);
    PutU32LE(shRow.data() + 20, 16); // rowLength = 16
    PutU32LE(shRow.data() + 24, 2);  // totalRows = 2
    PutU32LE(shRow.data() + 60, 2);  // mixRowCount = 2
    addSub(0, shRow);

    // Sub 1: ColumnSize (0xF6F6F6F6, 8B)
    std::vector<uint8_t> shColSz(8, 0);
    PutU32LE(shColSz.data(), 0xF6F6F6F6u);
    PutU32LE(shColSz.data() + 4, 2);
    addSub(1, shColSz);

    // Sub 2: ColumnText (0xFFFFFFFD): "\0\0DOSE_MGCOHORT"
    std::vector<uint8_t> shTxt;
    AppendU32LE(shTxt, 0xFFFFFFFDu);
    AppendU16LE(shTxt, 16);
    AppendStr(shTxt, "DOSE_MGCOHORT ");
    addSub(2, shTxt);

    // Sub 3: ColumnName (0xFFFFFFFF)
    std::vector<uint8_t> shNm(28, 0);
    PutU32LE(shNm.data(), 0xFFFFFFFFu);
    PutU16LE(shNm.data() + 12, 0); PutU16LE(shNm.data() + 14, 2); PutU16LE(shNm.data() + 16, 7); // "DOSE_MG"
    PutU16LE(shNm.data() + 20, 0); PutU16LE(shNm.data() + 22, 9); PutU16LE(shNm.data() + 24, 6); // "COHORT"
    addSub(3, shNm);

    // Sub 4: ColumnAttrs (0xFFFFFFFC)
    std::vector<uint8_t> shAt(36, 0);
    PutU32LE(shAt.data(), 0xFFFFFFFCu);
    PutU32LE(shAt.data() + 12, 0); PutU32LE(shAt.data() + 16, 8); shAt[22] = 1; // Numeric 8B @ 0
    PutU32LE(shAt.data() + 24, 8); PutU32LE(shAt.data() + 28, 8); shAt[34] = 2; // Char 8B @ 8
    addSub(4, shAt);

    // Uncompressed rows at offset 88
    auto writeRow = [&](size_t off, double d, std::string_view s) {
        PutF64LE(pg + off, d);
        std::memset(pg + off + 8, ' ', 8);
        std::memcpy(pg + off + 8, s.data(), std::min<size_t>(s.size(), 8));
    };
    writeRow(88, dose0, arm0);
    writeRow(104, dose1, arm1);
    return sas;
}

// 19. R Serialized Data (.rds — XDR 'X'\n v2 VECSXP data.frame, raw or GZipped)
static std::vector<uint8_t> BuildRdsDataFrame(
    bool gzipWrap,
    std::string_view col0Name, double v0, double v1,
    std::string_view col1Name, std::string_view s0, std::string_view s1)
{
    std::vector<uint8_t> r;
    AppendU8(r, 'X'); AppendU8(r, '\n');
    AppendI32BE(r, 2);          // format v2
    AppendI32BE(r, 0x00040300); // R 4.3.0
    AppendI32BE(r, 0x00030500);

    auto emitCharSxp = [&](std::string_view s) {
        AppendI32BE(r, 9);
        AppendI32BE(r, static_cast<int32_t>(s.size()));
        AppendStr(r, s);
    };

    // Root VECSXP (19) with ATTRIB bit (1 << 9), length = 2
    AppendI32BE(r, 19 | (1 << 9));
    AppendI32BE(r, 2);

    // Col 0: REALSXP (14), len = 2
    AppendI32BE(r, 14);
    AppendI32BE(r, 2);
    AppendF64BE(r, v0);
    AppendF64BE(r, v1);

    // Col 1: STRSXP (16), len = 2
    AppendI32BE(r, 16);
    AppendI32BE(r, 2);
    emitCharSxp(s0);
    emitCharSxp(s1);

    // ATTRIB pairlist: LISTSXP (2) with HAS_TAG (1 << 10) -> SYMSXP(1) "names" -> STRSXP(16) [col0Name, col1Name] -> NILVALUE_SXP(254)
    AppendI32BE(r, 2 | (1 << 10));
    AppendI32BE(r, 1); // SYMSXP
    emitCharSxp("names");
    AppendI32BE(r, 16);
    AppendI32BE(r, 2);
    emitCharSxp(col0Name);
    emitCharSxp(col1Name);
    AppendI32BE(r, 254); // NILVALUE_SXP

    return gzipWrap ? MakeGzipStored(r) : r;
}

// 20. DuckDB Database (.duckdb — BinaryMetadataDeserializer Catalog + RowGroup + Uncompressed Column Segments)
static std::vector<uint8_t> BuildDuckDbFile(
    uint64_t fmtVer,
    uint64_t checkpointIter,
    std::string_view tableName,
    std::string_view col0Name, int64_t id0, int64_t id1,
    std::string_view col1Name, double val0, double val1,
    std::string_view col2Name, std::string_view tag0, std::string_view tag1)
{
    // 12288B headers + Block 0 (4096B MetaBlock) + Block 1 (4096B Columnar Data Block) = 20480B
    constexpr uint64_t kBlockAlloc = 4096;
    std::vector<uint8_t> d(12288 + 2 * kBlockAlloc, 0);
    std::memcpy(d.data() + 8, "DUCK", 4);
    PutU64LE(d.data() + 12, fmtVer);
    std::string eng = "v1.1.3";
    std::memcpy(d.data() + 52, eng.data(), eng.size());

    // DatabaseHeader 0 at 4096 (inactive iter=1) & DatabaseHeader 1 at 8192 (active checkpointIter)
    PutU64LE(d.data() + 4096 + 8, 1);
    PutU64LE(d.data() + 4096 + 16, UINT64_MAX);

    PutU64LE(d.data() + 8192 + 8, checkpointIter);
    PutU64LE(d.data() + 8192 + 16, 0);           // metaBlock = block 0, subIdx 0
    PutU64LE(d.data() + 8192 + 24, UINT64_MAX);  // freeList
    PutU64LE(d.data() + 8192 + 32, 2);           // blockCount = 2
    PutU64LE(d.data() + 8192 + 40, kBlockAlloc); // 4 KB blockAlloc
    PutU64LE(d.data() + 8192 + 48, 2048);        // vectorSize

    auto putVarU64 = [](std::vector<uint8_t>& b, uint64_t v) {
        do {
            uint8_t byte = static_cast<uint8_t>(v & 0x7Fu);
            v >>= 7;
            if (v != 0) byte |= 0x80u;
            b.push_back(byte);
        } while (v != 0);
    };
    auto putVarI64 = [&](std::vector<uint8_t>& b, int64_t v) {
        uint64_t zz = (static_cast<uint64_t>(v) << 1) ^ static_cast<uint64_t>(v >> 63);
        putVarU64(b, zz);
    };
    auto putFid = [](std::vector<uint8_t>& b, uint16_t fid) { AppendU16LE(b, fid); };
    auto putEnd = [](std::vector<uint8_t>& b) { AppendU16LE(b, 0xFFFFu); };
    auto putStr = [&](std::vector<uint8_t>& b, std::string_view s) {
        putVarU64(b, s.size());
        AppendStr(b, s);
    };
    auto putMetaPtr = [&](std::vector<uint8_t>& b, uint64_t blkPtr, uint32_t subOff) {
        putFid(b, 100); putVarU64(b, blkPtr);
        putFid(b, 101); putVarU64(b, subOff);
        putEnd(b);
    };
    auto putColDef = [&](std::vector<uint8_t>& b, std::string_view cname, uint8_t typeId) {
        putFid(b, 100); putStr(b, cname);
        putFid(b, 101);
        putFid(b, 100); putVarU64(b, typeId);
        putEnd(b);
        putEnd(b);
    };
    auto makeColDataObj = [&](int64_t dataBlkId, uint32_t dataOff) {
        std::vector<uint8_t> cb;
        putFid(cb, 100); putVarU64(cb, 1); // 1 DataPointer
        putFid(cb, 100); putVarU64(cb, 0); // row_start = 0
        putFid(cb, 101); putVarU64(cb, 2); // tuple_count = 2
        putFid(cb, 102);                   // BlockPointer
        putFid(cb, 100); putVarI64(cb, dataBlkId);
        putFid(cb, 101); putVarU64(cb, dataOff);
        putEnd(cb);
        putFid(cb, 103); putVarU64(cb, 1); // UNCOMPRESSED = 1
        putEnd(cb);
        putEnd(cb);
        return cb;
    };

    // Place ColumnData objects at fixed sub-offsets inside MetaBlock 0:
    // chunkStart = 12288 + 8 = 12296; subOff 8..511 = Root Catalog; 512 = PTD; 768 = Col0; 896 = Col1; 1024 = Col2
    const uint32_t kPtdOff  = 512;
    const uint32_t kCol0Off = 768;
    const uint32_t kCol1Off = 896;
    const uint32_t kCol2Off = 1024;

    std::vector<uint8_t> rootCat;
    // Entry 0: Schema "main"
    putFid(rootCat, 100);
    putFid(rootCat, 100); putVarU64(rootCat, 2); // SCHEMA
    putFid(rootCat, 102); putStr(rootCat, "main");
    putFid(rootCat, 104); AppendU8(rootCat, 0);
    putEnd(rootCat);
    putEnd(rootCat);

    // Entry 1: User Table
    putFid(rootCat, 100);
    putFid(rootCat, 100); putVarU64(rootCat, 1); // TABLE
    putFid(rootCat, 102); putStr(rootCat, "main");
    putFid(rootCat, 104); AppendU8(rootCat, 0);
    putFid(rootCat, 200); putStr(rootCat, tableName);
    putFid(rootCat, 201); // ColumnList
    putFid(rootCat, 100); putVarU64(rootCat, 3);
    putColDef(rootCat, col0Name, 14); // BIGINT
    putColDef(rootCat, col1Name, 23); // DOUBLE
    putColDef(rootCat, col2Name, 25); // VARCHAR
    putEnd(rootCat);
    putEnd(rootCat);
    putFid(rootCat, 101); putMetaPtr(rootCat, 0, kPtdOff);
    putEnd(rootCat);

    // End of Catalog
    putEnd(rootCat);

    std::vector<uint8_t> ptd;
    putFid(ptd, 100); putVarU64(ptd, 2); // totalRows = 2
    putFid(ptd, 101); putVarU64(ptd, 1); // 1 inline RowGroup
    putFid(ptd, 100); putVarU64(ptd, 0);
    putFid(ptd, 101); putVarU64(ptd, 2);
    putFid(ptd, 102); putVarU64(ptd, 3);
    putMetaPtr(ptd, 0, kCol0Off);
    putMetaPtr(ptd, 0, kCol1Off);
    putMetaPtr(ptd, 0, kCol2Off);
    putEnd(ptd);
    putEnd(ptd);

    const auto cd0 = makeColDataObj(1, 0);
    const auto cd1 = makeColDataObj(1, 16);
    const auto cd2 = makeColDataObj(1, 32);

    uint8_t* chunk0 = d.data() + 12288 + 8;
    PutU64LE(chunk0 + 0, UINT64_MAX); // next_block_pointer = none
    std::memcpy(chunk0 + 8,        rootCat.data(), rootCat.size());
    std::memcpy(chunk0 + kPtdOff,  ptd.data(),     ptd.size());
    std::memcpy(chunk0 + kCol0Off, cd0.data(),     cd0.size());
    std::memcpy(chunk0 + kCol1Off, cd1.data(),     cd1.size());
    std::memcpy(chunk0 + kCol2Off, cd2.data(),     cd2.size());

    // Physical Block 1 (offset 16384): 8B block checksum + uncompressed column vectors
    uint8_t* data1 = d.data() + 16384 + 8;
    PutU64LE(data1 + 0,  static_cast<uint64_t>(id0));
    PutU64LE(data1 + 8,  static_cast<uint64_t>(id1));
    PutF64LE(data1 + 16, val0);
    PutF64LE(data1 + 24, val1);
    auto writeInlineStringT = [](uint8_t* dst, std::string_view sv) {
        const uint32_t n = static_cast<uint32_t>(std::min<size_t>(sv.size(), 12));
        PutU32LE(dst, n);
        std::memcpy(dst + 4, sv.data(), n);
    };
    writeInlineStringT(data1 + 32, tag0);
    writeInlineStringT(data1 + 48, tag1);
    return d;
}

// 21. ESRI Shapefile (.shp) + Sibling dBASE (.dbf)
static std::vector<uint8_t> BuildShpPointFile(double lat0, double lon0, double lat1, double lon1) {
    // 100B header + 2 Point records (8B record hdr + 20B content = 28B each -> 156B = 78 16-bit words)
    std::vector<uint8_t> shp(100, 0);
    PutU32BE(shp.data(), 9994);
    PutU32BE(shp.data() + 24, 78);
    PutU32LE(shp.data() + 28, 1000);
    PutU32LE(shp.data() + 32, 1); // Point
    PutF64LE(shp.data() + 36, std::min(lon0, lon1));
    PutF64LE(shp.data() + 44, std::min(lat0, lat1));
    PutF64LE(shp.data() + 52, std::max(lon0, lon1));
    PutF64LE(shp.data() + 60, std::max(lat0, lat1));

    auto addPt = [&](uint32_t recNum, double lon, double lat) {
        AppendU32BE(shp, recNum);
        AppendU32BE(shp, 10); // 20 bytes = 10 words
        AppendI32LE(shp, 1);  // Point
        AppendF64LE(shp, lon);
        AppendF64LE(shp, lat);
    };
    addPt(1, lon0, lat0);
    addPt(2, lon1, lat1);
    return shp;
}

static std::vector<uint8_t> BuildSiblingDbf(std::string_view stn0, std::string_view stn1) {
    // 32B header + 1 x 32B field descriptor ("STATION", C, 12) + 1B 0x0D = 65B header; 2 records x 13B
    std::vector<uint8_t> dbf(65, 0);
    dbf[0] = 0x03;
    PutU32LE(dbf.data() + 4, 2);  // 2 records
    PutU16LE(dbf.data() + 8, 65); // headerBytes
    PutU16LE(dbf.data() + 10, 13); // recordBytes = 1 + 12
    std::memcpy(dbf.data() + 32, "STATION", 7);
    dbf[32 + 11] = 'C';
    dbf[32 + 16] = 12;
    dbf[64] = 0x0D;

    auto addRec = [&](std::string_view s) {
        AppendU8(dbf, ' ');
        uint8_t f[12]; std::memset(f, ' ', 12);
        std::memcpy(f, s.data(), std::min<size_t>(s.size(), 12));
        AppendBytes(dbf, f, 12);
    };
    addRec(stn0);
    addRec(stn1);
    return dbf;
}

// Point shapefile with one record per (lon, lat) pair, numbered 1..n
static std::vector<uint8_t> BuildShpPoints(const std::vector<std::pair<double, double>>& lonLat) {
    std::vector<uint8_t> shp(100, 0);
    PutU32BE(shp.data(), 9994);
    PutU32BE(shp.data() + 24, static_cast<uint32_t>((100 + lonLat.size() * 28) / 2));
    PutU32LE(shp.data() + 28, 1000);
    PutU32LE(shp.data() + 32, 1); // Point
    uint32_t recNum = 0;
    for (const auto& [lon, lat] : lonLat) {
        AppendU32BE(shp, ++recNum);
        AppendU32BE(shp, 10);
        AppendI32LE(shp, 1);
        AppendF64LE(shp, lon);
        AppendF64LE(shp, lat);
    }
    return shp;
}

// One-field ("NAME", C, 12) DBF; a record whose flag is true is stored as deleted ('*')
static std::vector<uint8_t> BuildDbfNames(const std::vector<std::pair<bool, std::string>>& recs, uint8_t ldid = 0) {
    std::vector<uint8_t> dbf(65, 0);
    dbf[0] = 0x03;
    PutU32LE(dbf.data() + 4, static_cast<uint32_t>(recs.size()));
    PutU16LE(dbf.data() + 8, 65);
    PutU16LE(dbf.data() + 10, 13);
    dbf[29] = ldid;
    std::memcpy(dbf.data() + 32, "NAME", 4);
    dbf[32 + 11] = 'C';
    dbf[32 + 16] = 12;
    dbf[64] = 0x0D;
    for (const auto& [deleted, name] : recs) {
        AppendU8(dbf, deleted ? '*' : ' ');
        uint8_t f[12]; std::memset(f, ' ', 12);
        std::memcpy(f, name.data(), std::min<size_t>(name.size(), 12));
        AppendBytes(dbf, f, 12);
    }
    AppendU8(dbf, 0x1A);
    return dbf;
}

// 22. Garmin FIT Activity (.fit)
static std::vector<uint8_t> BuildGarminFitFile(double lat0, double lon0, uint8_t hr0, double lat1, double lon1, uint8_t hr1) {
    std::vector<uint8_t> pay;
    // Definition Message for local type 0 -> global msg 20 (record), 5 fields: ts(253), lat(0), lon(1), alt(2), hr(3)
    AppendU8(pay, 0x40); // Definition, local 0
    AppendU8(pay, 0);    // reserved
    AppendU8(pay, 0);    // little-endian
    AppendU16LE(pay, 20); // record
    AppendU8(pay, 5);    // 5 fields
    AppendU8(pay, 253); AppendU8(pay, 4); AppendU8(pay, 0x86); // uint32 timestamp
    AppendU8(pay, 0);   AppendU8(pay, 4); AppendU8(pay, 0x85); // sint32 lat
    AppendU8(pay, 1);   AppendU8(pay, 4); AppendU8(pay, 0x85); // sint32 lon
    AppendU8(pay, 2);   AppendU8(pay, 2); AppendU8(pay, 0x84); // uint16 altitude
    AppendU8(pay, 3);   AppendU8(pay, 1); AppendU8(pay, 0x02); // uint8 heart_rate

    constexpr double kDegToSemi = 2147483648.0 / 180.0;
    auto emitRec = [&](uint32_t ts, double lat, double lon, uint16_t rawAlt, uint8_t hr) {
        AppendU8(pay, 0x00); // Data msg local 0
        AppendU32LE(pay, ts);
        AppendI32LE(pay, static_cast<int32_t>(std::llround(lat * kDegToSemi)));
        AppendI32LE(pay, static_cast<int32_t>(std::llround(lon * kDegToSemi)));
        AppendU16LE(pay, rawAlt);
        AppendU8(pay, hr);
    };
    emitRec(1100000000u, lat0, lon0, 3500u, hr0); // alt = 3500/5 - 500 = 200m
    emitRec(1100000010u, lat1, lon1, 3600u, hr1); // alt = 220m

    std::vector<uint8_t> fit(14, 0);
    fit[0] = 14;
    fit[1] = 0x20;
    PutU16LE(fit.data() + 2, 2140);
    PutU32LE(fit.data() + 4, static_cast<uint32_t>(pay.size()));
    std::memcpy(fit.data() + 8, ".FIT", 4);
    AppendBytes(fit, pay.data(), pay.size());
    AppendU16LE(fit, 0); // CRC trailer
    return fit;
}

// 23. NetCDF Classic (.nc — CDF\x01 with lat, lon, temp float32 arrays)
static std::vector<uint8_t> BuildNetCdfFile(float lat0, float lon0, float temp0, float lat1, float lon1, float temp1) {
    std::vector<uint8_t> nc = { 'C', 'D', 'F', 0x01 };
    AppendU32BE(nc, 0); // numrecs = 0

    auto putName = [&](std::string_view s) {
        AppendU32BE(nc, static_cast<uint32_t>(s.size()));
        AppendStr(nc, s);
        while ((nc.size() % 4) != 0) AppendU8(nc, 0);
    };

    // Dimensions: 1 dim "station" = 2
    AppendU32BE(nc, 0x0000000Au);
    AppendU32BE(nc, 1);
    putName("station");
    AppendU32BE(nc, 2);

    // Global attributes: empty (0, 0)
    AppendU32BE(nc, 0); AppendU32BE(nc, 0);

    // Variables: 3 float32 (ncType = 5) vars: "lat", "lon", "air_temp"
    AppendU32BE(nc, 0x0000000Bu);
    AppendU32BE(nc, 3);

    size_t offPatch[3] = {};
    const char* vnames[3] = { "lat", "lon", "air_temp" };
    for (int i = 0; i < 3; ++i) {
        putName(vnames[i]);
        AppendU32BE(nc, 1); // 1 dim
        AppendU32BE(nc, 0); // dimid 0
        AppendU32BE(nc, 0); AppendU32BE(nc, 0); // empty var attrs
        AppendU32BE(nc, 5); // NC_FLOAT
        AppendU32BE(nc, 8); // vsize = 8 bytes
        offPatch[i] = nc.size();
        AppendU32BE(nc, 0); // begin placeholder
    }

    PutU32BE(nc.data() + offPatch[0], static_cast<uint32_t>(nc.size()));
    AppendF32BE(nc, lat0); AppendF32BE(nc, lat1);
    PutU32BE(nc.data() + offPatch[1], static_cast<uint32_t>(nc.size()));
    AppendF32BE(nc, lon0); AppendF32BE(nc, lon1);
    PutU32BE(nc.data() + offPatch[2], static_cast<uint32_t>(nc.size()));
    AppendF32BE(nc, temp0); AppendF32BE(nc, temp1);
    return nc;
}

// 24. WMO GRIB Edition 2 (.grib2 — 2x2 Lat/Lon Simple-Packed Temperature Grid)
static std::vector<uint8_t> BuildGrib2File(float refKelvin, uint8_t d0, uint8_t d1, uint8_t d2, uint8_t d3) {
    std::vector<uint8_t> secs;

    // Section 1: Identification (21B)
    std::vector<uint8_t> s1(21, 0);
    PutU32BE(s1.data(), 21); s1[4] = 1;
    PutU16BE(s1.data() + 12, 2026); s1[14] = 11; s1[15] = 15; s1[16] = 12; s1[17] = 0;
    AppendBytes(secs, s1.data(), s1.size());

    // Section 3: Grid Definition (72B, Template 3.0 Lat/Lon 2x2)
    std::vector<uint8_t> s3(72, 0);
    PutU32BE(s3.data(), 72); s3[4] = 3;
    PutU32BE(s3.data() + 6, 4);   // 4 points
    PutU16BE(s3.data() + 12, 0);  // Template 0
    PutU32BE(s3.data() + 30, 2);  // Ni = 2
    PutU32BE(s3.data() + 34, 2);  // Nj = 2
    PutU32BE(s3.data() + 46, 50000000u); // La1 = 50.0N
    PutU32BE(s3.data() + 50, 14000000u); // Lo1 = 14.0E
    PutU32BE(s3.data() + 55, 51000000u); // La2 = 51.0N
    PutU32BE(s3.data() + 59, 15000000u); // Lo2 = 15.0E
    AppendBytes(secs, s3.data(), s3.size());

    // Section 4: Product Definition (34B, Discipline 0, Cat 0, Param 0 = Temperature (K))
    std::vector<uint8_t> s4(34, 0);
    PutU32BE(s4.data(), 34); s4[4] = 4;
    s4[9] = 0; s4[10] = 0;
    AppendBytes(secs, s4.data(), s4.size());

    // Section 5: Data Representation (21B, Template 5.0 Simple Packing, E=0, D=0, 8 bits/val)
    std::vector<uint8_t> s5(21, 0);
    PutU32BE(s5.data(), 21); s5[4] = 5;
    PutU32BE(s5.data() + 5, 4); // 4 values
    PutU16BE(s5.data() + 9, 0); // Simple packing
    { uint32_t ru = 0; std::memcpy(&ru, &refKelvin, 4); PutU32BE(s5.data() + 11, ru); }
    PutU16BE(s5.data() + 15, 0); // E = 0
    PutU16BE(s5.data() + 17, 0); // D = 0
    s5[19] = 8;                  // 8 bits per value
    AppendBytes(secs, s5.data(), s5.size());

    // Section 6: Bit-Map (6B, indicator 255 = no bitmap)
    std::vector<uint8_t> s6 = { 0, 0, 0, 6, 6, 255 };
    AppendBytes(secs, s6.data(), s6.size());

    // Section 7: Data Section (5B header + 4 x 8-bit values = 9B)
    std::vector<uint8_t> s7 = { 0, 0, 0, 9, 7, d0, d1, d2, d3 };
    AppendBytes(secs, s7.data(), s7.size());

    uint64_t totalLen = 16 + secs.size() + 4;
    std::vector<uint8_t> grib = { 'G', 'R', 'I', 'B', 0, 0, 0, 2 };
    AppendU64BE(grib, totalLen);
    AppendBytes(grib, secs.data(), secs.size());
    AppendStr(grib, "7777");
    return grib;
}

// 25. NIfTI-1 3D Neuroimaging Volume (.nii / .nii.gz)
static std::vector<uint8_t> BuildNifti1Volume(bool gzipWrap, std::string_view descrip, float baseVoxVal) {
    std::vector<uint8_t> nii(352 + 4 * 4 * 3 * 4, 0); // 352B offset + 4x4x3 float32 voxels
    PutU32LE(nii.data(), 348);        // sizeof_hdr = 348
    PutU16LE(nii.data() + 40, 3);     // 3D
    PutU16LE(nii.data() + 42, 4);     // nx = 4
    PutU16LE(nii.data() + 44, 4);     // ny = 4
    PutU16LE(nii.data() + 46, 3);     // nz = 3
    PutU16LE(nii.data() + 70, 16);    // DT_FLOAT32
    PutU16LE(nii.data() + 72, 32);    // 32 bits/voxel
    PutF32LE(nii.data() + 80, 1.5f);  // pixdim[1]
    PutF32LE(nii.data() + 84, 1.5f);  // pixdim[2]
    PutF32LE(nii.data() + 88, 2.0f);  // pixdim[3]
    PutF32LE(nii.data() + 108, 352.0f); // vox_offset = 352
    PutF32LE(nii.data() + 112, 1.0f); // scl_slope = 1.0
    PutF32LE(nii.data() + 116, 0.0f); // scl_inter = 0.0
    nii[123] = 2; // NIFTI_UNITS_MM
    std::memcpy(nii.data() + 148, descrip.data(), std::min<size_t>(descrip.size(), 79));
    PutU16LE(nii.data() + 254, 1);    // sform_code = 1
    PutF32LE(nii.data() + 280, 1.5f);
    PutF32LE(nii.data() + 300, 1.5f);
    PutF32LE(nii.data() + 320, 2.0f);
    std::memcpy(nii.data() + 344, "n+1\0", 4);

    for (size_t i = 0; i < 48; ++i) {
        PutF32LE(nii.data() + 352 + i * 4, baseVoxVal + static_cast<float>(i));
    }
    return gzipWrap ? MakeGzipStored(nii) : nii;
}

// 26. Microsoft Access Jet4/ACE (.accdb) & Jet3.5 (.mdb) Multi-Page Databases
struct SynthJetCol {
    uint8_t type;
    uint16_t colId;
    uint16_t varIdx;
    uint16_t displayIdx;
    bool isFixed;
    uint16_t fixedOff;
    uint16_t colLen;
    std::string name;
};

static void WriteJet4TdefPage(uint8_t* pg, uint8_t tblType, uint16_t numVarCols, const std::vector<SynthJetCol>& cols) {
    pg[0] = 0x02u;
    pg[1] = 0x01u;
    PutU32LE(pg + 4, 0u);
    PutU32LE(pg + 16, 2u);
    pg[40] = tblType;
    PutU16LE(pg + 41, static_cast<uint16_t>(cols.size()));
    PutU16LE(pg + 43, numVarCols);
    PutU16LE(pg + 45, static_cast<uint16_t>(cols.size()));
    PutU32LE(pg + 47, 0u);
    PutU32LE(pg + 51, 0u);

    size_t pos = 63u;
    for (const auto& c : cols) {
        uint8_t* cb = pg + pos;
        cb[0] = c.type;
        PutU16LE(cb + 5, c.colId);
        PutU16LE(cb + 7, c.varIdx);
        PutU16LE(cb + 9, c.displayIdx);
        cb[15] = c.isFixed ? 0x01u : 0x02u;
        PutU16LE(cb + 21, c.fixedOff);
        PutU16LE(cb + 23, c.colLen);
        pos += 25u;
    }
    for (const auto& c : cols) {
        PutU16LE(pg + pos, static_cast<uint16_t>(c.name.size() * 2u));
        pos += 2u;
        for (char ch : c.name) {
            PutU16LE(pg + pos, static_cast<uint16_t>(static_cast<uint8_t>(ch)));
            pos += 2u;
        }
    }
    PutU32LE(pg + 8, static_cast<uint32_t>(pos));
}

static void WriteJet4DataPage(uint8_t* pg, uint32_t ownerTdefPg, const std::vector<std::vector<uint8_t>>& rows) {
    pg[0] = 0x01u;
    pg[1] = 0x01u;
    PutU32LE(pg + 4, ownerTdefPg);
    PutU16LE(pg + 12, static_cast<uint16_t>(rows.size()));
    size_t curEnd = 4096u;
    for (size_t i = 0; i < rows.size(); ++i) {
        curEnd -= rows[i].size();
        std::memcpy(pg + curEnd, rows[i].data(), rows[i].size());
        PutU16LE(pg + 14u + i * 2u, static_cast<uint16_t>(curEnd));
    }
}

static std::vector<uint8_t> BuildJet4AceAccdb(
    std::string_view userTableName,
    int32_t id0, double reading0, std::string_view loc0, int32_t batch0,
    int32_t id1, double reading1, std::string_view loc1)
{
    std::vector<uint8_t> db(6 * 4096, 0);
    db[0] = 0x00u; db[1] = 0x01u;
    std::memcpy(db.data() + 4, "Standard ACE DB", 15);
    PutU32LE(db.data() + 0x14, 2u); // ACE 12+

    // Page 2: MSysObjects TDEF (Id LONG, Type INT16, Flags LONG, Name TEXT)
    WriteJet4TdefPage(db.data() + 2 * 4096, 0x4Eu, 1u, {
        { 0x04u, 0u, 0u, 0u, true,  0u, 4u,   "Id"    },
        { 0x03u, 1u, 0u, 1u, true,  4u, 2u,   "Type"  },
        { 0x04u, 2u, 0u, 2u, true,  6u, 4u,   "Flags" },
        { 0x0Au, 3u, 0u, 3u, false, 0u, 255u, "Name"  }
    });

    // Page 3: MSysObjects DATA mapping Id=4 -> userTableName (Type=1, Flags=0)
    std::vector<uint8_t> catRow;
    AppendU16LE(catRow, 4u); // 4 cols
    AppendI32LE(catRow, 4);  // Id = TDEF page 4
    AppendU16LE(catRow, 1u); // Type = 1 (local table)
    AppendI32LE(catRow, 0);  // Flags = 0
    uint16_t catVar0 = static_cast<uint16_t>(catRow.size());
    AppendU8(catRow, 0xFFu); AppendU8(catRow, 0xFEu); // Jet4 compressed Unicode prefix
    AppendStr(catRow, userTableName);
    uint16_t catEod = static_cast<uint16_t>(catRow.size());
    AppendU16LE(catRow, catEod);
    AppendU16LE(catRow, catVar0);
    AppendU16LE(catRow, 1u);   // numVarCols = 1
    AppendU8(catRow, 0x0Fu);   // null bitmap: all 4 columns non-null
    WriteJet4DataPage(db.data() + 3 * 4096, 2u, { catRow });

    // Page 4: User Table TDEF (SensorId LONG, Reading DOUBLE, Active BOOL, Location TEXT, BatchCode LONG)
    WriteJet4TdefPage(db.data() + 4 * 4096, 0x53u, 1u, {
        { 0x04u, 0u, 0u, 0u, true,  0u,  4u,   "SensorId"  },
        { 0x07u, 1u, 0u, 1u, true,  4u,  8u,   "Reading"   },
        { 0x01u, 2u, 0u, 2u, true,  0u,  1u,   "Active"    },
        { 0x0Au, 3u, 0u, 3u, false, 0u,  128u, "Location"  },
        { 0x04u, 4u, 0u, 4u, true,  12u, 4u,   "BatchCode" }
    });

    auto makeUserRow = [](int32_t sid, double rd, bool active, std::string_view loc, int32_t batch, bool batchNotNull) {
        std::vector<uint8_t> r;
        AppendU16LE(r, 5u); // 5 cols
        AppendI32LE(r, sid);
        AppendF64LE(r, rd);
        AppendI32LE(r, batch);
        uint16_t v0 = static_cast<uint16_t>(r.size());
        AppendU8(r, 0xFFu); AppendU8(r, 0xFEu);
        AppendStr(r, loc);
        uint16_t eod = static_cast<uint16_t>(r.size());
        AppendU16LE(r, eod);
        AppendU16LE(r, v0);
        AppendU16LE(r, 1u);
        uint8_t bmp = 0x01u | 0x02u | (active ? 0x04u : 0x00u) | 0x08u | (batchNotNull ? 0x10u : 0x00u);
        AppendU8(r, bmp);
        return r;
    };

    // Page 5: User Table DATA (Row 0 has Active=TRUE & non-null BatchCode; Row 1 has Active=FALSE & NULL BatchCode)
    WriteJet4DataPage(db.data() + 5 * 4096, 4u, {
        makeUserRow(id0, reading0, true,  loc0, batch0, true),
        makeUserRow(id1, reading1, false, loc1, 0,      false)
    });
    return db;
}

static std::vector<uint8_t> BuildJet35Mdb(std::string_view tableName, int32_t codeVal, std::string_view labelVal) {
    std::vector<uint8_t> db(4 * 2048, 0); // 4 x 2KB pages
    db[0] = 0x00u; db[1] = 0x01u;
    std::memcpy(db.data() + 4, "Standard Jet DB", 15);
    PutU32LE(db.data() + 0x14, 0u); // Jet 3.5 (2048B pages)

    // Page 3: User Table TDEF (Jet3 43B header + 2 x 18B cols + 1B-prefixed ASCII names)
    uint8_t* tpg = db.data() + 3 * 2048;
    tpg[0] = 0x02u; tpg[1] = 0x01u;
    PutU32LE(tpg + 12, 1u); // num_rows
    tpg[20] = 0x53u;        // 'S' user table
    PutU16LE(tpg + 21, 2u); // max_cols
    PutU16LE(tpg + 23, 1u); // num_var_cols
    PutU16LE(tpg + 25, 2u); // num_cols
    PutU32LE(tpg + 31, 0u); // num_real_idx

    // Col 0: Code (LONG 0x04, fixed @ 0, 4B), Col 1: Label (TEXT 0x0A, varIdx 0)
    uint8_t* c0 = tpg + 43;
    c0[0] = 0x04u; PutU16LE(c0 + 1, 0u); PutU16LE(c0 + 5, 0u); c0[13] = 0x01u; PutU16LE(c0 + 14, 0u); PutU16LE(c0 + 16, 4u);
    uint8_t* c1 = tpg + 43 + 18;
    c1[0] = 0x0Au; PutU16LE(c1 + 1, 1u); PutU16LE(c1 + 3, 0u); PutU16LE(c1 + 5, 1u); c1[13] = 0x02u; PutU16LE(c1 + 16, 64u);

    size_t np = 43 + 36;
    tpg[np++] = 4u; std::memcpy(tpg + np, "Code", 4); np += 4;
    tpg[np++] = 5u; std::memcpy(tpg + np, "Label", 5); np += 5;
    PutU32LE(tpg + 8, static_cast<uint32_t>(np));

    // Page 2: MSysObjects TDEF + Page 1: MSysObjects DATA + User Table DATA
    uint8_t* mpg = db.data() + 2 * 2048;
    mpg[0] = 0x02u; mpg[1] = 0x01u; mpg[20] = 0x4Eu;
    PutU16LE(mpg + 21, 2u); PutU16LE(mpg + 23, 1u); PutU16LE(mpg + 25, 2u);
    uint8_t* mc0 = mpg + 43;
    mc0[0] = 0x04u; PutU16LE(mc0 + 1, 0u); PutU16LE(mc0 + 5, 0u); mc0[13] = 0x01u; PutU16LE(mc0 + 14, 0u); PutU16LE(mc0 + 16, 4u);
    uint8_t* mc1 = mpg + 43 + 18;
    mc1[0] = 0x0Au; PutU16LE(mc1 + 1, 1u); PutU16LE(mc1 + 3, 0u); PutU16LE(mc1 + 5, 1u); mc1[13] = 0x02u; PutU16LE(mc1 + 16, 64u);
    size_t mnp = 43 + 36;
    mpg[mnp++] = 2u; std::memcpy(mpg + mnp, "Id", 2); mnp += 2;
    mpg[mnp++] = 4u; std::memcpy(mpg + mnp, "Name", 4); mnp += 4;
    PutU32LE(mpg + 8, static_cast<uint32_t>(mnp));

    auto writeJet3RowPage = [](uint8_t* dpg, uint32_t ownerTdef, int32_t iVal, std::string_view sVal) {
        std::vector<uint8_t> r;
        AppendU8(r, 2u); // 2 cols (1B in Jet3)
        AppendI32LE(r, iVal);
        uint8_t v0 = static_cast<uint8_t>(r.size());
        AppendStr(r, sVal);
        uint8_t eod = static_cast<uint8_t>(r.size());
        AppendU8(r, eod);
        AppendU8(r, v0);
        AppendU8(r, 1u); // numVar = 1
        AppendU8(r, 0x03u); // null bitmap

        dpg[0] = 0x01u; dpg[1] = 0x01u;
        PutU32LE(dpg + 4, ownerTdef);
        PutU16LE(dpg + 8, 1u);
        size_t start = 2048u - r.size();
        std::memcpy(dpg + start, r.data(), r.size());
        PutU16LE(dpg + 10, static_cast<uint16_t>(start));
    };

    db.resize(5 * 2048, 0);
    writeJet3RowPage(db.data() + 1 * 2048, 2u, 3, tableName);
    writeJet3RowPage(db.data() + 4 * 2048, 3u, codeVal, labelVal);
    return db;
}

// 27. Mapbox MBTiles SQLite3 B-Tree Database (.mbtiles)
static std::vector<uint8_t> BuildMbTilesDb(
    std::string_view tsName,
    std::string_view fmtStr,
    std::string_view boundsStr, // may be empty to test TMS tile -> WGS84 derivation!
    std::string_view centerStr,
    int16_t z0, int16_t x0, int16_t y0,
    int16_t z1, int16_t x1, int16_t y1)
{
    std::vector<uint8_t> db(3 * 4096, 0);
    std::memcpy(db.data(), "SQLite format 3\0", 16);
    PutU16BE(db.data() + 16, 4096);
    db[18] = 1; db[19] = 1; db[21] = 64; db[22] = 32; db[23] = 32;
    PutU32BE(db.data() + 28, 3);
    PutU32BE(db.data() + 40, 1);
    PutU32BE(db.data() + 44, 4);
    PutU32BE(db.data() + 56, 1); // UTF-8
    std::memcpy(db.data() + 68, "MPBX", 4);

    auto textCol = [](std::string_view s) -> std::pair<uint64_t, std::vector<uint8_t>> {
        return { 13ULL + 2ULL * s.size(), std::vector<uint8_t>(s.begin(), s.end()) };
    };
    auto int16Col = [](int16_t v) -> std::pair<uint64_t, std::vector<uint8_t>> {
        uint16_t u = static_cast<uint16_t>(v);
        return { 2ULL, { static_cast<uint8_t>(u >> 8), static_cast<uint8_t>(u & 0xFFu) } };
    };
    auto blobCol = [](const std::vector<uint8_t>& b) -> std::pair<uint64_t, std::vector<uint8_t>> {
        return { 12ULL + 2ULL * b.size(), b };
    };

    // Page 1: sqlite_master -> metadata (rootpage=2) & tiles (rootpage=3)
    std::vector<uint8_t> mMeta = MakeSqliteRecord({
        textCol("table"), textCol("metadata"), textCol("metadata"), { 1ULL, { 2 } },
        textCol("CREATE TABLE metadata (name TEXT, value TEXT)")
    });
    std::vector<uint8_t> mTiles = MakeSqliteRecord({
        textCol("table"), textCol("tiles"), textCol("tiles"), { 1ULL, { 3 } },
        textCol("CREATE TABLE tiles (zoom_level INTEGER, tile_column INTEGER, tile_row INTEGER, tile_data BLOB)")
    });
    WriteSqliteLeafPageCells(db.data(), 100, { { 1, mMeta }, { 2, mTiles } });

    // Page 2: metadata rows
    std::vector<std::pair<uint64_t, std::vector<uint8_t>>> metaCells;
    uint64_t rid = 1;
    metaCells.push_back({ rid++, MakeSqliteRecord({ textCol("name"), textCol(tsName) }) });
    metaCells.push_back({ rid++, MakeSqliteRecord({ textCol("format"), textCol(fmtStr) }) });
    metaCells.push_back({ rid++, MakeSqliteRecord({ textCol("minzoom"), textCol("4") }) });
    metaCells.push_back({ rid++, MakeSqliteRecord({ textCol("maxzoom"), textCol("12") }) });
    if (!boundsStr.empty()) {
        metaCells.push_back({ rid++, MakeSqliteRecord({ textCol("bounds"), textCol(boundsStr) }) });
    }
    if (!centerStr.empty()) {
        metaCells.push_back({ rid++, MakeSqliteRecord({ textCol("center"), textCol(centerStr) }) });
    }
    WriteSqliteLeafPageCells(db.data() + 4096, 0, metaCells);

    // Page 3: tiles rows
    std::vector<uint8_t> fakePng = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    std::vector<uint8_t> t0 = MakeSqliteRecord({ int16Col(z0), int16Col(x0), int16Col(y0), blobCol(fakePng) });
    std::vector<uint8_t> t1 = MakeSqliteRecord({ int16Col(z1), int16Col(x1), int16Col(y1), blobCol(fakePng) });
    WriteSqliteLeafPageCells(db.data() + 8192, 0, { { 1, t0 }, { 2, t1 } });
    return db;
}

} // namespace

// ============================================================================
// Stage 15 ("15.docs.office") Self-Test Runner
// ============================================================================
void RunFormatTestsDocs(TestCounter& tc) {
    TempFileRegistry tmp(L"docs_office_test");
    const std::wstring tdDir = TestDataDir();
    const std::vector<uint8_t> kGarbage = { 0xDE, 0xAD, 0xBE, 0xEF, 0x00, 0xFF, 0x13, 0x37, 0x42, 0x99, 0xAA, 0x55 };

    // ------------------------------------------------------------------------
    // 0. Repository testdata/ Regression & Real Multi-Page B-Tree Verification
    // ------------------------------------------------------------------------
    {
        ParsedOfficeDocument chinook;
        bool ok = SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\chinook_sample.sqlite", chinook);
        bool hasDecodedTableRows = chinook.sheets.size() >= 2 && chinook.sheets[1].rows.size() >= 2;
        tc.Record(ok && chinook.valid && chinook.sheets.size() >= 10 && hasDecodedTableRows &&
                  DocContainsCI(chinook, L"album") && DocContainsCI(chinook, L"artist") && DocContainsCI(chinook, L"track"),
            L"DocsOffice.TestData.ChinookSqliteBTree",
            L"sheets=" + std::to_wstring(chinook.sheets.size()));

        ParsedOfficeDocument pq;
        bool pqOk = SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\data\\parquet_v2_zstd_delta.parquet", pq);
        std::vector<uint8_t> legacyFakePar1 = {
            'P','A','R','1', 's','e','n','s','o','r','_','i','d',0, 't','e','m','p',0,
            0x0F, 0x00, 0x00, 0x00, 'P','A','R','1'
        };
        tc.Record(pqOk && pq.valid && !pq.sheets.empty() &&
                  DocContains(pq, L"WARSAW") && DocContains(pq, L"PL-MAZ") &&
                  InspectFails(tmp.Write(L"legacy_non_thrift_trap.parquet", legacyFakePar1)),
            L"DocsOffice.TestData.TelemetryParquet");

        ParsedOfficeDocument av;
        bool avOk = SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\device_events.avro", av);
        tc.Record(avOk && av.valid && !av.sheets.empty() && DocContains(av, L"device_id"),
            L"DocsOffice.TestData.DeviceEventsAvro");

        ParsedOfficeDocument bs;
        bool bsOk = SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\config_document.bson", bs);
        tc.Record(bsOk && bs.valid && !bs.sheets.empty() && DocContains(bs, L"Explorer2"),
            L"DocsOffice.TestData.ConfigDocumentBson");

        std::wstring repoXlsx = tdDir + L"\\spreadsheet_workbook.xlsx";
        if (GetFileAttributesW(repoXlsx.c_str()) != INVALID_FILE_ATTRIBUTES) {
            ParsedOfficeDocument xlsxFix;
            bool xOk = SpreadsheetDocViewer::InspectOfficeFile(repoXlsx, xlsxFix) &&
                       xlsxFix.valid && xlsxFix.isSpreadsheet &&
                       !xlsxFix.sheets.empty() && !xlsxFix.sheets[0].rows.empty();
            tc.Record(xOk, L"DocsOffice.TestData.SpreadsheetWorkbookXlsx",
                L"sheets=" + std::to_wstring(xlsxFix.sheets.size()));
        }

        std::wstring repoOds = tdDir + L"\\calc_spreadsheet.ods";
        if (GetFileAttributesW(repoOds.c_str()) != INVALID_FILE_ATTRIBUTES) {
            ParsedOfficeDocument odsFix;
            bool oOk = SpreadsheetDocViewer::InspectOfficeFile(repoOds, odsFix) &&
                       odsFix.valid && odsFix.isSpreadsheet &&
                       odsFix.formatTitle == L"OpenDocument Spreadsheet (.ods)" &&
                       !odsFix.sheets.empty();
            bool noTrailingBloat = oOk;
            for (const auto& sh : odsFix.sheets) {
                if (sh.rows.empty() || sh.rows.size() >= 500 || sh.maxCols == 0 || sh.maxCols >= 64) {
                    noTrailingBloat = false;
                }
            }
            tc.Record(noTrailingBloat, L"DocsOffice.TestData.CalcSpreadsheetOdsNoTrailingBloat",
                odsFix.sheets.empty()
                    ? L"sheets=0"
                    : (L"rows=" + std::to_wstring(odsFix.sheets[0].rows.size()) +
                       L" maxCols=" + std::to_wstring(odsFix.sheets[0].maxCols)));
        }
    }

    // ------------------------------------------------------------------------
    // 1. Legacy Excel OLE2 BIFF8 (.xls) — SST CONTINUE Spanning + RK/MULRK/FORMULA
    // ------------------------------------------------------------------------
    {
        std::wstring pA = tmp.Write(L"book_a.xls", BuildBiff8Xls("RevenueQ1", "NorthRegion", "SplitHead_", "TailAlpha", 4250.75, -915, "FX_OK_A", true));
        std::wstring pB = tmp.Write(L"book_b.xls", BuildBiff8Xls("InventoryQ4", "SouthDepot", "CrossRec_", "OmegaEnd", 9812.5, 2048, "FX_OK_B", false));
        std::wstring pBad = tmp.Write(L"bad.xls", kGarbage);

        ParsedOfficeDocument dA, dB;
        bool okA = SpreadsheetDocViewer::InspectOfficeFile(pA, dA);
        bool okB = SpreadsheetDocViewer::InspectOfficeFile(pB, dB);
        bool cellsOk = okA && okB && dA.valid && dB.valid &&
            dA.sheets.size() == 1 && dA.sheets[0].name == L"RevenueQ1" &&
            SheetContains(dA, L"RevenueQ1", L"NorthRegion") &&
            SheetContains(dA, L"RevenueQ1", L"SplitHead_TailAlpha") &&
            SheetContains(dA, L"RevenueQ1", L"4250.75") &&
            SheetContains(dA, L"RevenueQ1", L"-915") &&
            SheetContains(dA, L"RevenueQ1", L"123.45") &&
            SheetContains(dA, L"RevenueQ1", L"FX_OK_A") &&
            SheetContains(dA, L"RevenueQ1", L"TRUE") &&
            SheetContains(dB, L"InventoryQ4", L"CrossRec_OmegaEnd") &&
            SheetContains(dB, L"InventoryQ4", L"FALSE") &&
            HashParsedDoc(dA) != HashParsedDoc(dB) &&
            InspectFails(pBad);
        tc.Record(cellsOk, L"DocsOffice.Biff8Xls.Ole2SstContinueAndRecords");

        // A workbook larger than the 32 MB a reader is handed, its directory and Workbook stream past that: a
        // compound file is read whole, so the sheet is found and the title does not claim only the start was read
        {
            std::vector<uint8_t> big = MakeOle2V4SingleStreamAt(
                L"Workbook", BuildBiff8Workbook("FarSheet", "FarAwayLabel", "Split_", "Tail", 31337.5, 77, "FX_FAR", true), 8460);
            std::wstring pBig = tmp.Write(L"book_big.xls", big);
            big.clear();
            big.shrink_to_fit();
            ParsedOfficeDocument dBig;
            bool bigOk = SpreadsheetDocViewer::InspectOfficeFile(pBig, dBig) && dBig.valid &&
                         SheetContains(dBig, L"FarSheet", L"FarAwayLabel") && SheetContains(dBig, L"FarSheet", L"31337.5") &&
                         dBig.formatTitle.find(L"only the first") == std::wstring::npos;
            DeleteFileW(pBig.c_str());
            tc.Record(bigOk, L"DocsOffice.Biff8Xls.Over32MbCompoundFileReadWhole", dBig.formatTitle);
        }
    }

    // ------------------------------------------------------------------------
    // 2. SQLite 3 Multi-Page B-Tree (.sqlite) & OGC GeoPackage (.gpkg)
    // ------------------------------------------------------------------------
    {
        std::wstring sA = tmp.Write(L"db_a.sqlite", BuildSqliteBtreeDb("thermocouples", "probe_alpha", 23.5, "probe_beta", 88.25));
        std::wstring sB = tmp.Write(L"db_b.sqlite", BuildSqliteBtreeDb("barometers", "station_west", 1013.25, "station_east", 998.5));
        std::wstring sBad = tmp.Write(L"bad.sqlite", kGarbage);

        ParsedOfficeDocument dA, dB;
        bool okA = SpreadsheetDocViewer::InspectOfficeFile(sA, dA);
        bool okB = SpreadsheetDocViewer::InspectOfficeFile(sB, dB);
        tc.Record(okA && okB && dA.valid && dB.valid &&
                  SheetContains(dA, L"thermocouples", L"probe_alpha") &&
                  SheetContains(dA, L"thermocouples", L"101") &&
                  SheetContains(dA, L"thermocouples", L"88.25") &&
                  SheetContains(dB, L"barometers", L"station_west") &&
                  SheetContains(dB, L"barometers", L"1013.25") &&
                  HashParsedDoc(dA) != HashParsedDoc(dB) &&
                  InspectFails(sBad),
            L"DocsOffice.Sqlite3.MultiPageBTreeRecords");

        std::wstring gA = tmp.Write(L"map_a.gpkg", BuildGeoPackageDb("PragueCastle", 50.0909, 14.4005, "CharlesBridge", 50.0865, 14.4114));
        std::wstring gB = tmp.Write(L"map_b.gpkg", BuildGeoPackageDb("ViennaOpera", 48.2032, 16.3691, "PraterPark", 48.2167, 16.3958));
        std::wstring gBad = tmp.Write(L"bad.gpkg", kGarbage);

        ParsedOfficeDocument gdA, gdB;
        bool gOkA = SpreadsheetDocViewer::InspectOfficeFile(gA, gdA);
        bool gOkB = SpreadsheetDocViewer::InspectOfficeFile(gB, gdB);
        tc.Record(gOkA && gOkB && gdA.valid && gdB.valid &&
                  gdA.hasGeoTrack && gdA.geoPoints.size() == 2 &&
                  std::fabs(gdA.geoPoints[0].lat - 50.0909) < 1e-4 &&
                  std::fabs(gdA.geoPoints[0].lon - 14.4005) < 1e-4 &&
                  std::fabs(gdB.geoPoints[0].lat - 48.2032) < 1e-4 &&
                  SheetContains(gdA, L"landmarks", L"PragueCastle") &&
                  HashParsedDoc(gdA) != HashParsedDoc(gdB) &&
                  InspectFails(gBad),
            L"DocsOffice.GeoPackage.SqliteWkbGeometryPoints");
        // WITHOUT ROWID: rows come from the index b-tree in key order (the interior cell's row between its children),
        // columns go back to table order and the long row is read whole past the index-page overflow limit
        std::string longNote;
        for (int i = 0; i < 3000; ++i) longNote.push_back(static_cast<char>('a' + i % 26));
        std::wstring wr = tmp.Write(L"without_rowid.sqlite", BuildSqliteWithoutRowidDb(longNote));
        ParsedOfficeDocument wd;
        const bool wOk = SpreadsheetDocViewer::InspectOfficeFile(wr, wd);
        const SpreadsheetSheet* kv = nullptr;
        for (const auto& sh : wd.sheets) if (sh.name == L"kv") kv = &sh;
        auto rowIs = [&](size_t r, const std::wstring& a, const std::wstring& b, const std::wstring& c) {
            return kv && kv->rows.size() > r && kv->rows[r].size() >= 3 && kv->rows[r][0] == a && kv->rows[r][1] == b && kv->rows[r][2] == c;
        };
        const std::wstring wLong(longNote.begin(), longNote.end());
        tc.Record(wOk && kv && kv->rows.size() == 4 &&
                  rowIs(0, L"val", L"k", L"note") && rowIs(1, L"one", L"1", L"first") &&
                  rowIs(2, L"two", L"2", L"mid") && rowIs(3, L"three", L"3", wLong),
            L"DocsOffice.Sqlite3.WithoutRowidIndexBTreeAndOverflow",
            kv ? (L"rows=" + std::to_wstring(kv->rows.size())) : L"no kv sheet");
    }

    // ------------------------------------------------------------------------
    // 3. Apache Parquet (.parquet — Thrift Compact Footer + Data Page Decoder)
    // ------------------------------------------------------------------------
    {
        std::wstring pA = tmp.Write(L"part_a.parquet", BuildParquetFile(701, 36.5, "rack_north", 702, 41.25, "rack_south"));
        std::wstring pB = tmp.Write(L"part_b.parquet", BuildParquetFile(901, -12.75, "cryo_bay1", 902, -18.5, "cryo_bay2"));
        std::wstring pBad = tmp.Write(L"bad.parquet", kGarbage);

        ParsedOfficeDocument dA, dB;
        bool okA = SpreadsheetDocViewer::InspectOfficeFile(pA, dA);
        bool okB = SpreadsheetDocViewer::InspectOfficeFile(pB, dB);
        tc.Record(okA && okB && dA.valid && dB.valid &&
                  SheetContains(dA, L"Parquet_Schema_And_Stats", L"INT32") &&
                  SheetContains(dA, L"Parquet_Schema_And_Stats", L"DOUBLE") &&
                  SheetContains(dA, L"Parquet_Data_Preview", L"701") &&
                  SheetContains(dA, L"Parquet_Data_Preview", L"36.5") &&
                  SheetContains(dA, L"Parquet_Data_Preview", L"rack_north") &&
                  SheetContains(dB, L"Parquet_Data_Preview", L"cryo_bay2") &&
                  HashParsedDoc(dA) != HashParsedDoc(dB) &&
                  InspectFails(pBad),
            L"DocsOffice.Parquet.ThriftFooterAndPlainPages");

        // Logical types shown as what they stand for, not as raw integers
        std::wstring pL = tmp.Write(L"orders_logical.parquet", BuildParquetLogicalFile());
        ParsedOfficeDocument dL;
        const bool okL = SpreadsheetDocViewer::InspectOfficeFile(pL, dL) && dL.valid;
        const bool date = SheetContains(dL, L"Parquet_Data_Preview", L"2024-01-01") && !SheetContains(dL, L"Parquet_Data_Preview", L"19723");
        const bool ts = SheetContains(dL, L"Parquet_Data_Preview", L"2024-01-01 12:34:56.789012");
        const bool dec = SheetContains(dL, L"Parquet_Data_Preview", L"-123.45");
        const bool fix = SheetContains(dL, L"Parquet_Data_Preview", L"1234.567");
        tc.Record(okL && date && ts && dec && fix, L"DocsOffice.Parquet.LogicalDateTimestampDecimal",
                  L"ok=" + std::to_wstring(okL) + L" date=" + std::to_wstring(date) + L" ts=" + std::to_wstring(ts) +
                  L" dec=" + std::to_wstring(dec) + L" fix=" + std::to_wstring(fix));
    }

    // ------------------------------------------------------------------------
    // 4. Apache Avro OCF (.avro — Null & Deflate Data Blocks)
    // ------------------------------------------------------------------------
    {
        std::wstring pA = tmp.Write(L"ev_null.avro", BuildAvroOcfFile(false, 1001, "edge-gw-01", 0.42, 1002, "edge-gw-02", 0.87));
        std::wstring pB = tmp.Write(L"ev_deflate.avro", BuildAvroOcfFile(true, 5001, "core-db-09", 0.15, 5002, "core-db-10", 0.93));
        std::wstring pBad = tmp.Write(L"bad.avro", kGarbage);

        ParsedOfficeDocument dA, dB;
        bool okA = SpreadsheetDocViewer::InspectOfficeFile(pA, dA);
        bool okB = SpreadsheetDocViewer::InspectOfficeFile(pB, dB);
        tc.Record(okA && okB && dA.valid && dB.valid &&
                  SheetContains(dA, L"Avro_Records", L"1001") &&
                  SheetContains(dA, L"Avro_Records", L"edge-gw-01") &&
                  SheetContains(dB, L"Avro_Records", L"5002") &&
                  SheetContains(dB, L"Avro_Records", L"core-db-10") &&
                  HashParsedDoc(dA) != HashParsedDoc(dB) &&
                  InspectFails(pBad),
            L"DocsOffice.Avro.OcfNullAndDeflateBlocks");
    }

    // ------------------------------------------------------------------------
    // 5. MongoDB BSON (.bson — Nested Subdocument, ObjectId, UTC Datetime)
    // ------------------------------------------------------------------------
    {
        std::wstring pA = tmp.Write(L"doc_a.bson", BuildBsonDoc("auth-api", 8443, 12.5, 0x0A));
        std::wstring pB = tmp.Write(L"doc_b.bson", BuildBsonDoc("billing-worker", 9090, 48.75, 0x0B));
        std::wstring pBad = tmp.Write(L"bad.bson", kGarbage);

        ParsedOfficeDocument dA, dB;
        bool okA = SpreadsheetDocViewer::InspectOfficeFile(pA, dA);
        bool okB = SpreadsheetDocViewer::InspectOfficeFile(pB, dB);
        tc.Record(okA && okB && dA.valid && dB.valid &&
                  DocContains(dA, L"auth-api") && DocContains(dA, L"8443") && DocContains(dA, L"2025-01-15") &&
                  DocContains(dB, L"billing-worker") && DocContains(dB, L"48.75") &&
                  HashParsedDoc(dA) != HashParsedDoc(dB) &&
                  InspectFails(pBad),
            L"DocsOffice.Bson.RecursiveTypedElements");
    }

    // ------------------------------------------------------------------------
    // 6. NumPy (.npy & .npz) + Jupyter Notebook (.ipynb) + CBOR + MessagePack
    // ------------------------------------------------------------------------
    {
        auto npyA = BuildNpy2D(1.25, 2.5, 3.75, 5.0);
        auto npyB = BuildNpy2D(10.0, 20.0, 30.0, 40.0);
        std::wstring pNpyA = tmp.Write(L"mat_a.npy", npyA);
        std::wstring pNpyB = tmp.Write(L"mat_b.npy", npyB);
        std::wstring pNpyBad = tmp.Write(L"bad.npy", kGarbage);

        ParsedOfficeDocument dA, dB;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(pNpyA, dA) &&
                  SpreadsheetDocViewer::InspectOfficeFile(pNpyB, dB) &&
                  dA.valid && dB.valid &&
                  DocContains(dA, L"3.75") && DocContains(dB, L"40") &&
                  HashParsedDoc(dA) != HashParsedDoc(dB) && InspectFails(pNpyBad),
            L"DocsOffice.NumPy.Npy2DTensors");

        std::wstring pNpzA = tmp.Write(L"arch_a.npz", MakeZipStoreArchive({ { "layer1.npy", npyA } }));
        std::wstring pNpzB = tmp.Write(L"arch_b.npz", MakeZipStoreArchive({ { "layer2.npy", npyB } }));
        std::wstring pNpzBad = tmp.Write(L"bad.npz", kGarbage);
        ParsedOfficeDocument nzA, nzB;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(pNpzA, nzA) &&
                  SpreadsheetDocViewer::InspectOfficeFile(pNpzB, nzB) &&
                  nzA.valid && nzB.valid &&
                  DocContains(nzA, L"layer1") && DocContains(nzB, L"layer2") &&
                  HashParsedDoc(nzA) != HashParsedDoc(nzB) && InspectFails(pNpzBad),
            L"DocsOffice.NumPy.NpzArchive");

        // An .npz larger than the 32 MB a reader is handed, an array stored past that and the ZIP directory at the
        // end: both come from the file, and the title does not claim only the start was read
        {
            std::vector<uint8_t> filler(33u * 1024 * 1024, 0);
            std::vector<uint8_t> npz = MakeZipStoreArchive({ { "filler.bin", filler }, { "tail_layer.npy", BuildNpy2D(7.5, 8.25, 9.0, 9.75) } });
            filler.clear();
            filler.shrink_to_fit();
            std::wstring pNpzBig = tmp.Write(L"arch_big.npz", npz);
            npz.clear();
            npz.shrink_to_fit();
            ParsedOfficeDocument nzBig;
            bool npzBigOk = SpreadsheetDocViewer::InspectOfficeFile(pNpzBig, nzBig) && nzBig.valid &&
                            DocContains(nzBig, L"tail_layer") && DocContains(nzBig, L"9.75") &&
                            nzBig.formatTitle.find(L"only the first") == std::wstring::npos;
            DeleteFileW(pNpzBig.c_str());
            tc.Record(npzBigOk, L"DocsOffice.NumPy.Over32MbNpzReadFromTheFile", nzBig.formatTitle);
        }

        std::wstring nbA = tmp.WriteText(L"nb_a.ipynb",
            R"({"nbformat":4,"nbformat_minor":5,"metadata":{"kernelspec":{"display_name":"Python 3.12"}},"cells":[{"cell_type":"markdown","source":["# Gradient Descent Report"]},{"cell_type":"code","execution_count":1,"source":["loss = 0.0125"],"outputs":[{"text":["converged_ok\n"]}]}]})");
        std::wstring nbB = tmp.WriteText(L"nb_b.ipynb",
            R"({"nbformat":4,"nbformat_minor":5,"metadata":{"kernelspec":{"display_name":"Julia 1.10"}},"cells":[{"cell_type":"markdown","source":["# Spectral FFT Analysis"]},{"cell_type":"code","execution_count":2,"source":["peak_hz = 440.0"],"outputs":[{"text":["harmonic_detected\n"]}]}]})");
        std::wstring nbBad = tmp.Write(L"bad.ipynb", kGarbage);
        ParsedOfficeDocument inA, inB;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(nbA, inA) &&
                  SpreadsheetDocViewer::InspectOfficeFile(nbB, inB) &&
                  inA.valid && inB.valid && !inA.isSpreadsheet &&
                  DocContains(inA, L"Gradient Descent Report") && DocContains(inA, L"converged_ok") &&
                  DocContains(inB, L"Spectral FFT Analysis") &&
                  HashParsedDoc(inA) != HashParsedDoc(inB) && InspectFails(nbBad),
            L"DocsOffice.Jupyter.IpynbStructuredCells");

        // Jupyter outputs beyond plain streams: execute_result text/plain, errors, image-only display data
        std::wstring nbOut = tmp.WriteText(L"nb_out.ipynb",
            R"({"nbformat":4,"nbformat_minor":5,"metadata":{},"cells":[{"cell_type":"code","execution_count":7,"source":"x = 6*7\nx","outputs":[)"
            R"({"output_type":"execute_result","execution_count":7,"data":{"text/plain":["42"]},"metadata":{}},)"
            R"({"output_type":"error","ename":"ZeroDivisionError","evalue":"division by zero","traceback":[]},)"
            R"({"output_type":"display_data","data":{"image/png":"iVBORw0KGgo="},"metadata":{}}]}]})");
        ParsedOfficeDocument inOut;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(nbOut, inOut) && inOut.valid &&
                  DocContains(inOut, L"Out [7]: 42") && DocContains(inOut, L"ZeroDivisionError: division by zero") &&
                  DocContains(inOut, L"[image/png output]") && DocContains(inOut, L"In [7]"),
            L"DocsOffice.Jupyter.ExecuteResultErrorAndImageOutputs");

        // GeoJSON is parsed as JSON: MultiPolygon is not mistaken for Polygon, escaped strings and
        // property columns come through, every vertex reaches the map, bare geometries are accepted
        std::wstring gjA = tmp.WriteText(L"multi.geojson",
            R"({"type":"FeatureCollection","features":[)"
            R"({"type":"Feature","id":"lake-7","geometry":{"type":"MultiPolygon","coordinates":[[[[10,50],[11,50],[11,51],[10,50]]],[[[12,52],[13,52],[13,53],[12,52]]]]},"properties":{"name":"Twin \"Lakes\"","area_km2":12.5}},)"
            R"({"type":"Feature","geometry":{"type":"LineString","coordinates":[[19.94,50.06,210],[21.01,52.22,95]]},"properties":{"name":"Rail \u0141\u00f3d\u017a","operator":"PKP"}},)"
            R"({"type":"Feature","geometry":null,"properties":{"name":"No geometry"}}]})");
        std::wstring gjB = tmp.WriteText(L"bare.geojson", R"({"type":"Point","coordinates":[2.35,48.86]})");
        std::wstring gjBad = tmp.WriteText(L"bad.geojson", R"({"type":"Feature","geometry":{"type":"Point","coordinates":[1,2]},)");
        std::wstring gjNot = tmp.WriteText(L"not.geojson", R"({"hello":"Feature coordinates Point"})");
        ParsedOfficeDocument gA, gB;
        bool gOk = SpreadsheetDocViewer::InspectOfficeFile(gjA, gA) && gA.valid &&
                   SheetContains(gA, L"GeoJSON_Features", L"MultiPolygon") &&
                   SheetContains(gA, L"GeoJSON_Features", L"Twin \"Lakes\"") &&
                   SheetContains(gA, L"GeoJSON_Features", L"12.5") &&
                   SheetContains(gA, L"GeoJSON_Features", L"lake-7") &&
                   SheetContains(gA, L"GeoJSON_Features", L"Rail \u0141\u00f3d\u017a") &&
                   SheetContains(gA, L"GeoJSON_Features", L"(no geometry)") &&
                   SheetContains(gA, L"GeoJSON_Summary", L"Geometry: MultiPolygon") &&
                   gA.geoPoints.size() == 10 && gA.hasGeoTrack &&
                   SpreadsheetDocViewer::InspectOfficeFile(gjB, gB) && gB.valid &&
                   SheetContains(gB, L"GeoJSON_Features", L"[2.35, 48.86]") &&
                   InspectFails(gjBad) && InspectFails(gjNot);
        tc.Record(gOk, L"DocsOffice.GeoJson.Rfc7946ParsedNotScanned",
                  L"points=" + std::to_wstring(gA.geoPoints.size()));

        // JSON Lines: nested values stay in their own cell, escaped quotes do not split records,
        // a broken line is counted, a pretty-printed array falls back to whole-document parsing
        std::wstring ndA = tmp.WriteText(L"events.jsonl",
            "{\"id\":1,\"msg\":\"say \\\"hi\\\", then go\",\"tags\":[\"a\",\"b\"]}\r\n"
            "\n"
            "{\"id\":2,\"nested\":{\"k\":\"v,}\"},\"msg\":\"second\"}\n"
            "{\"id\":3,\"msg\":\"broken\"\n"
            "17\n");
        std::wstring ndB = tmp.WriteText(L"pretty.jsonl", "[\n  {\"sensor\": \"t1\", \"value\": 21.5},\n  {\"sensor\": \"t2\", \"value\": 19}\n]\n");
        std::wstring ndBad = tmp.WriteText(L"bad.jsonl", "this is not json\n{\"a\":1}\n");
        ParsedOfficeDocument nA, nB;
        bool nOk = SpreadsheetDocViewer::InspectOfficeFile(ndA, nA) && nA.valid &&
                   SheetContains(nA, L"JSON_Lines", L"say \"hi\", then go") &&
                   SheetContains(nA, L"JSON_Lines", L"[\"a\", \"b\"]") &&
                   SheetContains(nA, L"JSON_Lines", L"{\"k\": \"v,}\"}") &&
                   SheetContains(nA, L"JSON_Lines", L"17") &&
                   SheetContains(nA, L"JSON_Lines_Summary", L"1 (first at line 4)") &&
                   SpreadsheetDocViewer::InspectOfficeFile(ndB, nB) && nB.valid &&
                   SheetContains(nB, L"JSON_Lines", L"21.5") && SheetContains(nB, L"JSON_Lines", L"t2") &&
                   InspectFails(ndBad);
        tc.Record(nOk, L"DocsOffice.JsonLines.PerLineJsonParsing");

        // HAR: the time and status of each row belong to the same entry (not the next entry's)
        std::wstring harA = tmp.WriteText(L"trace.har",
            R"({"log":{"version":"1.2","creator":{"name":"WebInspector","version":"537.36"},"pages":[{"id":"p1","title":"Checkout"}],"entries":[)"
            R"({"startedDateTime":"2026-11-17T00:00:00.000Z","time":12.5,"request":{"method":"GET","url":"https://shop.example/cart"},"response":{"status":200,"statusText":"OK","content":{"size":5120,"mimeType":"text/html"}},"serverIPAddress":"192.0.2.10"},)"
            R"({"startedDateTime":"2026-11-17T00:00:01.000Z","time":480,"request":{"method":"POST","url":"https://shop.example/pay"},"response":{"status":502,"statusText":"Bad Gateway","content":{"size":0,"mimeType":"application/json"}}}]}})");
        std::wstring harBad = tmp.WriteText(L"bad.har", R"({"log":{"entries":"nope"}})");
        ParsedOfficeDocument hA;
        bool hOk = SpreadsheetDocViewer::InspectOfficeFile(harA, hA) && hA.valid && !hA.sheets.empty() &&
                   hA.sheets[0].rows.size() == 3 &&
                   hA.sheets[0].rows[1][2] == L"GET" && hA.sheets[0].rows[1][7] == L"12.5" &&
                   hA.sheets[0].rows[2][3] == L"502 Bad Gateway" && hA.sheets[0].rows[2][7] == L"480.0" &&
                   SheetContains(hA, L"HAR_Summary", L"WebInspector 537.36") &&
                   SheetContains(hA, L"HAR_Summary", L"Checkout") &&
                   SheetContains(hA, L"HAR_Summary", L"5120") &&
                   InspectFails(harBad);
        tc.Record(hOk, L"DocsOffice.Har.EntriesFromParsedLog");

        // Streamed JSON: a collection / log cut short (e.g. by the 32 MB read limit) still shows what came before
        // the cut, marked incomplete; a cut inside the first feature, or an untyped complete document, is rejected
        std::wstring gjCut = tmp.WriteText(L"cut.geojson",
            R"({"type":"FeatureCollection","features":[)"
            R"({"type":"Feature","geometry":{"type":"Point","coordinates":[19.94,50.06]},"properties":{"name":"Krakow"}},)"
            R"({"type":"Feature","geometry":{"type":"Point","coordinates":[21.01,52.23]},"properties":{"name":"Warsaw"}},)"
            R"({"type":"Feature","geometry":{"type":"LineStr)");
        std::wstring gjCutEarly = tmp.WriteText(L"cut_early.geojson", R"({"type":"FeatureCollection","features":[{"type":"Feature","geom)");
        std::wstring gjEmpty = tmp.WriteText(L"empty.geojson", R"({"type":"FeatureCollection","features":[]})");
        std::wstring gjUntyped = tmp.WriteText(L"untyped.geojson", R"({"features":[{"type":"Feature","geometry":null,"properties":{}}]})");
        std::wstring harCut = tmp.WriteText(L"cut.har",
            R"({"log":{"version":"1.2","creator":{"name":"Firefox","version":"140"},"entries":[)"
            R"({"startedDateTime":"2026-11-17T00:00:00.000Z","time":3,"request":{"method":"GET","url":"https://a.example/"},"response":{"status":304,"content":{"size":0}}},)"
            R"({"startedDateTime":"2026-11-17T00:00:01.000Z","time":4,"request":{"method":"GET","url":"https://a.exa)");
        ParsedOfficeDocument gCut, gEmpty, hCut;
        bool cutOk = SpreadsheetDocViewer::InspectOfficeFile(gjCut, gCut) && gCut.valid &&
                     gCut.sheets.size() == 2 && gCut.sheets[0].rows.size() == 3 &&
                     SheetContains(gCut, L"GeoJSON_Features", L"Warsaw") &&
                     SheetContains(gCut, L"GeoJSON_Summary", L"incomplete") && gCut.geoPoints.size() == 2 &&
                     SpreadsheetDocViewer::InspectOfficeFile(gjEmpty, gEmpty) && gEmpty.valid &&
                     !SheetContains(gEmpty, L"GeoJSON_Summary", L"incomplete") &&
                     InspectFails(gjCutEarly) && InspectFails(gjUntyped) &&
                     SpreadsheetDocViewer::InspectOfficeFile(harCut, hCut) && hCut.valid && !hCut.sheets.empty() &&
                     hCut.sheets[0].rows.size() == 2 && hCut.sheets[0].rows[1][3] == L"304" &&
                     SheetContains(hCut, L"HAR_Summary", L"Firefox 140") &&
                     SheetContains(hCut, L"HAR_Summary", L"incomplete");
        tc.Record(cutOk, L"DocsOffice.GeoJsonHar.StreamedUpToTheCut",
                  L"gjRows=" + std::to_wstring(gCut.sheets.empty() ? 0 : gCut.sheets[0].rows.size()) +
                  L" harRows=" + std::to_wstring(hCut.sheets.empty() ? 0 : hCut.sheets[0].rows.size()));

        // GPX read element by element: entities decoded, commented-out points ignored, segments numbered,
        // tracks / routes / waypoints all reach the map
        std::wstring gpxA = tmp.WriteText(L"ride.gpx",
            "<?xml version=\"1.0\"?>\n<gpx version=\"1.1\" creator=\"UnitTest &amp; Co\">\n"
            " <metadata><name>Ride &lt;Morning&gt;</name></metadata>\n"
            " <wpt lat=\"50.0\" lon=\"19.9\"><name>Start Caf\xC3\xA9</name></wpt>\n"
            " <trk><name>Loop</name>\n"
            "  <trkseg><trkpt lat=\"50.01\" lon=\"19.91\"><ele>210.5</ele><time>2026-01-01T08:00:00Z</time></trkpt>\n"
            "          <trkpt lat=\"50.02\" lon=\"19.92\"><ele>215</ele></trkpt></trkseg>\n"
            "  <trkseg><trkpt lat=\"50.03\" lon=\"19.93\"/></trkseg>\n"
            " </trk>\n"
            " <!-- <trk><trkseg><trkpt lat=\"1\" lon=\"1\"/></trkseg></trk> -->\n"
            " <rte><name>Plan</name><rtept lat=\"50.05\" lon=\"19.95\"/></rte>\n"
            "</gpx>\n");
        std::wstring gpxBad = tmp.WriteText(L"cut.gpx", "<gpx version=\"1.1\"><trk><trkseg><trkpt lat=\"1\" lon=\"2\">");
        ParsedOfficeDocument gpA;
        bool gpOk = SpreadsheetDocViewer::InspectOfficeFile(gpxA, gpA) && gpA.valid &&
                    gpA.geoPoints.size() == 5 && gpA.hasGeoTrack &&
                    SheetContains(gpA, L"GPX_Summary", L"UnitTest & Co") &&
                    SheetContains(gpA, L"GPX_Summary", L"Ride <Morning>") &&
                    SheetContains(gpA, L"GPX_Summary", L"2 segments, 3 points") &&
                    SheetContains(gpA, L"GPS_Points", L"Start Caf\u00e9") &&
                    SheetContains(gpA, L"GPS_Points", L"210.5") &&
                    gpA.sheets[0].rows.size() == 6 && gpA.sheets[0].rows[3][3] == L"2" &&
                    InspectFails(gpxBad);
        tc.Record(gpOk, L"DocsOffice.Gpx.ElementParsedTracksRoutesWaypoints",
                  L"points=" + std::to_wstring(gpA.geoPoints.size()));

        // A 60000-point recording (beyond both the 20000-row table and the 50000-point map): the map keeps the whole
        // track, thinned evenly, from its first point to (nearly) its last, and the summary still counts every point
        {
            std::string big = "<gpx version=\"1.1\"><trk><name>Long</name><trkseg>";
            big.reserve(60000 * 64 + 64);
            char pt[96];
            for (int i = 0; i < 60000; ++i) {
                sprintf_s(pt, "<trkpt lat=\"%.6f\" lon=\"19.900000\"><ele>%d</ele></trkpt>", 50.0 + i * 1e-5, 200 + i % 50);
                big += pt;
            }
            big += "</trkseg></trk></gpx>";
            std::wstring gpxLong = tmp.WriteText(L"long_ride.gpx", big.c_str());
            ParsedOfficeDocument gpL;
            const bool loaded = SpreadsheetDocViewer::InspectOfficeFile(gpxLong, gpL) && gpL.valid && gpL.geoPoints.size() >= 2;
            bool longOk = loaded && gpL.geoPoints.size() <= 50000 && gpL.geoPoints.size() >= 25000 &&
                          std::fabs(gpL.geoPoints.front().lat - 50.0) < 1e-9 && gpL.geoPoints.back().lat > 50.59 &&
                          SheetContains(gpL, L"GPX_Summary", L"60000 points") && gpL.sheets[0].rows.size() <= 20002;
            tc.Record(longOk, L"DocsOffice.Gpx.LongTrackThinnedNotCutOnTheMap",
                      loaded ? L"kept=" + std::to_wstring(gpL.geoPoints.size()) + L" lastLat=" + std::to_wstring(gpL.geoPoints.back().lat)
                             : std::wstring(L"not read"));
        }

        // KML: folder path, CDATA description without markup, tolerant coordinate tuples, Polygon rings,
        // gx:Track samples; every vertex on the map
        std::wstring kmlA = tmp.WriteText(L"survey.kml",
            "<kml xmlns=\"http://www.opengis.net/kml/2.2\" xmlns:gx=\"http://www.google.com/kml/ext/2.2\"><Document><name>Survey</name>\n"
            " <Folder><name>Rivers</name>\n"
            "  <Placemark><name>Vistula</name><description><![CDATA[<b>Longest</b> river]]></description>\n"
            "   <LineString><coordinates>21.0,52.2,80 21.1, 52.3 ,81\n   21.2,52.4</coordinates></LineString></Placemark>\n"
            " </Folder>\n"
            " <Placemark><name>Lake</name><Polygon><outerBoundaryIs><LinearRing><coordinates>19,50 19.1,50 19.1,50.1 19,50</coordinates></LinearRing></outerBoundaryIs></Polygon></Placemark>\n"
            " <Placemark><name>Run</name><gx:Track><when>2026-01-01T00:00:00Z</when><gx:coord>18.5 49.5 300</gx:coord><gx:coord>18.6 49.6 310</gx:coord></gx:Track></Placemark>\n"
            "</Document></kml>\n");
        std::wstring kmlNone = tmp.WriteText(L"empty.kml", "<kml><Document><name>Nothing here</name></Document></kml>");
        ParsedOfficeDocument kmA;
        bool kmOk = SpreadsheetDocViewer::InspectOfficeFile(kmlA, kmA) && kmA.valid &&
                    kmA.geoPoints.size() == 9 &&
                    kmA.sheets[0].rows.size() == 4 &&
                    kmA.sheets[0].rows[1][2] == L"Survey / Rivers" && kmA.sheets[0].rows[1][4] == L"3" &&
                    kmA.sheets[0].rows[1][6] == L"Longest river" &&
                    kmA.sheets[0].rows[2][3] == L"Polygon" && kmA.sheets[0].rows[2][4] == L"4" &&
                    SheetContains(kmA, L"KML_Summary", L"Geometry: gx:Track") &&
                    InspectFails(kmlNone);
        tc.Record(kmOk, L"DocsOffice.Kml.PlacemarksFoldersAndAllVertices",
                  L"points=" + std::to_wstring(kmA.geoPoints.size()));

        // ExtendedData attributes (Data / value and SchemaData / SimpleData) and TimeStamp as columns; a file of only
        // a NetworkLink still opens and lists it
        const char* kmlAttrs =
            "<?xml version=\"1.0\"?><kml xmlns=\"http://www.opengis.net/kml/2.2\"><Document><name>Survey</name>"
            "<Placemark><name>Well 7</name><TimeStamp><when>2024-05-06T07:08:09Z</when></TimeStamp>"
            "<ExtendedData><Data name=\"depth_m\"><value>42.5</value></Data>"
            "<SchemaData schemaUrl=\"#s\"><SimpleData name=\"operator\">Hydro North</SimpleData></SchemaData></ExtendedData>"
            "<Point><coordinates>14.42,50.08,0</coordinates></Point></Placemark></Document></kml>";
        const char* kmlLinkOnly =
            "<?xml version=\"1.0\"?><kml xmlns=\"http://www.opengis.net/kml/2.2\"><Document><NetworkLink><name>Live feed</name>"
            "<Link><href>https://example.com/feed.kml</href></Link></NetworkLink></Document></kml>";
        std::wstring kAttr = tmp.Write(L"survey_attrs.kml", std::vector<uint8_t>(kmlAttrs, kmlAttrs + std::strlen(kmlAttrs)));
        std::wstring kLink = tmp.Write(L"link_only.kml", std::vector<uint8_t>(kmlLinkOnly, kmlLinkOnly + std::strlen(kmlLinkOnly)));
        ParsedOfficeDocument kmAttr, kmLink;
        const bool okAttr = SpreadsheetDocViewer::InspectOfficeFile(kAttr, kmAttr) && kmAttr.valid &&
                            SheetContains(kmAttr, L"Placemarks", L"depth_m") && SheetContains(kmAttr, L"Placemarks", L"42.5") &&
                            SheetContains(kmAttr, L"Placemarks", L"Hydro North") && SheetContains(kmAttr, L"Placemarks", L"2024-05-06T07:08:09Z");
        const bool okLink = SpreadsheetDocViewer::InspectOfficeFile(kLink, kmLink) && kmLink.valid &&
                            SheetContains(kmLink, L"Placemarks", L"NetworkLink") && SheetContains(kmLink, L"Placemarks", L"feed.kml");
        tc.Record(okAttr && okLink, L"DocsOffice.Kml.ExtendedDataTimeAndNetworkLinks",
                  L"attrs=" + std::to_wstring(okAttr) + L" link=" + std::to_wstring(okLink));

        // TCX: laps with totals, extension speed / power, indoor trackpoints without position stay off the map
        std::wstring tcxA = tmp.WriteText(L"ride.tcx",
            "<TrainingCenterDatabase xmlns:ns3=\"http://www.garmin.com/xmlschemas/ActivityExtension/v2\"><Activities><Activity Sport=\"Biking\"><Id>2026-01-01T07:00:00Z</Id>\n"
            "<Lap StartTime=\"2026-01-01T07:00:00Z\"><TotalTimeSeconds>600</TotalTimeSeconds><DistanceMeters>5000</DistanceMeters><Calories>150</Calories>"
            "<AverageHeartRateBpm><Value>131</Value></AverageHeartRateBpm><Track>\n"
            "<Trackpoint><Time>2026-01-01T07:00:00Z</Time><Position><LatitudeDegrees>45.0</LatitudeDegrees><LongitudeDegrees>7.0</LongitudeDegrees></Position>"
            "<AltitudeMeters>240</AltitudeMeters><HeartRateBpm><Value>120</Value></HeartRateBpm><Cadence>85</Cadence>"
            "<Extensions><ns3:TPX><ns3:Speed>8.5</ns3:Speed><ns3:Watts>210</ns3:Watts></ns3:TPX></Extensions></Trackpoint>\n"
            "<Trackpoint><Time>2026-01-01T07:00:05Z</Time><HeartRateBpm><Value>122</Value></HeartRateBpm></Trackpoint>\n"
            "<Trackpoint><Time>2026-01-01T07:00:10Z</Time><Position><LatitudeDegrees>45.001</LatitudeDegrees><LongitudeDegrees>7.001</LongitudeDegrees></Position></Trackpoint>\n"
            "</Track></Lap></Activity></Activities></TrainingCenterDatabase>\n");
        std::wstring tcxNone = tmp.WriteText(L"none.tcx", "<TrainingCenterDatabase><Activities></Activities></TrainingCenterDatabase>");
        ParsedOfficeDocument tcA;
        bool tcOk = SpreadsheetDocViewer::InspectOfficeFile(tcxA, tcA) && tcA.valid &&
                    tcA.geoPoints.size() == 2 && tcA.sheets[0].rows.size() == 4 &&
                    SheetContains(tcA, L"TCX_Trackpoints", L"8.5") && SheetContains(tcA, L"TCX_Trackpoints", L"210") &&
                    SheetContains(tcA, L"TCX_Trackpoints", L"Biking 2026-01-01T07:00:00Z") &&
                    SheetContains(tcA, L"TCX_Laps", L"131") && SheetContains(tcA, L"TCX_Laps", L"5000") &&
                    InspectFails(tcxNone);
        tc.Record(tcOk, L"DocsOffice.Tcx.LapsTrackpointsExtensions",
                  L"points=" + std::to_wstring(tcA.geoPoints.size()));

        // iCalendar: folded lines joined, TEXT escapes removed, quoted parameter values, TZID / all-day dates,
        // VALARM properties kept out of the event, VTODO rows
        std::wstring icsA = tmp.WriteText(L"team.ics",
            "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//Test//EN\r\nX-WR-CALNAME:Team\\, Ops\r\n"
            "BEGIN:VTIMEZONE\r\nTZID:Europe/Warsaw\r\nBEGIN:STANDARD\r\nDTSTART:19701025T030000\r\nEND:STANDARD\r\nEND:VTIMEZONE\r\n"
            "BEGIN:VEVENT\r\nSUMMARY:Quarterly review: budget\\, staffing\\; risks\r\n"
            "DTSTART;TZID=Europe/Warsaw:20261201T090000\r\nDTEND;TZID=Europe/Warsaw:20261201T103000\r\n"
            "DESCRIPTION:Line one\\nLine two that is folded across the 75 octet boundar\r\n y of the content line\r\n"
            "ORGANIZER;CN=\"Kowalski, Jan\":mailto:jan@example.com\r\n"
            "ATTENDEE;CN=A:mailto:a@example.com\r\nATTENDEE;CN=B:mailto:b@example.com\r\n"
            "RRULE:FREQ=WEEKLY;BYDAY=MO\r\n"
            "BEGIN:VALARM\r\nACTION:DISPLAY\r\nDESCRIPTION:Alarm text\r\nEND:VALARM\r\n"
            "END:VEVENT\r\n"
            "BEGIN:VTODO\r\nSUMMARY:File report\r\nDUE;VALUE=DATE:20261205\r\nSTATUS:NEEDS-ACTION\r\nEND:VTODO\r\n"
            "END:VCALENDAR\r\n");
        std::wstring icsBad = tmp.WriteText(L"bad.ics", "BEGIN:VCARD\r\nFN:Not a calendar\r\nEND:VCARD\r\n");
        ParsedOfficeDocument icA;
        bool icOk = SpreadsheetDocViewer::InspectOfficeFile(icsA, icA) && icA.valid && icA.sheets[0].rows.size() == 3 &&
                    icA.sheets[0].rows[1][1] == L"Quarterly review: budget, staffing; risks" &&
                    icA.sheets[0].rows[1][2] == L"2026-12-01 09:00:00 (Europe/Warsaw)" &&
                    icA.sheets[0].rows[1][6] == L"FREQ=WEEKLY;BYDAY=MO" &&
                    icA.sheets[0].rows[1][7] == L"Kowalski, Jan <jan@example.com>" &&
                    icA.sheets[0].rows[1][8] == L"2" &&
                    icA.sheets[0].rows[1][9].find(L"boundary of the content line") != std::wstring::npos &&
                    icA.sheets[0].rows[1][9].find(L"Alarm") == std::wstring::npos &&
                    icA.sheets[0].rows[2][0] == L"To-do" && icA.sheets[0].rows[2][3] == L"2026-12-05" &&
                    SheetContains(icA, L"Calendar", L"Team, Ops") &&
                    InspectFails(icsBad);
        tc.Record(icOk, L"DocsOffice.ICalendar.UnfoldedEscapedComponents");

        // vCard: 2.1 quoted-printable with soft line breaks and CHARSET, structured N / ADR / ORG,
        // every TEL / EMAIL with its types, property groups, 3.0 escapes
        std::wstring vcfA = tmp.WriteText(L"contacts.vcf",
            "BEGIN:VCARD\r\nVERSION:2.1\r\nN;CHARSET=UTF-8;ENCODING=QUOTED-PRINTABLE:=C5=81ukasz;Jan;;Dr.;\r\n"
            "TEL;CELL:+48 600 100 200\r\nTEL;WORK;VOICE:+48 22 100 20 30\r\nEMAIL;INTERNET:jan@example.com\r\n"
            "ADR;HOME:;;ul. Prosta 1;Warszawa;;00-001;Polska\r\n"
            "NOTE;ENCODING=QUOTED-PRINTABLE:Pierwsza linia=0D=0A=\r\ndruga linia\r\nEND:VCARD\r\n"
            "BEGIN:VCARD\r\nVERSION:3.0\r\nFN:Anna Nowak\r\nORG:Acme Corp;R&D\r\nTEL;TYPE=HOME,VOICE:+1 555 0100\r\n"
            "item1.EMAIL;TYPE=INTERNET:anna@acme.example\r\nNOTE:Comma\\, semicolon\\; backslash\\\\ done\r\nEND:VCARD\r\n");
        ParsedOfficeDocument vcA;
        bool vcOk = SpreadsheetDocViewer::InspectOfficeFile(vcfA, vcA) && vcA.valid && vcA.sheets[0].rows.size() == 3 &&
                    vcA.sheets[0].rows[1][0] == L"Dr. Jan \u0141ukasz" &&
                    vcA.sheets[0].rows[1][3] == L"+48 600 100 200 (cell); +48 22 100 20 30 (work,voice)" &&
                    vcA.sheets[0].rows[1][5] == L"ul. Prosta 1, Warszawa, 00-001, Polska (home)" &&
                    vcA.sheets[0].rows[1][8].find(L"druga linia") != std::wstring::npos &&
                    vcA.sheets[0].rows[2][0] == L"Anna Nowak" && vcA.sheets[0].rows[2][1] == L"Acme Corp, R&D" &&
                    vcA.sheets[0].rows[2][3] == L"+1 555 0100 (home,voice)" &&
                    vcA.sheets[0].rows[2][4] == L"anna@acme.example (internet)" &&
                    vcA.sheets[0].rows[2][8] == L"Comma, semicolon; backslash\\ done";
        tc.Record(vcOk, L"DocsOffice.VCard.QuotedPrintableStructuredMultiValue");

        // Legacy 8-bit text (Windows-1250 / ANSI) is not shown as replacement characters; a UTF-8 character
        // cut off at the end of a truncated string does not switch the whole string to ANSI
        const char ansiPl[] = { 'Z', static_cast<char>(0xB3), 'o', 't', 'y', 0 }; // "Zloty" with l-stroke in cp1250
        std::wstring ansiW = PathUtils::Utf8ToWide(ansiPl);
        std::wstring cutW = PathUtils::Utf8ToWide(std::string_view("\xC5\x81\xC3\xB3" "d\xC5", 6)); // "Lod" + half of z-acute
        tc.Record(ansiW.size() == 5 && ansiW.find(L'\uFFFD') == std::wstring::npos && ansiW[0] == L'Z' &&
                  cutW == L"\u0141\u00f3d",
                  L"DocsOffice.Utf8ToWide.AnsiFallbackAndTruncatedTail");

        // SubRip: BOM, styling tags removed, cue without index, timing with position, durations, legacy ANSI text
        std::wstring srtA = tmp.WriteText(L"movie.srt",
            "\xEF\xBB\xBF" "1\r\n00:00:01,000 --> 00:00:03,500\r\n<i>Hello</i> {\\an8}there\r\nsecond line\r\n\r\n"
            "00:00:04,000 --> 00:00:05,250 X1:10 X2:20 Y1:5 Y2:9\r\n<font color=\"#ff0\">Yellow</font> &amp; done\r\n\r\n"
            "3\r\n00:00:05,000 --> 00:00:07,000\r\nOverlap\r\n");
        std::wstring srtAnsi = tmp.Write(L"legacy.srt",
            { '1', '\r', '\n', '0', '0', ':', '0', '0', ':', '0', '1', ',', '0', '0', '0', ' ', '-', '-', '>', ' ',
              '0', '0', ':', '0', '0', ':', '0', '2', ',', '0', '0', '0', '\r', '\n', 'Z', 0xB3, 'o', 't', 'y', '\r', '\n' });
        std::wstring srtBad = tmp.WriteText(L"bad.srt", "1\nnot a timing --> line\ntext\n");
        ParsedOfficeDocument sA, sAnsi;
        bool sOk = SpreadsheetDocViewer::InspectOfficeFile(srtA, sA) && sA.valid && sA.sheets[0].rows.size() == 4 &&
                   sA.sheets[0].rows[1][0] == L"1" && sA.sheets[0].rows[1][4] == L"Hello there / second line" &&
                   sA.sheets[0].rows[1][3] == L"2.500" &&
                   sA.sheets[0].rows[2][4] == L"Yellow & done" && sA.sheets[0].rows[2][2] == L"00:00:05.250" &&
                   SheetContains(sA, L"SRT_Summary", L"Cues starting before the previous one ends") &&
                   SpreadsheetDocViewer::InspectOfficeFile(srtAnsi, sAnsi) && sAnsi.valid &&
                   sAnsi.sheets[0].rows.size() == 2 && sAnsi.sheets[0].rows[1][4].find(L'\uFFFD') == std::wstring::npos &&
                   InspectFails(srtBad);
        tc.Record(sOk, L"DocsOffice.Srt.CuesTimingMarkupAndEncoding");

        // WebVTT: header text, NOTE / STYLE blocks skipped, cue ids, settings, short timestamps, voice spans
        std::wstring vttA = tmp.WriteText(L"talk.vtt",
            "WEBVTT - Conference talk\n\nNOTE This is a comment\nspanning lines\n\nSTYLE\n::cue { color: lime }\n\n"
            "intro\n00:01.000 --> 00:04.000 align:start line:0\n<v Roger Bingham>We are in New York City\n\n"
            "00:00:05.000 --> 00:00:06.500\n<c.loud>Two</c> lines <00:00:06.000>here\nend\n");
        std::wstring vttBad = tmp.WriteText(L"bad.vtt", "WEBVTTX\n\n00:01.000 --> 00:02.000\nnope\n");
        ParsedOfficeDocument vA;
        bool vOk = SpreadsheetDocViewer::InspectOfficeFile(vttA, vA) && vA.valid && vA.sheets[0].rows.size() == 3 &&
                   vA.sheets[0].rows[1][1] == L"intro" && vA.sheets[0].rows[1][2] == L"00:00:01.000" &&
                   vA.sheets[0].rows[1][5] == L"Roger Bingham" && vA.sheets[0].rows[1][6] == L"We are in New York City" &&
                   vA.sheets[0].rows[1][7] == L"align:start line:0" &&
                   vA.sheets[0].rows[2][6] == L"Two lines here / end" &&
                   SheetContains(vA, L"VTT_Summary", L"Conference talk") && SheetContains(vA, L"VTT_Summary", L"NOTE blocks") &&
                   InspectFails(vttBad);
        tc.Record(vOk, L"DocsOffice.WebVtt.BlocksCueIdsVoicesSettings");

        // SSA/ASS: columns follow the [Events] Format line (here reordered), Text keeps its commas,
        // override blocks removed, \N line breaks, Comment lines kept apart, style names listed
        std::wstring assA = tmp.WriteText(L"show.ass",
            "[Script Info]\nTitle: Pilot\nScriptType: v4.00+\nPlayResX: 1920\n\n"
            "[V4+ Styles]\nFormat: Name, Fontname, Fontsize\nStyle: Default,Arial,20\nStyle: Sign,Impact,28\n\n"
            "[Events]\nFormat: Layer, Start, End, Style, Actor, MarginL, MarginR, MarginV, Effect, Text\n"
            "Dialogue: 0,0:00:01.50,0:00:03.00,Default,Ann,0,0,0,,{\\i1}Wait,{\\i0} what?\\NNo way, really.\n"
            "Comment: 0,0:00:04.00,0:00:05.00,Sign,,0,0,0,,translator note\n");
        ParsedOfficeDocument aA;
        bool aOk = SpreadsheetDocViewer::InspectOfficeFile(assA, aA) && aA.valid && aA.sheets[0].rows.size() == 3 &&
                   aA.sheets[0].rows[1][0] == L"00:00:01.500" && aA.sheets[0].rows[1][3] == L"Ann" &&
                   aA.sheets[0].rows[1][4] == L"Wait, what? No way, really." &&
                   aA.sheets[0].rows[2][5] == L"Comment" &&
                   SheetContains(aA, L"Script_Info", L"Pilot") && SheetContains(aA, L"Script_Info", L"Default, Sign");
        tc.Record(aOk, L"DocsOffice.Ass.FormatLineOverridesComments");

        // BibTeX: nested braces, @string macros with # concatenation, unbraced numbers, parentheses entries,
        // @preamble / @comment skipped, LaTeX accents to Unicode, URLs kept verbatim, a broken entry skipped
        std::wstring bibA = tmp.WriteText(L"refs.bib",
            "% header comment\n@string{acm = \"ACM Press\"}\n@preamble{\"\\newcommand{\\noop}[1]{}\"}\n@comment{ignore me {nested} }\n"
            "@Article{knuth:tex,\n  title = {The {\\TeX}book and {DNA} models},\n"
            "  author = \"Donald E. Knuth and Leslie {\\L}amport and Zo{\\\"e} {\\.Z}{\\'o}{\\l}w\",\n"
            "  year = 1984,\n  month = feb,\n  journal = acm # \" Journal\",\n  url = {http://example.com/~knuth},\n  pages = {1--10},\n}\n"
            "@inproceedings(conf1, booktitle = \"Proc. of {X}\", year = \"2020\")\n"
            "@misc{broken, title = {unterminated\n");
        ParsedOfficeDocument bA;
        bool bOk = SpreadsheetDocViewer::InspectOfficeFile(bibA, bA) && bA.valid && bA.sheets[0].rows.size() == 3 &&
                   bA.sheets[0].rows[1][1] == L"knuth:tex" &&
                   bA.sheets[0].rows[1][2] == L"The TeXbook and DNA models" &&
                   bA.sheets[0].rows[1][3] == L"Donald E. Knuth; Leslie \u0141amport; Zo\u00eb \u017b\u00f3\u0142w" &&
                   bA.sheets[0].rows[1][4] == L"1984" && bA.sheets[0].rows[1][5] == L"ACM Press Journal" &&
                   bA.sheets[0].rows[1][9] == L"http://example.com/~knuth" &&
                   bA.sheets[0].rows[2][5] == L"Proc. of X" && bA.sheets[0].rows[2][4] == L"2020" &&
                   SheetContains(bA, L"BibTeX_Summary", L"Unreadable entries (skipped)");
        tc.Record(bOk, L"DocsOffice.BibTex.NestingMacrosAccents");

        // OSM: way geometry resolved through the node table, untagged vertices not listed, entities decoded,
        // relations with member counts, references to nodes outside the extract counted
        std::wstring osmA = tmp.WriteText(L"town.osm",
            "<?xml version=\"1.0\"?>\n<osm version=\"0.6\" generator=\"UnitTest\">\n"
            " <bounds minlat=\"50.0\" minlon=\"19.0\" maxlat=\"50.1\" maxlon=\"19.1\"/>\n"
            " <node id=\"1\" lat=\"50.01\" lon=\"19.01\"/>\n <node id=\"2\" lat=\"50.02\" lon=\"19.02\"/>\n"
            " <node id=\"3\" lat=\"50.03\" lon=\"19.03\"><tag k=\"amenity\" v=\"cafe\"/><tag k=\"name\" v=\"Kawiarnia &quot;Pod Lip\xC4\x85&quot;\"/></node>\n"
            " <way id=\"10\"><nd ref=\"1\"/><nd ref=\"2\"/><nd ref=\"3\"/><nd ref=\"99\"/><tag k=\"highway\" v=\"footway\"/></way>\n"
            " <relation id=\"100\"><member type=\"way\" ref=\"10\" role=\"outer\"/><member type=\"node\" ref=\"3\" role=\"\"/>"
            "<tag k=\"type\" v=\"route\"/><tag k=\"name\" v=\"Trail\"/></relation>\n</osm>\n");
        ParsedOfficeDocument oA;
        bool oOk = SpreadsheetDocViewer::InspectOfficeFile(osmA, oA) && oA.valid && oA.sheets[0].rows.size() == 4 &&
                   oA.sheets[0].rows[1][0] == L"node" && oA.sheets[0].rows[1][2] == L"Kawiarnia \"Pod Lip\u0105\"" &&
                   oA.sheets[0].rows[1][3] == L"amenity=cafe" &&
                   oA.sheets[0].rows[2][0] == L"way" && oA.sheets[0].rows[2][3] == L"highway=footway" &&
                   oA.sheets[0].rows[2][6] == L"4" &&
                   oA.sheets[0].rows[3][0] == L"relation" && oA.sheets[0].rows[3][2] == L"Trail" && oA.sheets[0].rows[3][6] == L"2" &&
                   oA.geoPoints.size() == 4 &&
                   SheetContains(oA, L"OSM_Summary", L"Way node references outside this file");
        tc.Record(oOk, L"DocsOffice.Osm.NodesWaysRelationsGeometry", L"points=" + std::to_wstring(oA.geoPoints.size()));

        // Playlists: PLS keys per entry, IPTV #EXTINF attributes kept out of the duration, HLS master variants,
        // free text rejected
        std::wstring plsA = tmp.WriteText(L"radio.pls",
            "[playlist]\r\nFile1=http://stream.example/live.mp3\r\nTitle1=Radio One\r\nLength1=-1\r\n"
            "File2=C:\\Music\\song.flac\r\nTitle2=Song, With Comma\r\nLength2=245\r\nNumberOfEntries=2\r\nVersion=2\r\n");
        std::wstring m3uA = tmp.WriteText(L"tv.m3u",
            "#EXTM3U\n#EXTINF:-1 tvg-id=\"one.pl\" tvg-name=\"Kanal, Jeden\" group-title=\"News\",Kanal 1 HD\nhttp://iptv.example/1.ts\n"
            "#EXTINF:180.5,Clip\nclips/clip.mp4\n");
        std::wstring hlsA = tmp.WriteText(L"master.m3u8",
            "#EXTM3U\n#EXT-X-VERSION:6\n#EXT-X-STREAM-INF:BANDWIDTH=1280000,RESOLUTION=1280x720,CODECS=\"avc1.4d401f,mp4a.40.2\"\nhd/index.m3u8\n"
            "#EXT-X-STREAM-INF:BANDWIDTH=640000,RESOLUTION=640x360\nsd/index.m3u8\n");
        std::wstring m3uBad = tmp.WriteText(L"notes.m3u", "Dear diary\nToday nothing happened\nThe end\n");
        ParsedOfficeDocument plA, muA, hlA;
        bool plOk = SpreadsheetDocViewer::InspectOfficeFile(plsA, plA) && plA.valid && plA.sheets[0].rows.size() == 3 &&
                    plA.sheets[0].rows[1][2] == L"Radio One" && plA.sheets[0].rows[1][1] == L"(stream)" &&
                    plA.sheets[0].rows[2][1] == L"4:05" && plA.sheets[0].rows[2][2] == L"Song, With Comma" &&
                    SpreadsheetDocViewer::InspectOfficeFile(m3uA, muA) && muA.valid && muA.sheets[0].rows.size() == 3 &&
                    muA.sheets[0].rows[1][2] == L"Kanal 1 HD" && muA.sheets[0].rows[1][1] == L"(stream)" &&
                    muA.sheets[0].rows[1][4].find(L"tvg-name=Kanal, Jeden") != std::wstring::npos &&
                    muA.sheets[0].rows[2][1] == L"3:01" &&
                    SpreadsheetDocViewer::InspectOfficeFile(hlsA, hlA) && hlA.valid && hlA.sheets[0].rows.size() == 3 &&
                    hlA.sheets[0].rows[1][1] == L"1280000" && hlA.sheets[0].rows[1][2] == L"1280x720" &&
                    hlA.sheets[0].rows[1][3] == L"avc1.4d401f,mp4a.40.2" &&
                    InspectFails(m3uBad);
        tc.Record(plOk, L"DocsOffice.Playlists.PlsM3uIptvHlsMaster");

        // CUE: disc fields kept apart from tracks, lengths from consecutive INDEX 01 positions, pregaps
        std::wstring cueA = tmp.WriteText(L"album.cue",
            "REM GENRE Rock\nREM DATE 1999\nPERFORMER \"The Band\"\nTITLE \"Album\"\nFILE \"album.wav\" WAVE\n"
            "  TRACK 01 AUDIO\n    TITLE \"Intro\"\n    INDEX 01 00:00:00\n"
            "  TRACK 02 AUDIO\n    TITLE \"Song\"\n    PERFORMER \"Guest\"\n    ISRC USRC17607839\n    INDEX 00 03:10:00\n    INDEX 01 03:12:00\n"
            "  TRACK 03 AUDIO\n    TITLE \"Outro\"\n    INDEX 01 07:00:30\n");
        ParsedOfficeDocument cuA;
        bool cuOk = SpreadsheetDocViewer::InspectOfficeFile(cueA, cuA) && cuA.valid && cuA.sheets[0].rows.size() == 4 &&
                    cuA.sheets[0].rows[1][2] == L"Intro" && cuA.sheets[0].rows[1][3] == L"The Band" &&
                    cuA.sheets[0].rows[1][5] == L"03:10:00" &&
                    cuA.sheets[0].rows[2][3] == L"Guest" && cuA.sheets[0].rows[2][6] == L"00:02:00" &&
                    cuA.sheets[0].rows[2][5] == L"03:48:30" && cuA.sheets[0].rows[2][8] == L"USRC17607839" &&
                    SheetContains(cuA, L"CUE_Disc", L"Album") && SheetContains(cuA, L"CUE_Disc", L"REM GENRE");
        tc.Record(cuOk, L"DocsOffice.Cue.DiscFieldsLengthsPregaps");

        // NMEA: checksums verified, GGA + RMC of one epoch merged (speed no longer lands in the altitude column),
        // void fixes skipped, any talker (GN, GL) accepted
        std::wstring nmA = tmp.WriteText(L"drive.nmea", "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47\r\n$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A\r\n$GPGGA,123520,4807.100,N,01131.100,E,1,08,0.9,546.0,M,46.9,M,,*00\r\n$GNGGA,123521,4807.200,N,01131.200,E,1,09,0.8,547.5,M,46.9,M,,*5A\r\n$GPRMC,123522,V,,,,,,,230394,,*3B\r\n$GLGLL,4807.300,N,01131.300,E,123523,A*3B\r\n");
        ParsedOfficeDocument nmDoc;
        bool nmOk = SpreadsheetDocViewer::InspectOfficeFile(nmA, nmDoc) && nmDoc.valid && nmDoc.sheets[0].rows.size() == 4 &&
                    nmDoc.sheets[0].rows[1][1] == L"12:35:19" && nmDoc.sheets[0].rows[1][2] == L"1994-03-23" &&
                    nmDoc.sheets[0].rows[1][3] == L"48.117300" && nmDoc.sheets[0].rows[1][4] == L"11.516667" &&
                    nmDoc.sheets[0].rows[1][5] == L"545.4" && nmDoc.sheets[0].rows[1][6] == L"41.5" &&
                    nmDoc.sheets[0].rows[1][9] == L"08" &&
                    nmDoc.geoPoints.size() == 3 && std::fabs(nmDoc.geoPoints[0].elevM - 545.4f) < 0.01f &&
                    SheetContains(nmDoc, L"NMEA_Summary", L"Bad checksums (skipped)") &&
                    SheetContains(nmDoc, L"NMEA_Summary", L"Sentences without a fix");
        tc.Record(nmOk, L"DocsOffice.Nmea.ChecksumsMergedFixesTalkers");

        // IGC: header records, fixed-column B records with validity and pressure altitude, malformed records skipped
        std::wstring igcA = tmp.WriteText(L"flight.igc",
            "AXXXABC Logger\r\nHFDTE160721\r\nHFPLTPILOTINCHARGE:Jan Kowalski\r\nHFGTYGLIDERTYPE:ASK 21\r\n"
            "B1101355206343N00006198WA0058700558\r\nB1101455206259N00006295WA0059300561\r\n"
            "B1101555206300N00006300WV0059900000\r\nBgarbage\r\n");
        ParsedOfficeDocument igDoc;
        bool igOk = SpreadsheetDocViewer::InspectOfficeFile(igcA, igDoc) && igDoc.valid && igDoc.sheets[0].rows.size() == 4 &&
                    igDoc.sheets[0].rows[1][1] == L"52.105717" && igDoc.sheets[0].rows[1][2] == L"-0.103300" &&
                    igDoc.sheets[0].rows[1][3] == L"558" && igDoc.sheets[0].rows[1][5] == L"587" &&
                    igDoc.sheets[0].rows[3][6] == L"2D / invalid" &&
                    igDoc.geoPoints.size() == 2 &&
                    SheetContains(igDoc, L"IGC_Flight", L"Jan Kowalski") && SheetContains(igDoc, L"IGC_Flight", L"ASK 21") &&
                    SheetContains(igDoc, L"IGC_Flight", L"3 (1 not 3D-valid)") &&
                    SheetContains(igDoc, L"IGC_Flight", L"Malformed B records (skipped)");
        tc.Record(igOk, L"DocsOffice.Igc.HeadersFixValidityPressureAltitude");

        // EPUB: package found through container.xml, chapters in spine order (not ZIP order), %20 and ../ in hrefs,
        // HTML entities, containers descended into, inline markup removed
        auto bytesOf = [](std::string_view t) { return std::vector<uint8_t>(t.begin(), t.end()); };
        std::wstring epubA = tmp.Write(L"order.epub", MakeZipStoreArchive({
            { "mimetype", bytesOf("application/epub+zip") },
            { "META-INF/container.xml", bytesOf("<container><rootfiles><rootfile full-path=\"OPS/package.opf\" media-type=\"application/oebps-package+xml\"/></rootfiles></container>") },
            { "OPS/package.opf", bytesOf("<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\"><metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
                                         "<dc:title>Test &amp; Book</dc:title><dc:creator>Ann Author</dc:creator><dc:creator>Bob Writer</dc:creator><dc:language>pl</dc:language>"
                                         "</metadata><manifest><item id=\"c1\" href=\"text/chapter%201.xhtml\" media-type=\"application/xhtml+xml\"/>"
                                         "<item id=\"c2\" href=\"text/../text/chapter2.xhtml\" media-type=\"application/xhtml+xml\"/></manifest>"
                                         "<spine><itemref idref=\"c2\"/><itemref idref=\"c1\"/></spine></package>") },
            { "OPS/text/chapter 1.xhtml", bytesOf("<html><body><h1>One</h1><p>First&nbsp;chapter &mdash; text</p></body></html>") },
            { "OPS/text/chapter2.xhtml", bytesOf("<html><body><h2>Two</h2><blockquote><p>Quoted</p><p>lines</p></blockquote><ul><li>Item <b>bold</b></li></ul></body></html>") },
        }));
        ParsedOfficeDocument epA;
        auto paraIndex = [](const ParsedOfficeDocument& d, std::wstring_view text) -> int {
            for (size_t i = 0; i < d.paragraphs.size(); ++i) if (d.paragraphs[i].text == text) return static_cast<int>(i);
            return -1;
        };
        bool epOk = SpreadsheetDocViewer::InspectOfficeFile(epubA, epA) && epA.valid &&
                    paraIndex(epA, L"Test & Book") == 0 &&
                    paraIndex(epA, L"Autor / Author: Ann Author, Bob Writer") == 1 &&
                    paraIndex(epA, L"Two") >= 0 && paraIndex(epA, L"One") > paraIndex(epA, L"Two") &&
                    paraIndex(epA, L"Quoted") >= 0 && paraIndex(epA, L"lines") == paraIndex(epA, L"Quoted") + 1 &&
                    paraIndex(epA, L"Item bold") >= 0 &&
                    paraIndex(epA, L"First\u00a0chapter \u2014 text") > paraIndex(epA, L"One");
        tc.Record(epOk, L"DocsOffice.Epub.SpineOrderContainerEntities");

        // FB2: declared windows-1251 encoding, poems verse by verse, subtitles, notes body after the main text
        std::string fb2Text = "<?xml version=\"1.0\" encoding=\"windows-1251\"?><FictionBook><description><title-info><book-title>"
                              "\xCF\xF0\xE8\xE2\xE5\xF2" "</book-title><genre>sf</genre><author><first-name>A</first-name><last-name>B</last-name></author>"
                              "</title-info></description><body><section><title><p>T1</p></title><poem><stanza><v>Line one</v><v>Line two</v></stanza></poem>"
                              "<subtitle>Sub</subtitle><p>Para</p></section></body><body name=\"notes\"><section><p>Note 1</p></section></body></FictionBook>";
        std::wstring fb2A = tmp.Write(L"cp1251.fb2", std::vector<uint8_t>(fb2Text.begin(), fb2Text.end()));
        ParsedOfficeDocument fbA;
        bool fbOk = SpreadsheetDocViewer::InspectOfficeFile(fb2A, fbA) && fbA.valid &&
                    paraIndex(fbA, L"\u041f\u0440\u0438\u0432\u0435\u0442") == 0 &&
                    paraIndex(fbA, L"Autor / Author: A B") == 1 &&
                    paraIndex(fbA, L"Line one") >= 0 && paraIndex(fbA, L"Line two") == paraIndex(fbA, L"Line one") + 1 &&
                    paraIndex(fbA, L"Sub") > paraIndex(fbA, L"Line two") &&
                    paraIndex(fbA, L"notes") > paraIndex(fbA, L"Para") && paraIndex(fbA, L"Note 1") > paraIndex(fbA, L"notes");
        tc.Record(fbOk, L"DocsOffice.Fb2.DeclaredEncodingPoemsNotes");

        // ARFF: case-insensitive keywords, quoted names / values with commas, sparse rows, missing values
        std::wstring arffA = tmp.WriteText(L"weather.arff",
            "% comment\n@RELATION 'weather data'\n@Attribute 'outlook type' {sunny,overcast,rainy}\n@ATTRIBUTE temp NUMERIC\n"
            "@attribute note STRING\n@data\nsunny,85,'hot, dry'\n{1 70, 2 \"mild\"}\n?,?,?\n");
        std::wstring arffBad = tmp.WriteText(L"bad.arff", "@relation x\nthis is not a header line\n@data\n1\n");
        ParsedOfficeDocument arA;
        bool arOk = SpreadsheetDocViewer::InspectOfficeFile(arffA, arA) && arA.valid && arA.sheets[0].rows.size() == 4 &&
                    arA.sheets[0].rows[0][0] == L"outlook type" &&
                    arA.sheets[0].rows[1][2] == L"hot, dry" &&
                    arA.sheets[0].rows[2][0] == L"0" && arA.sheets[0].rows[2][1] == L"70" && arA.sheets[0].rows[2][2] == L"mild" &&
                    SheetContains(arA, L"ARFF_Attributes", L"weather data") &&
                    SheetContains(arA, L"ARFF_Attributes", L"{sunny,overcast,rainy}") &&
                    SheetContains(arA, L"ARFF_Attributes", L"3 (1 sparse)") &&
                    InspectFails(arffBad);
        tc.Record(arOk, L"DocsOffice.Arff.QuotedSparseTypes");

        // RIS: named type codes, all authors, year from a full date, pages, DOI, keywords, a record without ER
        std::wstring risA = tmp.WriteText(L"refs.ris",
            "TY  - JOUR\r\nTI  - Deep Learning\r\nAU  - LeCun, Yann\r\nAU  - Bengio, Yoshua\r\nA2  - Hinton, Geoffrey\r\n"
            "DA  - 2015/05/28/\r\nJO  - Nature\r\nVL  - 521\r\nIS  - 7553\r\nSP  - 436\r\nEP  - 444\r\nDO  - 10.1038/nature14539\r\n"
            "KW  - neural networks\r\nKW  - representation learning\r\nER  - \r\n"
            "TY  - CHAP\r\nT1  - A Chapter\r\nPY  - 1999\r\n");
        ParsedOfficeDocument riA;
        bool riOk = SpreadsheetDocViewer::InspectOfficeFile(risA, riA) && riA.valid && riA.sheets[0].rows.size() == 3 &&
                    riA.sheets[0].rows[1][0] == L"Journal article (JOUR)" &&
                    riA.sheets[0].rows[1][2] == L"LeCun, Yann; Bengio, Yoshua; Hinton, Geoffrey" &&
                    riA.sheets[0].rows[1][3] == L"2015" && riA.sheets[0].rows[1][7] == L"436-444" &&
                    riA.sheets[0].rows[1][9] == L"10.1038/nature14539" &&
                    riA.sheets[0].rows[1][10] == L"neural networks; representation learning" &&
                    riA.sheets[0].rows[2][0] == L"Book chapter (CHAP)" && riA.sheets[0].rows[2][3] == L"1999";
        tc.Record(riOk, L"DocsOffice.Ris.TypesAuthorsDatesPages");

        // Matrix Market: complex hermitian coordinates (conjugate mirror in the dense view), symmetric arrays
        // stored as the lower triangle in column-major order, out-of-range entries skipped
        std::wstring mtxA = tmp.WriteText(L"herm.mtx",
            "%%MatrixMarket matrix coordinate complex hermitian\n% comment\n3 3 4\n1 1 2.0 0.0\n2 1 1.5 -0.5\n3 3 4 0\n9 9 1 1\n");
        std::wstring mtxB = tmp.WriteText(L"sym.mtx", "%%MatrixMarket matrix array real symmetric\n3 3\n1\n2\n3\n4\n5\n6\n");
        ParsedOfficeDocument mxA, mxB;
        bool mxOk = SpreadsheetDocViewer::InspectOfficeFile(mtxA, mxA) && mxA.valid && mxA.sheets.size() == 3 &&
                    mxA.sheets[0].rows.size() == 4 && mxA.sheets[0].rows[2][3] == L"1.5 - 0.5i" &&
                    mxA.sheets[1].name == L"Matrix_Dense" && mxA.sheets[1].rows[1][2] == L"1.5 + 0.5i" &&
                    SheetContains(mxA, L"Matrix_Info", L"Malformed / out-of-range lines (skipped)") &&
                    SpreadsheetDocViewer::InspectOfficeFile(mtxB, mxB) && mxB.valid &&
                    mxB.sheets[0].rows.size() == 7 && mxB.sheets[0].rows[4][1] == L"2" && mxB.sheets[0].rows[4][2] == L"2" &&
                    mxB.sheets[1].rows[1][3] == L"3" && mxB.sheets[1].rows[2][3] == L"5" && mxB.sheets[1].rows[3][3] == L"6";
        tc.Record(mxOk, L"DocsOffice.MatrixMarket.ComplexHermitianSymmetricArray");

        // Audio properties: WAVE_FORMAT_EXTENSIBLE + LIST/INFO + duration from the data chunk; FLAC metadata blocks
        // with STREAMINFO duration and Vorbis comments; AIFF COMM with its 80-bit sample rate
        {
            auto le16 = [](std::vector<uint8_t>& b, uint16_t v) { b.push_back(v & 0xFF); b.push_back(v >> 8); };
            auto le32 = [](std::vector<uint8_t>& b, uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back((v >> (8 * i)) & 0xFF); };
            auto be16 = [](std::vector<uint8_t>& b, uint16_t v) { b.push_back(v >> 8); b.push_back(v & 0xFF); };
            auto be32 = [](std::vector<uint8_t>& b, uint32_t v) { for (int i = 3; i >= 0; --i) b.push_back((v >> (8 * i)) & 0xFF); };
            auto str = [](std::vector<uint8_t>& b, std::string_view t) { b.insert(b.end(), t.begin(), t.end()); };

            std::vector<uint8_t> wav;
            str(wav, "RIFF"); le32(wav, 0); str(wav, "WAVE");
            str(wav, "fmt "); le32(wav, 40);
            le16(wav, 0xFFFE); le16(wav, 2); le32(wav, 48000); le32(wav, 288000); le16(wav, 6); le16(wav, 24);
            le16(wav, 22); le16(wav, 24); le32(wav, 3); le16(wav, 1);
            for (int i = 0; i < 14; ++i) wav.push_back(0);
            str(wav, "LIST"); le32(wav, 4 + 8 + 6 + 8 + 4); str(wav, "INFO");
            str(wav, "INAM"); le32(wav, 6); str(wav, "Hello"); wav.push_back(0);
            str(wav, "IART"); le32(wav, 4); str(wav, "Band");
            str(wav, "data"); le32(wav, 288000); for (int i = 0; i < 12; ++i) wav.push_back(0);
            std::wstring wavA = tmp.Write(L"tone.wav", wav);

            std::vector<uint8_t> flac;
            str(flac, "fLaC");
            flac.push_back(0x00); flac.push_back(0); flac.push_back(0); flac.push_back(34);
            be16(flac, 4096); be16(flac, 4096); for (int i = 0; i < 6; ++i) flac.push_back(0);
            const uint8_t si[8] = { 0x0A, 0xC4, 0x42, 0xF0, 0x00, 0x01, 0x58, 0x88 };
            flac.insert(flac.end(), si, si + 8);
            for (int i = 0; i < 16; ++i) flac.push_back(0);
            std::vector<uint8_t> vc;
            le32(vc, 3); str(vc, "ref"); le32(vc, 2); le32(vc, 10); str(vc, "TITLE=Song"); le32(vc, 9); str(vc, "artist=Me");
            flac.push_back(0x84); flac.push_back(0); flac.push_back(0); flac.push_back(static_cast<uint8_t>(vc.size()));
            flac.insert(flac.end(), vc.begin(), vc.end());
            std::wstring flacA = tmp.Write(L"song.flac", flac);

            std::vector<uint8_t> aiff;
            str(aiff, "FORM"); be32(aiff, 0); str(aiff, "AIFF");
            str(aiff, "COMM"); be32(aiff, 18); be16(aiff, 1); be32(aiff, 22050); be16(aiff, 16);
            const uint8_t rate[10] = { 0x40, 0x0E, 0xAC, 0x44, 0, 0, 0, 0, 0, 0 };
            aiff.insert(aiff.end(), rate, rate + 10);
            str(aiff, "NAME"); be32(aiff, 4); str(aiff, "Test");
            std::wstring aiffA = tmp.Write(L"clip.aiff", aiff);

            ParsedOfficeDocument wA, fA, aA;
            bool auOk = SpreadsheetDocViewer::InspectOfficeFile(wavA, wA) && wA.valid &&
                        SheetContains(wA, L"Audio_Properties", L"PCM integer (WAVE_FORMAT_EXTENSIBLE)") &&
                        SheetContains(wA, L"Audio_Properties", L"0:01.000") && SheetContains(wA, L"Audio_Properties", L"Hello") &&
                        SheetContains(wA, L"Audio_Properties", L"Band") && SheetContains(wA, L"Audio_Properties", L"48000 Hz") &&
                        SpreadsheetDocViewer::InspectOfficeFile(flacA, fA) && fA.valid &&
                        SheetContains(fA, L"Audio_Properties", L"44100 Hz") && SheetContains(fA, L"Audio_Properties", L"0:02.000") &&
                        SheetContains(fA, L"Audio_Properties", L"Tag ARTIST") && SheetContains(fA, L"Audio_Properties", L"Song") &&
                        SpreadsheetDocViewer::InspectOfficeFile(aiffA, aA) && aA.valid &&
                        SheetContains(aA, L"Audio_Properties", L"44100 Hz") && SheetContains(aA, L"Audio_Properties", L"0:00.500") &&
                        SheetContains(aA, L"Audio_Properties", L"Test");
            tc.Record(auOk, L"DocsOffice.Audio.WavExtensibleFlacTagsAiffComm");
        }

        // A WAV larger than the 32 MB a reader is handed, its LIST INFO tags after the data chunk (as many editors
        // write them): the tags are read from the file, the duration comes from the data chunk's size, and the title
        // does not claim only the start was read
        {
            const uint32_t dataLen = 33u * 1024 * 1024;
            const std::string title = "Long Take";
            const uint32_t infoLen = 4 + 8 + static_cast<uint32_t>(title.size() + 1 + 1); // "INFO" + INAM (padded to even)
            std::vector<uint8_t> wav;
            auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) wav.push_back(static_cast<uint8_t>(v >> (8 * i))); };
            auto u16 = [&](uint16_t v) { wav.push_back(static_cast<uint8_t>(v)); wav.push_back(static_cast<uint8_t>(v >> 8)); };
            wav.insert(wav.end(), { 'R', 'I', 'F', 'F' });
            u32(4 + (8 + 16) + (8 + dataLen) + (8 + infoLen));
            wav.insert(wav.end(), { 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ' });
            u32(16); u16(1); u16(2); u32(44100); u32(44100 * 4); u16(4); u16(16);
            wav.insert(wav.end(), { 'd', 'a', 't', 'a' });
            u32(dataLen);
            wav.resize(wav.size() + dataLen, 0);
            wav.insert(wav.end(), { 'L', 'I', 'S', 'T' });
            u32(infoLen);
            wav.insert(wav.end(), { 'I', 'N', 'F', 'O', 'I', 'N', 'A', 'M' });
            u32(static_cast<uint32_t>(title.size() + 1));
            wav.insert(wav.end(), title.begin(), title.end());
            wav.push_back(0);
            wav.push_back(0); // pad byte
            std::wstring pWav = tmp.Write(L"long_take.wav", wav);
            wav.clear();
            wav.shrink_to_fit();
            ParsedOfficeDocument dWav;
            bool wavOk = SpreadsheetDocViewer::InspectOfficeFile(pWav, dWav) && dWav.valid &&
                         SheetContains(dWav, L"Audio_Properties", L"Long Take") &&
                         SheetContains(dWav, L"Audio_Properties", L"3:16.162") && // 34603008 B at 176400 B/s
                         dWav.formatTitle.find(L"only the first") == std::wstring::npos;
            DeleteFileW(pWav.c_str());
            tc.Record(wavOk, L"DocsOffice.Audio.Over32MbWavTagsAfterTheData", dWav.formatTitle);
        }

        // EDF: record duration -> sampling rate, EDF+ detection, first data record in physical units
        {
            auto pad = [](std::string v, size_t width) { v.resize(width, ' '); return v; };
            std::string hdr = pad("0", 8) + pad("X M 01-JAN-1990 Pat", 80) + pad("Startdate 01-JAN-2026 Lab", 80) +
                              pad("01.01.26", 8) + pad("10.00.00", 8) + pad("768", 8) + pad("EDF+C", 44) + pad("1", 8) +
                              pad("0.5", 8) + pad("2", 4);
            std::string sigHdr = pad("EEG Fp1", 16) + pad("Temp", 16) + pad("AgAgCl", 80) + pad("Thermistor", 80) +
                                 pad("uV", 8) + pad("degC", 8) + pad("-100", 8) + pad("30", 8) + pad("100", 8) + pad("40", 8) +
                                 pad("-32768", 8) + pad("0", 8) + pad("32767", 8) + pad("1000", 8) +
                                 pad("HP:0.1Hz", 80) + pad("", 80) + pad("4", 8) + pad("1", 8) + pad("", 32) + pad("", 32);
            std::vector<uint8_t> edf(hdr.begin(), hdr.end());
            edf.insert(edf.end(), sigHdr.begin(), sigHdr.end());
            const int16_t samples[5] = { -32768, 0, 32767, 16384, 500 }; // 4 EEG samples, then 1 temperature sample
            for (int16_t v : samples) { edf.push_back(static_cast<uint8_t>(v & 0xFF)); edf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF)); }
            std::wstring edfA = tmp.Write(L"eeg.edf", edf);
            ParsedOfficeDocument eA;
            bool edOk = SpreadsheetDocViewer::InspectOfficeFile(edfA, eA) && eA.valid && eA.sheets.size() == 2 &&
                        eA.formatTitle.find(L"Format+") != std::wstring::npos &&
                        SheetContains(eA, L"EDF_Biosignals", L"8 Hz") && SheetContains(eA, L"EDF_Biosignals", L"2 Hz") &&
                        SheetContains(eA, L"EDF_Biosignals", L"HP:0.1Hz") &&
                        eA.sheets[1].name == L"EDF_First_Record" && eA.sheets[1].rows.size() == 5 &&
                        eA.sheets[1].rows[1][1] == L"-100" && eA.sheets[1].rows[3][1] == L"100" &&
                        eA.sheets[1].rows[1][2] == L"35" && eA.sheets[1].rows[2][2].empty();
            tc.Record(edOk, L"DocsOffice.Edf.RatesEdfPlusPhysicalPreview");
        }

        // DBF: text in the code page of the language driver byte (0x64 = DOS 852), typed fields, deleted records
        {
            std::vector<uint8_t> dbf(32, 0);
            dbf[0] = 0x03; dbf[1] = 126; dbf[2] = 11; dbf[3] = 17;
            dbf[4] = 2;                                   // records
            const uint16_t hdrSize = 32 + 4 * 32 + 1, recSize = 1 + 10 + 8 + 8 + 1;
            dbf[8] = hdrSize & 0xFF; dbf[9] = hdrSize >> 8; dbf[10] = recSize & 0xFF; dbf[11] = recSize >> 8;
            dbf[29] = 0x64;                               // DOS code page 852
            auto field = [&](const char* name, char type, uint8_t len, uint8_t dec) {
                std::vector<uint8_t> f(32, 0);
                std::memcpy(f.data(), name, std::strlen(name));
                f[11] = static_cast<uint8_t>(type); f[16] = len; f[17] = dec;
                dbf.insert(dbf.end(), f.begin(), f.end());
            };
            field("NAME", 'C', 10, 0); field("BORN", 'D', 8, 0); field("AMOUNT", 'N', 8, 2); field("OK", 'L', 1, 0);
            dbf.push_back(0x0D);
            auto rec = [&](char del, std::string name, const char* date, const char* amount, char ok) {
                dbf.push_back(static_cast<uint8_t>(del));
                name.resize(10, ' ');
                dbf.insert(dbf.end(), name.begin(), name.end());
                dbf.insert(dbf.end(), date, date + 8);
                dbf.insert(dbf.end(), amount, amount + 8);
                dbf.push_back(static_cast<uint8_t>(ok));
            };
            rec(' ', "\x9D\xA2" "d\xAB", "20261117", "   12.50", 'T');
            rec('*', "gone", "20000101", "    0.00", 'F');
            dbf.push_back(0x1A);
            std::wstring dbfA = tmp.Write(L"cp852.dbf", dbf);
            ParsedOfficeDocument dA;
            bool dbOk = SpreadsheetDocViewer::InspectOfficeFile(dbfA, dA) && dA.valid && dA.sheets[0].rows.size() == 2 &&
                        dA.sheets[0].rows[1][0] == L"\u0141\u00f3d\u017a" && dA.sheets[0].rows[1][1] == L"2026-11-17" &&
                        dA.sheets[0].rows[1][2] == L"12.50" && dA.sheets[0].rows[1][3] == L"true" &&
                        SheetContains(dA, L"DBF_Header", L"2 (1 deleted)") && SheetContains(dA, L"DBF_Header", L"852");
            tc.Record(dbOk, L"DocsOffice.Dbf.CodePageTypedFieldsDeleted");
        }

        // CSV: Excel's "sep=" hint line names the delimiter (and is not a row); UTF-16 BE text; cp1250 bytes
        {
            std::wstring csvHint = tmp.WriteText(L"hint.csv", "sep=|\r\nname|city\r\nAnna|Krak\xF3w\r\n");
            std::vector<uint8_t> be = { 0xFE, 0xFF };
            for (wchar_t c : std::wstring(L"x,y\n1,2\n")) { be.push_back(static_cast<uint8_t>(c >> 8)); be.push_back(static_cast<uint8_t>(c & 0xFF)); }
            std::wstring csvBe = tmp.Write(L"utf16be.csv", be);
            ParsedOfficeDocument cA, cB;
            bool csvOk = SpreadsheetDocViewer::InspectOfficeFile(csvHint, cA) && cA.valid && cA.sheets[0].rows.size() == 2 &&
                         cA.formatTitle == L"CSV Table (Pipe |)" && cA.sheets[0].rows[0][1] == L"city" &&
                         cA.sheets[0].rows[1][1].size() == 6 && cA.sheets[0].rows[1][1].find(L'\uFFFD') == std::wstring::npos &&
                         SpreadsheetDocViewer::InspectOfficeFile(csvBe, cB) && cB.valid && cB.sheets[0].rows.size() == 2 &&
                         cB.sheets[0].rows[1][1] == L"2";
            tc.Record(csvOk, L"DocsOffice.Csv.SepHintUtf16BeAnsi");
        }

        std::wstring cbA = tmp.Write(L"a.cbor", BuildCborArray("turbine_1", 3600, "turbine_2", 3650));
        std::wstring cbB = tmp.Write(L"b.cbor", BuildCborArray("pump_west", 1450, "pump_east", 1500));
        std::wstring cbBad = tmp.WriteText(L"bad.cbor", "not valid cbor multi-root ascii");
        ParsedOfficeDocument cdA, cdB;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(cbA, cdA) &&
                  SpreadsheetDocViewer::InspectOfficeFile(cbB, cdB) &&
                  cdA.valid && cdB.valid &&
                  SheetContains(cdA, L"CBOR_Table", L"turbine_1") && SheetContains(cdA, L"CBOR_Table", L"3600") &&
                  SheetContains(cdB, L"CBOR_Table", L"pump_west") &&
                  HashParsedDoc(cdA) != HashParsedDoc(cdB) && InspectFails(cbBad),
            L"DocsOffice.Cbor.Rfc8949TreeAndTable");

        std::wstring mpA = tmp.Write(L"a.msgpack", BuildMsgPackArray("mic_left", -3.5, "mic_right", -1.25));
        std::wstring mpB = tmp.Write(L"b.msgpack", BuildMsgPackArray("sub_lfe", 6.0, "center_ch", 0.5));
        std::wstring mpBad = tmp.Write(L"bad.msgpack", { 0xC1, 0xFF, 0x00 }); // 0xC1 never-used opcode
        ParsedOfficeDocument mdA, mdB;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(mpA, mdA) &&
                  SpreadsheetDocViewer::InspectOfficeFile(mpB, mdB) &&
                  mdA.valid && mdB.valid &&
                  SheetContains(mdA, L"MsgPack_Table", L"mic_left") && SheetContains(mdA, L"MsgPack_Table", L"-3.5") &&
                  SheetContains(mdB, L"MsgPack_Table", L"sub_lfe") &&
                  HashParsedDoc(mdA) != HashParsedDoc(mdB) && InspectFails(mpBad),
            L"DocsOffice.MsgPack.BinaryMapArray");
    }

    // ------------------------------------------------------------------------
    // 7. Neural Net & Columnar Formats (.onnx, .pt, .tflite, .arrow, .orc, .h5)
    // ------------------------------------------------------------------------
    {
        std::wstring oxA = tmp.Write(L"net_a.onnx", BuildOnnxModel("ResNetBlock", "Conv", 0.125f, -0.5f));
        std::wstring oxB = tmp.Write(L"net_b.onnx", BuildOnnxModel("TransformerMHA", "MatMul", 1.75f, 2.25f));
        std::wstring oxBad = tmp.Write(L"bad.onnx", kGarbage);
        ParsedOfficeDocument odA, odB;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(oxA, odA) &&
                  SpreadsheetDocViewer::InspectOfficeFile(oxB, odB) &&
                  odA.valid && odB.valid &&
                  SheetContains(odA, L"ONNX_Graph_Nodes", L"Conv") &&
                  SheetContains(odA, L"ONNX_Model_And_Tensors", L"0.125") &&
                  SheetContains(odB, L"ONNX_Graph_Nodes", L"MatMul") &&
                  HashParsedDoc(odA) != HashParsedDoc(odB) && InspectFails(oxBad),
            L"DocsOffice.Onnx.ProtobufGraphAndWeights");

        std::wstring ptA = tmp.Write(L"ckpt_a.pt", BuildPyTorchCheckpoint("encoder.fc1.weight", 0.25f, 0.5f, 0.75f, 1.0f));
        std::wstring ptB = tmp.Write(L"ckpt_b.pt", BuildPyTorchCheckpoint("decoder.proj.bias", -2.0f, -4.0f, 6.0f, 8.0f));
        std::wstring ptBad = tmp.Write(L"bad.pt", kGarbage);
        ParsedOfficeDocument pdA, pdB;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(ptA, pdA) &&
                  SpreadsheetDocViewer::InspectOfficeFile(ptB, pdB) &&
                  pdA.valid && pdB.valid &&
                  SheetContains(pdA, L"PyTorch_StateDict", L"encoder.fc1.weight") &&
                  SheetContains(pdA, L"PyTorch_StateDict", L"0.25") &&
                  SheetContains(pdB, L"PyTorch_StateDict", L"decoder.proj.bias") &&
                  HashParsedDoc(pdA) != HashParsedDoc(pdB) && InspectFails(ptBad),
            L"DocsOffice.PyTorch.ZipPickleAndStorageWeights");

        std::wstring tfA = tmp.Write(L"mobilenet.tflite", BuildTfLiteModel("conv_stem/weights", 3, 0.5f));   // 3 = CONV_2D
        std::wstring tfB = tmp.Write(L"classifier.tflite", BuildTfLiteModel("dense_head/kernel", 9, 3.25f)); // 9 = FULLY_CONNECTED
        std::wstring tfBad = tmp.Write(L"bad.tflite", kGarbage);
        ParsedOfficeDocument tdA, tdB;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(tfA, tdA) &&
                  SpreadsheetDocViewer::InspectOfficeFile(tfB, tdB) &&
                  tdA.valid && tdB.valid &&
                  SheetContains(tdA, L"TFLite_Tensors", L"conv_stem/weights") &&
                  SheetContains(tdA, L"TFLite_Operators", L"CONV_2D") &&
                  SheetContains(tdB, L"TFLite_Operators", L"FULLY_CONNECTED") &&
                  HashParsedDoc(tdA) != HashParsedDoc(tdB) && InspectFails(tfBad),
            L"DocsOffice.TfLite.FlatBufferSubgraphAndOps");
        {
            // every built-in operator has its name (GELU sits behind the deprecated 127 placeholder), type 16 is UINT16,
            // quantization, the subgraph's inputs / outputs, signature names and metadata are shown
            std::wstring tq = tmp.Write(L"quant.tflite", BuildTfLiteQuantModel());
            ParsedOfficeDocument qd;
            const bool qOk = SpreadsheetDocViewer::InspectOfficeFile(tq, qd);
            const SpreadsheetSheet* ts = nullptr;
            const SpreadsheetSheet* os = nullptr;
            for (const auto& sh : qd.sheets) {
                if (sh.name == L"TFLite_Tensors") ts = &sh;
                if (sh.name == L"TFLite_Operators") os = &sh;
            }
            auto rowNamed = [](const SpreadsheetSheet* sh, size_t col, const std::wstring& v) -> const std::vector<std::wstring>* {
                if (!sh) return nullptr;
                for (const auto& r : sh->rows) if (r.size() > col && r[col] == v) return &r;
                return nullptr;
            };
            const auto* inRow = rowNamed(ts, 2, L"input");
            const auto* outRow = rowNamed(ts, 2, L"output");
            const auto* mdRow = rowNamed(ts, 2, L"min_runtime_version");
            const bool tensorsOk = inRow && outRow && mdRow && inRow->size() >= 8 && outRow->size() >= 8 &&
                                   (*inRow)[3] == L"INT8" && (*outRow)[3] == L"UINT16" &&
                                   (*inRow)[6].find(L"scale=0.5") != std::wstring::npos && (*inRow)[6].find(L"zero=-3") != std::wstring::npos &&
                                   (*inRow)[7] == L"input [serving_default:x]" && (*outRow)[7] == L"output [serving_default:y]" &&
                                   (*mdRow)[5] == L"1.14.0";
            const bool opsOk = rowNamed(os, 2, L"GELU") && rowNamed(os, 2, L"RESIZE_NEAREST_NEIGHBOR");
            tc.Record(qOk && tensorsOk && opsOk, L"DocsOffice.TfLite.AllOperatorNamesTypesQuantizationAndSignatures",
                      L"ok=" + std::to_wstring(qOk) + L" tensors=" + std::to_wstring(tensorsOk) + L" ops=" + std::to_wstring(opsOk) +
                      (inRow && inRow->size() >= 8 ? (L" in=" + (*inRow)[3] + L"|" + (*inRow)[6] + L"|" + (*inRow)[7]) : L""));
        }

        std::wstring arA = tmp.Write(L"batch_a.arrow", BuildArrowIpcFile("user_id", 42, 43, 99.5, 87.25));
        std::wstring arB = tmp.Write(L"batch_b.arrow", BuildArrowIpcFile("order_id", 9001, 9002, 14.75, 29.5));
        std::wstring arBad = tmp.Write(L"bad.arrow", kGarbage);
        ParsedOfficeDocument adA, adB;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(arA, adA) &&
                  SpreadsheetDocViewer::InspectOfficeFile(arB, adB) &&
                  adA.valid && adB.valid &&
                  SheetContains(adA, L"Arrow_Schema", L"user_id") &&
                  SheetContains(adA, L"Arrow_Data", L"99.5") &&
                  SheetContains(adB, L"Arrow_Data", L"9002") &&
                  HashParsedDoc(adA) != HashParsedDoc(adB) && InspectFails(arBad),
            L"DocsOffice.Arrow.IpcSchemaAndRecordBatch");

        std::wstring orA = tmp.Write(L"warehouse_a.orc", BuildOrcFile("tx_amount", 1250, -50, 9800));
        std::wstring orB = tmp.Write(L"warehouse_b.orc", BuildOrcFile("session_ms", 8400, 10, 60000));
        std::wstring orBad = tmp.Write(L"bad.orc", kGarbage);
        ParsedOfficeDocument orcA, orcB;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(orA, orcA) &&
                  SpreadsheetDocViewer::InspectOfficeFile(orB, orcB) &&
                  orcA.valid && orcB.valid &&
                  SheetContains(orcA, L"ORC_Schema_And_Stats", L"tx_amount") &&
                  SheetContains(orcA, L"ORC_Schema_And_Stats", L"9800") &&
                  SheetContains(orcB, L"ORC_Schema_And_Stats", L"session_ms") &&
                  HashParsedDoc(orcA) != HashParsedDoc(orcB) && InspectFails(orBad),
            L"DocsOffice.Orc.ProtobufFooterAndStripes");

        // An ORC file larger than the 32 MB a reader is handed: the postscript and footer that close it are read
        // from the file's end, and the title does not claim only the start was read
        {
            std::vector<uint8_t> orc = BuildOrcFile("far_amount", 777, 1, 4242);
            orc.insert(orc.begin() + 3, 33u * 1024 * 1024, 0);
            std::wstring orBig = tmp.Write(L"warehouse_big.orc", orc);
            orc.clear();
            orc.shrink_to_fit();
            ParsedOfficeDocument orcBig;
            bool orcBigOk = SpreadsheetDocViewer::InspectOfficeFile(orBig, orcBig) && orcBig.valid &&
                            SheetContains(orcBig, L"ORC_Schema_And_Stats", L"far_amount") &&
                            SheetContains(orcBig, L"ORC_Schema_And_Stats", L"4242") &&
                            orcBig.formatTitle.find(L"only the first") == std::wstring::npos;
            DeleteFileW(orBig.c_str());
            tc.Record(orcBigOk, L"DocsOffice.Orc.Over32MbFooterReadFromTheFileEnd", orcBig.formatTitle);
        }

        std::wstring h5A = tmp.Write(L"sim_a.h5", BuildHdf5File("velocity", 1.5, 2.5, 3.5, 4.5));
        std::wstring h5B = tmp.Write(L"sim_b.h5", BuildHdf5File("pressure", 101.25, 102.5, 103.75, 105.0));
        std::wstring h5Bad = tmp.Write(L"bad.h5", kGarbage);
        ParsedOfficeDocument hdA, hdB;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(h5A, hdA) &&
                  SpreadsheetDocViewer::InspectOfficeFile(h5B, hdB) &&
                  hdA.valid && hdB.valid &&
                  SheetContains(hdA, L"HDF5_Datasets", L"/velocity") &&
                  SheetContains(hdA, L"velocity", L"3.5") &&
                  SheetContains(hdB, L"pressure", L"105") &&
                  HashParsedDoc(hdA) != HashParsedDoc(hdB) && InspectFails(h5Bad),
            L"DocsOffice.Hdf5.SuperblockObjectHeadersAndDataset");
    }

    // ------------------------------------------------------------------------
    // 8. Scientific & Statistical Formats (.mat, .sav, .dta, .sas7bdat, .rds, .duckdb)
    // ------------------------------------------------------------------------
    {
        std::wstring mA = tmp.Write(L"ws_a.mat", BuildMatlabMat5("stiffness", 11.0, 21.0, 12.0, 22.0));
        std::wstring mB = tmp.Write(L"ws_b.mat", BuildMatlabMat5("damping", 0.05, 0.15, 0.25, 0.35));
        std::wstring mBad = tmp.Write(L"bad.mat", kGarbage);
        ParsedOfficeDocument mdA, mdB;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(mA, mdA) &&
                  SpreadsheetDocViewer::InspectOfficeFile(mB, mdB) &&
                  mdA.valid && mdB.valid &&
                  SheetContains(mdA, L"MAT_Workspace", L"stiffness") &&
                  SheetContains(mdA, L"stiffness", L"21") &&
                  SheetContains(mdB, L"damping", L"0.35") &&
                  HashParsedDoc(mdA) != HashParsedDoc(mdB) && InspectFails(mBad),
            L"DocsOffice.Matlab.Level5MatrixElements");

        std::wstring svA = tmp.Write(L"survey_a.sav", BuildSpssSav(85, "PRAGUE", 92, "BRNO"));
        std::wstring svB = tmp.Write(L"survey_b.sav", BuildSpssSav(41, "BERLIN", 77, "MUNICH"));
        std::wstring svBad = tmp.Write(L"bad.sav", kGarbage);
        ParsedOfficeDocument sdA, sdB;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(svA, sdA) &&
                  SpreadsheetDocViewer::InspectOfficeFile(svB, sdB) &&
                  sdA.valid && sdB.valid &&
                  SheetContains(sdA, L"SPSS_Data", L"85") && SheetContains(sdA, L"SPSS_Data", L"PRAGUE") &&
                  SheetContains(sdB, L"SPSS_Data", L"MUNICH") &&
                  HashParsedDoc(sdA) != HashParsedDoc(sdB) && InspectFails(svBad),
            L"DocsOffice.Spss.SavDictionaryAndBytecodeCases");

        std::wstring dtA = tmp.Write(L"panel_a.dta", BuildStataDta118(315.5, "CZE", 4250.25, "DEU"));
        std::wstring dtB = tmp.Write(L"panel_b.dta", BuildStataDta118(890.75, "POL", 512.0, "AUT"));
        std::wstring dtBad = tmp.Write(L"bad.dta", kGarbage);
        ParsedOfficeDocument ddA, ddB;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(dtA, ddA) &&
                  SpreadsheetDocViewer::InspectOfficeFile(dtB, ddB) &&
                  ddA.valid && ddB.valid &&
                  SheetContains(ddA, L"Stata_Data", L"315.5") && SheetContains(ddA, L"Stata_Data", L"CZE") &&
                  SheetContains(ddB, L"Stata_Data", L"POL") &&
                  HashParsedDoc(ddA) != HashParsedDoc(ddB) && InspectFails(dtBad),
            L"DocsOffice.Stata.Dta118TypedObservations");

        // A dataset larger than the 32 MB a reader is handed, its </data> past that: the rows previewed are the first
        // observations, not the file's header read as data
        {
            std::vector<uint8_t> dtaBig = BuildStataDta118(77.5, "NOR", 12.25, "SWE");
            dtaBig.insert(dtaBig.end() - 19, 33u * 1024 * 1024, 0); // more observations before "</data></stata_dta>"
            std::wstring dtBig = tmp.Write(L"panel_big.dta", dtaBig);
            dtaBig.clear();
            dtaBig.shrink_to_fit();
            ParsedOfficeDocument ddBig;
            bool dtaBigOk = SpreadsheetDocViewer::InspectOfficeFile(dtBig, ddBig) && ddBig.valid &&
                            SheetContains(ddBig, L"Stata_Data", L"77.5") && SheetContains(ddBig, L"Stata_Data", L"NOR");
            DeleteFileW(dtBig.c_str());
            tc.Record(dtaBigOk, L"DocsOffice.Stata.Over32MbRowsFromTheDataTag", ddBig.formatTitle);
        }

        std::wstring saA = tmp.Write(L"trial_a.sas7bdat", BuildSas7bdat("ONCOLOGY", 25.0, "ACTIVE", 0.0, "PLACEBO"));
        std::wstring saB = tmp.Write(L"trial_b.sas7bdat", BuildSas7bdat("CARDIO", 150.5, "HIGHDOSE", 75.25, "LOWDOSE"));
        std::wstring saBad = tmp.Write(L"bad.sas7bdat", kGarbage);
        ParsedOfficeDocument sasA, sasB;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(saA, sasA) &&
                  SpreadsheetDocViewer::InspectOfficeFile(saB, sasB) &&
                  sasA.valid && sasB.valid &&
                  SheetContains(sasA, L"ONCOLOGY", L"25") && SheetContains(sasA, L"ONCOLOGY", L"PLACEBO") &&
                  SheetContains(sasB, L"CARDIO", L"HIGHDOSE") &&
                  HashParsedDoc(sasA) != HashParsedDoc(sasB) && InspectFails(saBad),
            L"DocsOffice.Sas7bdat.SubheadersAndMixPageRows");

        std::wstring rdA = tmp.Write(L"frame_raw.rds", BuildRdsDataFrame(false, "t_stat", 2.45, -1.96, "group", "ctrl", "treat"));
        std::wstring rdB = tmp.Write(L"frame_gz.rds", BuildRdsDataFrame(true, "p_val", 0.001, 0.042, "gene", "BRCA1", "TP53"));
        std::wstring rdBad = tmp.Write(L"bad.rds", kGarbage);
        ParsedOfficeDocument rdsA, rdsB;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(rdA, rdsA) &&
                  SpreadsheetDocViewer::InspectOfficeFile(rdB, rdsB) &&
                  rdsA.valid && rdsB.valid &&
                  SheetContains(rdsA, L"RDS_Data", L"t_stat") && SheetContains(rdsA, L"RDS_Data", L"treat") &&
                  SheetContains(rdsB, L"RDS_Data", L"BRCA1") && SheetContains(rdsB, L"RDS_Data", L"0.042") &&
                  HashParsedDoc(rdsA) != HashParsedDoc(rdsB) && InspectFails(rdBad),
            L"DocsOffice.Rds.XdrDataFrameRawAndGzip");

        std::wstring dkA = tmp.Write(L"wh_a.duckdb", BuildDuckDbFile(64, 7, "events", "event_id", 1001, 1002, "latency_ms", 4.25, 19.75, "region", "eu-central", "us-east"));
        std::wstring dkB = tmp.Write(L"wh_b.duckdb", BuildDuckDbFile(65, 19, "ledger", "acct_id", 9001, 9002, "balance", 12500.5, -340.25, "currency", "CHF", "USD"));
        // Anti-cheat negative test: "DUCK" magic + DatabaseHeader + raw ASCII "CREATE TABLE" without binary MetaBlock catalog must fail!
        std::vector<uint8_t> dkRawAscii(16384, 0);
        std::memcpy(dkRawAscii.data() + 8, "DUCK", 4);
        PutU64LE(dkRawAscii.data() + 12, 64);
        PutU64LE(dkRawAscii.data() + 8192 + 8, 5);
        PutU64LE(dkRawAscii.data() + 8192 + 16, 0);
        PutU64LE(dkRawAscii.data() + 8192 + 32, 1);
        PutU64LE(dkRawAscii.data() + 8192 + 40, 4096);
        const char* fakeSql = "CREATE TABLE fake_scraped_table (id INTEGER, secret VARCHAR);";
        std::memcpy(dkRawAscii.data() + 12304, fakeSql, std::strlen(fakeSql));
        std::wstring dkCheat = tmp.Write(L"cheat_ascii.duckdb", dkRawAscii);
        std::wstring dkBad = tmp.Write(L"bad.duckdb", kGarbage);

        ParsedOfficeDocument dkdA, dkdB;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(dkA, dkdA) &&
                  SpreadsheetDocViewer::InspectOfficeFile(dkB, dkdB) &&
                  dkdA.valid && dkdB.valid &&
                  SheetContains(dkdA, L"DuckDB_Header_And_Catalog", L"main.events") &&
                  SheetContains(dkdA, L"events", L"1001") &&
                  SheetContains(dkdA, L"events", L"19.75") &&
                  SheetContains(dkdA, L"events", L"eu-central") &&
                  SheetContains(dkdB, L"DuckDB_Header_And_Catalog", L"19") &&
                  SheetContains(dkdB, L"DuckDB_Header_And_Catalog", L"main.ledger") &&
                  SheetContains(dkdB, L"ledger", L"9001") &&
                  SheetContains(dkdB, L"ledger", L"12500.5") &&
                  SheetContains(dkdB, L"ledger", L"CHF") &&
                  HashParsedDoc(dkdA) != HashParsedDoc(dkdB) &&
                  InspectFails(dkCheat) && InspectFails(dkBad),
            L"DocsOffice.DuckDb.MainHeaderAndCatalogDdl");
    }

    // ------------------------------------------------------------------------
    // 9. Geo-Science & Telemetry (.shp + .dbf, .fit, .kmz, .nc, .grib2, .nii/.nii.gz)
    // ------------------------------------------------------------------------
    {
        std::wstring shpA = tmp.Write(L"sites_a.shp", BuildShpPointFile(50.0755, 14.4378, 49.1951, 16.6068));
        tmp.Write(L"sites_a.dbf", BuildSiblingDbf("PRAGUE_HQ", "BRNO_NODE"));
        std::wstring shpB = tmp.Write(L"sites_b.shp", BuildShpPointFile(47.3769, 8.5417, 46.2044, 6.1432));
        tmp.Write(L"sites_b.dbf", BuildSiblingDbf("ZURICH_LAB", "GENEVA_CERN"));
        std::wstring shpBad = tmp.Write(L"bad.shp", kGarbage);

        ParsedOfficeDocument shA, shB;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(shpA, shA) &&
                  SpreadsheetDocViewer::InspectOfficeFile(shpB, shB) &&
                  shA.valid && shB.valid && shA.hasGeoTrack && shA.geoPoints.size() == 2 &&
                  SheetContains(shA, L"Shape_Features", L"PRAGUE_HQ") &&
                  SheetContains(shB, L"Shape_Features", L"GENEVA_CERN") &&
                  HashParsedDoc(shA) != HashParsedDoc(shB) && InspectFails(shpBad),
            L"DocsOffice.Shapefile.GeometryAndSiblingDbfJoin");

        // The n-th shape belongs to the n-th DBF record even when an earlier record is deleted, and the .cpg sibling
        // names the code page of the text ("\xA3\xD3" + "DZ" is "ŁÓDZ" in Windows-1250, invalid as UTF-8)
        {
            std::wstring shpDel = tmp.Write(L"sites_del.shp", BuildShpPoints({ { 14.44, 50.08 }, { 16.61, 49.20 }, { 19.46, 51.76 } }));
            tmp.Write(L"sites_del.dbf", BuildDbfNames({ { true, "GONE_SITE" }, { false, "BRNO_NODE" }, { false, "\xA3\xD3" "DZ_HUB" } }));
            tmp.Write(L"sites_del.cpg", std::vector<uint8_t>{ 'C', 'P', '1', '2', '5', '0', '\r', '\n' });
            ParsedOfficeDocument shDel;
            const bool parsed = SpreadsheetDocViewer::InspectOfficeFile(shpDel, shDel) && shDel.valid;
            auto rowOf = [&](const wchar_t* recNum) -> const std::vector<std::wstring>* {
                for (const auto& sh : shDel.sheets) {
                    if (sh.name != L"Shape_Features") continue;
                    for (const auto& r : sh.rows) if (!r.empty() && r[0] == recNum) return &r;
                }
                return nullptr;
            };
            auto rowHas = [](const std::vector<std::wstring>* r, const std::wstring& v) {
                return r && std::find(r->begin(), r->end(), v) != r->end();
            };
            const auto* r1 = rowOf(L"1");
            const auto* r2 = rowOf(L"2");
            const auto* r3 = rowOf(L"3");
            const bool deletedOk = r1 && !rowHas(r1, L"GONE_SITE") && !rowHas(r1, L"BRNO_NODE");
            const bool joinOk = rowHas(r2, L"BRNO_NODE") && rowHas(r3, L"ŁÓDZ_HUB");
            const bool labelOk = shDel.geoPoints.size() == 3 && shDel.geoPoints[1].label == L"BRNO_NODE";
            tc.Record(parsed && deletedOk && joinOk && labelOk, L"DocsOffice.Shapefile.DeletedDbfRecordAndCpgCodePage",
                      L"parsed=" + std::to_wstring(parsed) + L" deleted=" + std::to_wstring(deletedOk) +
                      L" join=" + std::to_wstring(joinOk) + L" label=" + std::to_wstring(labelOk));
        }

        // The .prj names the projection: Poland CS92 (Transverse Mercator) and Lambert 93 (Lambert Conformal Conic)
        // coordinates come back as latitude / longitude (from Snyder's forward formulas: Warsaw 52.2297 N 21.0122 E,
        // the Eiffel Tower 48.85837 N 2.294481 E) instead of being taken for Web Mercator metres; a projection the
        // reader cannot invert (Albers) stays off the map
        {
            auto toBytes = [](const std::string& t) { return std::vector<uint8_t>(t.begin(), t.end()); };
            const std::string gcsGrs80 = "GEOGCS[\"GCS_ETRS_1989\",DATUM[\"D_ETRS_1989\",SPHEROID[\"GRS_1980\",6378137.0,298.257222101]],"
                                         "PRIMEM[\"Greenwich\",0.0],UNIT[\"Degree\",0.0174532925199433]]";
            std::wstring shp92 = tmp.Write(L"puwg92.shp", BuildShpPoints({ { 637382.204436993, 486757.20996478014 } }));
            tmp.Write(L"puwg92.prj", toBytes("PROJCS[\"ETRS_1989_Poland_CS92\"," + gcsGrs80 + ",PROJECTION[\"Transverse_Mercator\"],"
                "PARAMETER[\"False_Easting\",500000.0],PARAMETER[\"False_Northing\",-5300000.0],PARAMETER[\"Central_Meridian\",19.0],"
                "PARAMETER[\"Scale_Factor\",0.9993],PARAMETER[\"Latitude_Of_Origin\",0.0],UNIT[\"Meter\",1.0]]"));
            std::wstring shpL93 = tmp.Write(L"lambert93.shp", BuildShpPoints({ { 648235.877746869, 6862268.358286302 } }));
            tmp.Write(L"lambert93.prj", toBytes("PROJCS[\"RGF_1993_Lambert_93\"," + gcsGrs80 + ",PROJECTION[\"Lambert_Conformal_Conic\"],"
                "PARAMETER[\"False_Easting\",700000.0],PARAMETER[\"False_Northing\",6600000.0],PARAMETER[\"Central_Meridian\",3.0],"
                "PARAMETER[\"Standard_Parallel_1\",49.0],PARAMETER[\"Standard_Parallel_2\",44.0],PARAMETER[\"Latitude_Of_Origin\",46.5],"
                "UNIT[\"Meter\",1.0]]"));
            std::wstring shpAlb = tmp.Write(L"albers.shp", BuildShpPoints({ { 637382.2, 486757.2 } }));
            tmp.Write(L"albers.prj", toBytes("PROJCS[\"Some_Albers\"," + gcsGrs80 + ",PROJECTION[\"Albers\"],"
                "PARAMETER[\"False_Easting\",0.0],PARAMETER[\"False_Northing\",0.0],PARAMETER[\"Central_Meridian\",19.0],"
                "PARAMETER[\"Standard_Parallel_1\",50.0],PARAMETER[\"Standard_Parallel_2\",54.0],PARAMETER[\"Latitude_Of_Origin\",0.0],"
                "UNIT[\"Meter\",1.0]]"));
            ParsedOfficeDocument d92, dL93, dAlb;
            const bool ok92 = SpreadsheetDocViewer::InspectOfficeFile(shp92, d92) && d92.valid;
            const bool okL93 = SpreadsheetDocViewer::InspectOfficeFile(shpL93, dL93) && dL93.valid;
            const bool okAlb = SpreadsheetDocViewer::InspectOfficeFile(shpAlb, dAlb) && dAlb.valid;
            auto near2 = [](const ParsedOfficeDocument& d, double lat, double lon) {
                return d.geoPoints.size() == 1 && std::fabs(d.geoPoints[0].lat - lat) < 2e-6 && std::fabs(d.geoPoints[0].lon - lon) < 2e-6;
            };
            const bool tmOk = ok92 && near2(d92, 52.2297, 21.0122) && SheetContains(d92, L"Shapefile_Header", L"ETRS_1989_Poland_CS92 - Transverse_Mercator");
            const bool lccOk = okL93 && near2(dL93, 48.85837, 2.294481);
            const bool albOk = okAlb && dAlb.geoPoints.empty();
            std::wstring det = L"tm=" + std::to_wstring(tmOk) + L" lcc=" + std::to_wstring(lccOk) + L" albers=" + std::to_wstring(albOk);
            if (!d92.geoPoints.empty()) det += L" puwg=" + std::to_wstring(d92.geoPoints[0].lat) + L"," + std::to_wstring(d92.geoPoints[0].lon);
            if (!dL93.geoPoints.empty()) det += L" l93=" + std::to_wstring(dL93.geoPoints[0].lat) + L"," + std::to_wstring(dL93.geoPoints[0].lon);
            tc.Record(tmOk && lccOk && albOk, L"DocsOffice.Shapefile.PrjTransverseMercatorAndLambertConic", det);
        }

        std::wstring ftA = tmp.Write(L"run_a.fit", BuildGarminFitFile(50.1000, 14.4000, 148, 50.1050, 14.4100, 162));
        std::wstring ftB = tmp.Write(L"ride_b.fit", BuildGarminFitFile(45.9237, 6.8694, 172, 45.9300, 6.8800, 185));
        std::wstring ftBad = tmp.Write(L"bad.fit", kGarbage);

        ParsedOfficeDocument fdA, fdB;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(ftA, fdA) &&
                  SpreadsheetDocViewer::InspectOfficeFile(ftB, fdB) &&
                  fdA.valid && fdB.valid && fdA.hasGeoTrack && fdA.geoPoints.size() == 2 &&
                  SheetContains(fdA, L"FIT_Track_Records", L"148") &&
                  SheetContains(fdB, L"FIT_Track_Records", L"185") &&
                  HashParsedDoc(fdA) != HashParsedDoc(fdB) && InspectFails(ftBad),
            L"DocsOffice.GarminFit.BinaryRecordsAndGpsTrack");

        std::string kmlXmlA = R"(<?xml version="1.0"?><kml><Document><Placemark><name>TrailA</name><LineString><coordinates>14.41,50.08,210 14.42,50.09,235</coordinates></LineString></Placemark></Document></kml>)";
        std::string kmlXmlB = R"(<?xml version="1.0"?><kml><Document><Placemark><name>TrailB</name><LineString><coordinates>-122.41,37.77,15 -122.40,37.78,45</coordinates></LineString></Placemark></Document></kml>)";
        std::wstring kmzA = tmp.Write(L"track_a.kmz", MakeZipStoreArchive({ { "doc.kml", std::vector<uint8_t>(kmlXmlA.begin(), kmlXmlA.end()) } }));
        std::wstring kmzB = tmp.Write(L"track_b.kmz", MakeZipStoreArchive({ { "doc.kml", std::vector<uint8_t>(kmlXmlB.begin(), kmlXmlB.end()) } }));
        std::wstring kmzBad = tmp.Write(L"bad.kmz", kGarbage);
        ParsedOfficeDocument kdA, kdB;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(kmzA, kdA) &&
                  SpreadsheetDocViewer::InspectOfficeFile(kmzB, kdB) &&
                  kdA.valid && kdB.valid && kdA.hasGeoTrack && kdB.hasGeoTrack &&
                  HashParsedDoc(kdA) != HashParsedDoc(kdB) && InspectFails(kmzBad),
            L"DocsOffice.Kmz.ZippedKmlTrack");

        std::wstring ncA = tmp.Write(L"ocean_a.nc", BuildNetCdfFile(35.5f, -40.0f, 18.25f, 36.0f, -39.5f, 19.5f));
        std::wstring ncB = tmp.Write(L"polar_b.nc", BuildNetCdfFile(78.0f, 15.0f, -6.5f, 78.5f, 16.0f, -8.25f));
        std::wstring ncBad = tmp.Write(L"bad.nc", kGarbage);
        ParsedOfficeDocument ndA, ndB;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(ncA, ndA) &&
                  SpreadsheetDocViewer::InspectOfficeFile(ncB, ndB) &&
                  ndA.valid && ndB.valid && ndA.hasGeoTrack && ndA.geoPoints.size() == 2 &&
                  SheetContains(ndA, L"NetCDF_Data_Preview", L"18.25") &&
                  SheetContains(ndB, L"NetCDF_Data_Preview", L"-8.25") &&
                  HashParsedDoc(ndA) != HashParsedDoc(ndB) && InspectFails(ncBad),
            L"DocsOffice.NetCdf.ClassicVariablesAndGeoGrid");

        std::wstring grA = tmp.Write(L"fcst_a.grib2", BuildGrib2File(270.0f, 3, 5, 7, 9));     // 273..279 K
        std::wstring grB = tmp.Write(L"fcst_b.grib2", BuildGrib2File(290.0f, 2, 4, 8, 10));    // 292..300 K
        std::wstring grBad = tmp.Write(L"bad.grib2", kGarbage);
        ParsedOfficeDocument gribA, gribB;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(grA, gribA) &&
                  SpreadsheetDocViewer::InspectOfficeFile(grB, gribB) &&
                  gribA.valid && gribB.valid &&
                  SheetContains(gribA, L"GRIB_Messages", L"Temperature (K)") &&
                  SheetContains(gribA, L"GRIB_Messages", L"273") &&
                  SheetContains(gribB, L"GRIB_Messages", L"300") &&
                  HashParsedDoc(gribA) != HashParsedDoc(gribB) && InspectFails(grBad),
            L"DocsOffice.Grib2.SimplePackingGridUnpack");

        std::wstring niA = tmp.Write(L"brain_t1.nii", BuildNifti1Volume(false, "T1_MPRAGE_ISO", 10.0f));
        std::wstring niB = tmp.Write(L"brain_flair.nii.gz", BuildNifti1Volume(true, "T2_FLAIR_AXIAL", 200.0f));
        std::wstring niBad = tmp.Write(L"bad.nii.gz", kGarbage);
        ParsedOfficeDocument niiA, niiB;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(niA, niiA) &&
                  SpreadsheetDocViewer::InspectOfficeFile(niB, niiB) &&
                  niiA.valid && niiB.valid &&
                  SheetContains(niiA, L"NIfTI_Header_And_Stats", L"T1_MPRAGE_ISO") &&
                  SheetContains(niiA, L"NIfTI_Header_And_Stats", L"57") && // max = 10 + 47 = 57
                  SheetContains(niiB, L"NIfTI_Header_And_Stats", L"GZip Compressed") &&
                  SheetContains(niiB, L"NIfTI_Header_And_Stats", L"T2_FLAIR_AXIAL") &&
                  !SheetContains(niiA, L"NIfTI_Center_Slice", L"NaN") &&
                  HashParsedDoc(niiA) != HashParsedDoc(niiB) && InspectFails(niBad),
            L"DocsOffice.Nifti.RawAndGzipVoxelVolumes");
    }

    // ------------------------------------------------------------------------
    // 10. OpenDocument Text (.odt) vs Word (.docx), Access (.accdb/.mdb), MBTiles (.mbtiles)
    // ------------------------------------------------------------------------
    {
        // A. OpenDocument Text (.odt) — Headings, <text:s text:c="N"/>, Lists, Tables, Numeric XML Entities
        const std::string odtMime = "application/vnd.oasis.opendocument.text";
        const std::string odtXmlA =
            R"(<?xml version="1.0" encoding="UTF-8"?>)"
            R"(<office:document-content xmlns:office="urn:oasis:names:tc:opendocument:xmlns:office:1.0" xmlns:text="urn:oasis:names:tc:opendocument:xmlns:text:1.0" xmlns:table="urn:oasis:names:tc:opendocument:xmlns:table:1.0">)"
            R"(<office:body><office:text>)"
            R"(<text:h text:outline-level="1">Odyssey Flight Plan</text:h>)"
            R"(<text:p>Telemetry:<text:s text:c="3"/>Nominal &amp; &#x26A1; Ready</text:p>)"
            R"(<text:list><text:list-item><text:p>Gimbal Actuator Verified</text:p></text:list-item></text:list>)"
            R"(<table:table><table:table-row>)"
            R"(<table:table-cell><text:p>Orbit</text:p></table:table-cell>)"
            R"(<table:table-cell><text:p>408 km</text:p></table:table-cell>)"
            R"(</table:table-row></table:table>)"
            R"(</office:text></office:body></office:document-content>)";
        const std::string odtXmlB =
            R"(<?xml version="1.0" encoding="UTF-8"?>)"
            R"(<office:document-content xmlns:office="urn:oasis:names:tc:opendocument:xmlns:office:1.0" xmlns:text="urn:oasis:names:tc:opendocument:xmlns:text:1.0" xmlns:table="urn:oasis:names:tc:opendocument:xmlns:table:1.0">)"
            R"(<office:body><office:text>)"
            R"(<text:h text:outline-level="2">Bathymetry Expedition</text:h>)"
            R"(<text:p>Depth:<text:tab/>&#916; = 10928 m</text:p>)"
            R"(<table:table><table:table-row>)"
            R"(<table:table-cell><text:p>Trench</text:p></table:table-cell>)"
            R"(<table:table-cell><text:p>Mariana</text:p></table:table-cell>)"
            R"(</table:table-row></table:table>)"
            R"(</office:text></office:body></office:document-content>)";

        std::wstring odtA = tmp.Write(L"plan_a.odt", MakeZipStoreArchive({
            { "mimetype", std::vector<uint8_t>(odtMime.begin(), odtMime.end()) },
            { "content.xml", std::vector<uint8_t>(odtXmlA.begin(), odtXmlA.end()) }
        }));
        std::wstring odtB = tmp.Write(L"dive_b.odt", MakeZipStoreArchive({
            { "mimetype", std::vector<uint8_t>(odtMime.begin(), odtMime.end()) },
            { "content.xml", std::vector<uint8_t>(odtXmlB.begin(), odtXmlB.end()) }
        }));
        std::wstring odtBad = tmp.Write(L"bad.odt", kGarbage);
        std::wstring odtWrongZip = tmp.Write(L"unrelated.odt", MakeZipStoreArchive({
            { "readme.txt", { 'n', 'o', 't', '_', 'o', 'd', 'f' } }
        }));

        ParsedOfficeDocument odDocA, odDocB;
        bool odtOk = SpreadsheetDocViewer::InspectOfficeFile(odtA, odDocA) &&
                     SpreadsheetDocViewer::InspectOfficeFile(odtB, odDocB) &&
                     odDocA.valid && odDocB.valid &&
                     odDocA.formatTitle == L"OpenDocument Text (.odt)" &&
                     odDocB.formatTitle == L"OpenDocument Text (.odt)" &&
                     !DocContains(odDocA, L"Empty Word document") &&
                     !DocContains(odDocA, L"Pusty dokument") &&
                     odDocA.paragraphs.size() == 4 &&
                     odDocA.paragraphs[0].headingLevel == 1 &&
                     odDocA.paragraphs[0].text == L"Odyssey Flight Plan" &&
                     odDocA.paragraphs[1].text == L"Telemetry:   Nominal & \x26A1 Ready" &&
                     odDocA.paragraphs[2].isBullet &&
                     odDocA.paragraphs[2].text == L"Gimbal Actuator Verified" &&
                     odDocA.paragraphs[3].text == L"Orbit | 408 km" && odDocA.paragraphs[3].isTableRow &&
                     DocContains(odDocB, L"Bathymetry Expedition") &&
                     DocContains(odDocB, L"Trench | Mariana") &&
                     HashParsedDoc(odDocA) != HashParsedDoc(odDocB) &&
                     InspectFails(odtBad) && InspectFails(odtWrongZip);
        tc.Record(odtOk, L"DocsOffice.OdfWriterOdt.ContentXmlParagraphsAndTables");

        // Word (.docx): the officeDocument relationship names the main part, styles.xml gives heading levels
        // (a localized style id named "heading 2", one based on it, Title by name) and list numbering (turned off
        // by numId 0); the word "Title" in body text is no heading, a text box's alternate content is read once,
        // tracked deletions and tab stops are not text, table rows become "a | b" rows
        const std::string wRels =
            R"(<?xml version="1.0" encoding="UTF-8"?><Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">)"
            R"(<Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="/word/main.xml"/>)"
            R"(</Relationships>)";
        const std::string wMainRels =
            R"(<?xml version="1.0" encoding="UTF-8"?><Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">)"
            R"(<Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles" Target="theme/../styl.xml"/>)"
            R"(</Relationships>)";
        const std::string wStyles =
            R"(<?xml version="1.0" encoding="UTF-8"?><w:styles xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main">)"
            R"(<w:style w:type="paragraph" w:default="1" w:styleId="Normal"><w:name w:val="Normal"/></w:style>)"
            R"(<w:style w:type="paragraph" w:styleId="Nagwek2"><w:name w:val="heading 2"/><w:basedOn w:val="Normal"/><w:pPr><w:keepNext/><w:outlineLvl w:val="1"/></w:pPr></w:style>)"
            R"(<w:style w:type="paragraph" w:styleId="Tytu"><w:name w:val="Title"/><w:basedOn w:val="Normal"/></w:style>)"
            R"(<w:style w:type="paragraph" w:styleId="Akapitzlist"><w:name w:val="List Paragraph"/><w:basedOn w:val="Normal"/><w:pPr><w:numPr><w:numId w:val="3"/></w:numPr></w:pPr></w:style>)"
            R"(<w:style w:type="paragraph" w:styleId="MojNaglowek"><w:name w:val="Moj naglowek"/><w:basedOn w:val="Nagwek2"/></w:style>)"
            R"(</w:styles>)";
        const std::string wMain =
            R"(<?xml version="1.0" encoding="UTF-8"?><w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main" )"
            R"(xmlns:mc="http://schemas.openxmlformats.org/markup-compatibility/2006" xmlns:wps="http://schemas.microsoft.com/office/word/2010/wordprocessingShape" xmlns:v="urn:schemas-microsoft-com:vml"><w:body>)"
            R"(<w:p><w:pPr><w:pStyle w:val="Tytu"/></w:pPr><w:r><w:t>Quarterly Report</w:t></w:r></w:p>)"
            R"(<w:p><w:r><w:t xml:space="preserve">Title </w:t></w:r><w:r><w:t>insurance overview</w:t></w:r></w:p>)"
            R"(<w:p><w:pPr><w:pStyle w:val="Nagwek2"/><w:tabs><w:tab w:val="left" w:pos="720"/></w:tabs></w:pPr><w:r><w:t>Revenue</w:t></w:r></w:p>)"
            R"(<w:p><w:pPr><w:pStyle w:val="MojNaglowek"/></w:pPr><w:r><w:t>Costs</w:t></w:r></w:p>)"
            R"(<w:p><w:pPr><w:pStyle w:val="Akapitzlist"/></w:pPr><w:r><w:t>First point</w:t></w:r></w:p>)"
            R"(<w:p><w:pPr><w:pStyle w:val="Akapitzlist"/><w:numPr><w:ilvl w:val="0"/><w:numId w:val="0"/></w:numPr></w:pPr><w:r><w:t>Not numbered</w:t></w:r></w:p>)"
            R"(<w:p><w:r><w:t xml:space="preserve">Kept </w:t></w:r><w:del w:id="1" w:author="A"><w:r><w:delText>removed </w:delText></w:r></w:del>)"
            R"(<w:ins w:id="2" w:author="A"><w:r><w:t>added</w:t></w:r></w:ins></w:p>)"
            R"(<w:p><w:r><w:t>Before box</w:t></w:r><w:r><mc:AlternateContent><mc:Choice Requires="wps"><w:drawing><wps:wsp><wps:txbx><w:txbxContent>)"
            R"(<w:p><w:r><w:t>Box text</w:t></w:r></w:p></w:txbxContent></wps:txbx></wps:wsp></w:drawing></mc:Choice><mc:Fallback><w:pict><v:textbox><w:txbxContent>)"
            R"(<w:p><w:r><w:t>Box text</w:t></w:r></w:p></w:txbxContent></v:textbox></w:pict></mc:Fallback></mc:AlternateContent></w:r>)"
            R"(<w:r><w:t xml:space="preserve"> after box</w:t></w:r></w:p>)"
            R"(<w:tbl><w:tblPr/><w:tr><w:tc><w:p><w:r><w:t>Region</w:t></w:r></w:p></w:tc>)"
            R"(<w:tc><w:p><w:r><w:t>North</w:t></w:r></w:p><w:p><w:r><w:t>East</w:t></w:r></w:p></w:tc></w:tr></w:tbl>)"
            R"(<w:p><w:r><w:t>Line one</w:t><w:br/><w:t>Line two</w:t><w:tab/><w:t>end</w:t></w:r></w:p>)"
            R"(<w:sectPr/></w:body></w:document>)";
        auto bytesOf = [](const std::string& x) { return std::vector<uint8_t>(x.begin(), x.end()); };
        std::wstring docxA = tmp.Write(L"report.docx", MakeZipStoreArchive({
            { "_rels/.rels", bytesOf(wRels) }, { "word/_rels/main.xml.rels", bytesOf(wMainRels) },
            { "word/styl.xml", bytesOf(wStyles) }, { "word/main.xml", bytesOf(wMain) } }));
        std::wstring docxNot = tmp.Write(L"not_word.docx", MakeZipStoreArchive({
            { "word/document.xml", bytesOf(R"(<?xml version="1.0"?><svg><body><p>x</p></body></svg>)") } }));
        ParsedOfficeDocument dx;
        auto para = [&](size_t i) -> const DocParagraph& {
            static const DocParagraph none;
            return i < dx.paragraphs.size() ? dx.paragraphs[i] : none;
        };
        bool docxOk = SpreadsheetDocViewer::InspectOfficeFile(docxA, dx) && dx.valid && dx.paragraphs.size() == 11 &&
                      para(0).text == L"Quarterly Report" && para(0).headingLevel == 1 &&
                      para(1).text == L"Title insurance overview" && para(1).headingLevel == 0 &&
                      para(2).text == L"Revenue" && para(2).headingLevel == 2 &&
                      para(3).text == L"Costs" && para(3).headingLevel == 2 &&
                      para(4).text == L"First point" && para(4).isBullet &&
                      para(5).text == L"Not numbered" && !para(5).isBullet &&
                      para(6).text == L"Kept added" &&
                      para(7).text == L"Box text" && para(8).text == L"Before box after box" &&
                      para(9).text == L"Region | North East" && para(9).isTableRow &&
                      para(10).text == L"Line one\nLine two\tend" &&
                      InspectFails(docxNot);
        std::wstring docxDump;
        for (const auto& dp : dx.paragraphs) docxDump += L"[" + std::to_wstring(dp.headingLevel) + (dp.isBullet ? L"b" : L"") + L"]" + dp.text + L" ";
        tc.Record(docxOk, L"DocsOffice.Docx.RelationshipsStylesTextBoxesRevisionsTables", docxDump.substr(0, 400));

        // SYLK: ";;" is a semicolon, quotes double inside K"..", F records move the current cell, ID comes first.
        // DIF: empty tuples keep their row, TRUE / NA indicators, doubled quotes, the TABLE header is required.
        std::wstring slkA = tmp.WriteText(L"esc.slk",
            "ID;PWXL;N;E\r\nC;Y1;X1;K\"a;;b\"\r\nC;X2;K\"say \"\"hi\"\"\"\r\nF;P0;FG0G;Y3;X2\r\nC;K7\r\nE\r\n");
        std::wstring slkNoId = tmp.WriteText(L"noid.slk", "C;Y1;X1;K\"x\"\r\nE\r\n");
        std::wstring difA = tmp.WriteText(L"gaps.dif",
            "TABLE\r\n0,1\r\n\"\"\r\nDATA\r\n0,0\r\n\"\"\r\n"
            "-1,0\r\nBOT\r\n1,0\r\n\"Q \"\"x\"\"\"\r\n0,1\r\nTRUE\r\n"
            "-1,0\r\nBOT\r\n"
            "-1,0\r\nBOT\r\n0,0\r\nNA\r\n0,2.5\r\nV\r\n-1,0\r\nEOD\r\n");
        std::wstring difNoTable = tmp.WriteText(L"notable.dif", "DATA\r\n0,0\r\n\"\"\r\n-1,0\r\nBOT\r\n1,0\r\n\"x\"\r\n-1,0\r\nEOD\r\n");
        ParsedOfficeDocument sA, dA;
        bool sdOk = SpreadsheetDocViewer::InspectOfficeFile(slkA, sA) && sA.valid && !sA.sheets.empty() &&
                    sA.sheets[0].rows.size() == 3 && sA.sheets[0].rows[0].size() == 2 &&
                    sA.sheets[0].rows[0][0] == L"a;b" && sA.sheets[0].rows[0][1] == L"say \"hi\"" &&
                    sA.sheets[0].rows[2].size() == 2 && sA.sheets[0].rows[2][1] == L"7" &&
                    InspectFails(slkNoId) &&
                    SpreadsheetDocViewer::InspectOfficeFile(difA, dA) && dA.valid && !dA.sheets.empty() &&
                    dA.sheets[0].rows.size() == 3 && dA.sheets[0].rows[0].size() == 2 &&
                    dA.sheets[0].rows[0][0] == L"Q \"x\"" && dA.sheets[0].rows[0][1] == L"TRUE" &&
                    dA.sheets[0].rows[1].empty() && dA.sheets[0].rows[2].size() == 2 &&
                    dA.sheets[0].rows[2][0] == L"#N/A" && dA.sheets[0].rows[2][1] == L"2.5" &&
                    InspectFails(difNoTable);
        tc.Record(sdOk, L"DocsOffice.SylkDif.RecordGrammar");

        // SecOps JSON read as JSON. SARIF: levels from rule defaults (the tool is written after the results),
        // kind "pass" -> none, message ids with arguments, artifact indexes. CycloneDX: nested components and
        // licenses, no rows made from metadata / supplier "name" keys. SPDX: purl refs, declared license for
        // NOASSERTION. Terraform: one row per instance (index keys, modules, data sources, provider aliases),
        // sensitive outputs hidden, the legacy modules layout.
        const std::string sarifTxt =
            R"({"version":"2.1.0","runs":[{"results":[)"
            R"({"ruleIndex":0,"message":{"id":"default","arguments":["tmp"]},"locations":[{"physicalLocation":{"artifactLocation":{"index":0},"region":{"startLine":7,"startColumn":3}}}]},)"
            R"({"ruleId":"R2","kind":"pass","message":{"text":"ok"}}],)"
            R"("artifacts":[{"location":{"uri":"src/main.c"}}],)"
            R"("tool":{"driver":{"name":"Analyzer","version":"2.0","rules":[{"id":"R1","defaultConfiguration":{"level":"error"},"messageStrings":{"default":{"text":"'{0}' is unused"}}},{"id":"R2"}]}}}]})";
        const std::string cdxTxt =
            R"({"bomFormat":"CycloneDX","specVersion":"1.5","metadata":{"tools":{"components":[{"name":"syft","version":"1.0"}]},"component":{"name":"app","version":"3.1"}},)"
            R"("components":[{"type":"library","group":"org.acme","name":"core","version":"2.4","purl":"pkg:maven/org.acme/core@2.4",)"
            R"("licenses":[{"license":{"id":"Apache-2.0"}},{"expression":"MIT OR BSD-3-Clause"}],"supplier":{"name":"Acme"},)"
            R"("components":[{"type":"library","name":"core-util","version":"2.4"}]},{"type":"framework","name":"web","version":"9"}]})";
        const std::string cdxXmlTxt =
            R"(<?xml version="1.0"?><bom xmlns="http://cyclonedx.org/schema/bom/1.4" serialNumber="urn:uuid:1" version="1">)"
            R"(<metadata><component type="application"><name>svc</name><version>1</version></component></metadata>)"
            R"(<components><component type="library"><name>zlib</name><version>1.3</version><licenses><license><id>Zlib</id></license></licenses>)"
            R"(<purl>pkg:generic/zlib@1.3</purl></component></components></bom>)";
        const std::string spdxTxt =
            R"({"spdxVersion":"SPDX-2.3","dataLicense":"CC0-1.0","SPDXID":"SPDXRef-DOCUMENT","name":"img","documentNamespace":"https://x/1",)"
            R"("creationInfo":{"created":"2026-01-01T00:00:00Z","creators":["Tool: trivy"]},)"
            R"("packages":[{"name":"openssl","SPDXID":"SPDXRef-1","versionInfo":"3.0.13","licenseConcluded":"NOASSERTION","licenseDeclared":"Apache-2.0",)"
            R"("downloadLocation":"NOASSERTION","externalRefs":[{"referenceCategory":"PACKAGE-MANAGER","referenceType":"purl","referenceLocator":"pkg:deb/debian/openssl@3.0.13"}]}]})";
        const std::string tfTxt =
            R"({"version":4,"terraform_version":"1.7.0","serial":3,"lineage":"abc","outputs":{"ip":{"value":"10.0.0.1","type":"string"},"pw":{"value":"hunter2","type":"string","sensitive":true}},)"
            R"("resources":[{"module":"module.net","mode":"managed","type":"aws_subnet","name":"a","provider":"provider[\"registry.terraform.io/hashicorp/aws\"].west",)"
            R"("instances":[{"index_key":0,"attributes":{"id":"subnet-1"}},{"index_key":1,"attributes":{"id":"subnet-2"}}]},)"
            R"({"mode":"data","type":"aws_ami","name":"ubuntu","provider":"provider[\"registry.terraform.io/hashicorp/aws\"]","instances":[{"attributes":{"id":"ami-9"}}]}]})";
        const std::string tfOldTxt =
            R"({"version":3,"terraform_version":"0.11.14","serial":1,"lineage":"z","modules":[{"path":["root"],"resources":{"aws_instance.web":{"type":"aws_instance","provider":"provider.aws","primary":{"id":"i-1"}}}},)"
            R"({"path":["root","vpc"],"resources":{"data.aws_vpc.main":{"type":"aws_vpc","primary":{"id":"vpc-1"}}}}]})";
        const std::string spdxTagTxt =
            "SPDXVersion: SPDX-2.3\n"
            "DataLicense: CC0-1.0\n"
            "SPDXID: SPDXRef-DOCUMENT\n"
            "DocumentName: firmware-img\n"
            "Creator: Tool: syft\n"
            "PackageName: busybox\n"
            "SPDXID: SPDXRef-Pkg1\n"
            "PackageVersion: 1.36.1\n"
            "PackageLicenseConcluded: NOASSERTION\n"
            "PackageLicenseDeclared: GPL-2.0-only\n"
            "ExternalRef: PACKAGE-MANAGER purl pkg:apk/alpine/busybox@1.36.1\n";
        std::wstring pSarif = tmp.WriteText(L"scan.sarif", sarifTxt.c_str());
        std::wstring pCdx = tmp.WriteText(L"bom.cdx", cdxTxt.c_str());
        std::wstring pCdxXml = tmp.WriteText(L"bomx.cdx", cdxXmlTxt.c_str());
        std::wstring pSpdx = tmp.WriteText(L"img.spdx", spdxTxt.c_str());
        std::wstring pSpdxTv = tmp.WriteText(L"firmware.spdx", spdxTagTxt.c_str());
        std::wstring pCdxAsSpdx = tmp.WriteText(L"cross_route.spdx", cdxTxt.c_str());
        std::wstring pSpdxAsCdx = tmp.WriteText(L"cross_route.cdx", spdxTxt.c_str());
        std::wstring pTf = tmp.WriteText(L"main.tfstate", tfTxt.c_str());
        std::wstring pTfOld = tmp.WriteText(L"old.tfstate", tfOldTxt.c_str());
        std::wstring pSarifBad = tmp.WriteText(L"bad.sarif", R"({"version":"2.1.0","runs":5})");
        std::wstring pCdxBad = tmp.WriteText(L"bad.cdx", R"({"name":"x","components":[]})");
        std::wstring pSpdxBad = tmp.WriteText(L"bad.spdx", "PackageName: zlib\nPackageVersion: 1\n");
        ParsedOfficeDocument dS, dC, dX, dP, dPTv, dT, dO;
        auto cell = [](const ParsedOfficeDocument& d, size_t r, size_t col) -> std::wstring {
            if (d.sheets.empty() || r >= d.sheets[0].rows.size() || col >= d.sheets[0].rows[r].size()) return L"<none>";
            return d.sheets[0].rows[r][col];
        };
        bool sarifOk = SpreadsheetDocViewer::InspectOfficeFile(pSarif, dS) && dS.valid && dS.sheets[0].rows.size() == 3 &&
                       cell(dS, 1, 0) == L"error" && cell(dS, 1, 1) == L"R1" && cell(dS, 1, 2) == L"src/main.c" &&
                       cell(dS, 1, 3) == L"7:3" && cell(dS, 1, 4) == L"'tmp' is unused" && cell(dS, 1, 5) == L"Analyzer 2.0" &&
                       cell(dS, 2, 0) == L"none" && InspectFails(pSarifBad);
        bool cdxOk = SpreadsheetDocViewer::InspectOfficeFile(pCdx, dC) && dC.valid && dC.sheets[0].rows.size() == 4 &&
                     cell(dC, 1, 0) == L"org.acme/core" && cell(dC, 1, 3) == L"Apache-2.0, MIT OR BSD-3-Clause" &&
                     cell(dC, 1, 5) == L"Acme" && cell(dC, 2, 0) == L"core-util" && cell(dC, 3, 2) == L"framework" &&
                     SheetContains(dC, L"SBOM_Summary", L"syft 1.0") && SheetContains(dC, L"SBOM_Summary", L"app 3.1") &&
                     SpreadsheetDocViewer::InspectOfficeFile(pCdxXml, dX) && dX.valid && dX.sheets[0].rows.size() == 2 &&
                     cell(dX, 1, 0) == L"zlib" && cell(dX, 1, 3) == L"Zlib" && SheetContains(dX, L"SBOM_Summary", L"CycloneDX 1.4") &&
                     InspectFails(pCdxBad) && InspectFails(pSpdxAsCdx);
        bool spdxOk = SpreadsheetDocViewer::InspectOfficeFile(pSpdx, dP) && dP.valid && dP.sheets[0].rows.size() == 2 &&
                      cell(dP, 1, 0) == L"openssl" && cell(dP, 1, 1) == L"3.0.13" && cell(dP, 1, 3) == L"Apache-2.0" &&
                      cell(dP, 1, 4) == L"pkg:deb/debian/openssl@3.0.13" &&
                      SpreadsheetDocViewer::InspectOfficeFile(pSpdxTv, dPTv) && dPTv.valid && dPTv.sheets[0].rows.size() == 2 &&
                      cell(dPTv, 1, 0) == L"busybox" && cell(dPTv, 1, 1) == L"1.36.1" && cell(dPTv, 1, 3) == L"GPL-2.0-only" &&
                      cell(dPTv, 1, 4) == L"pkg:apk/alpine/busybox@1.36.1" &&
                      InspectFails(pSpdxBad) && InspectFails(pCdxAsSpdx);
        bool tfOk = SpreadsheetDocViewer::InspectOfficeFile(pTf, dT) && dT.valid && dT.sheets[0].rows.size() == 4 &&
                    cell(dT, 1, 0) == L"module.net.aws_subnet.a[0]" && cell(dT, 2, 5) == L"subnet-2" &&
                    cell(dT, 1, 4) == L"registry.terraform.io/hashicorp/aws (west)" && cell(dT, 3, 0) == L"data.aws_ami.ubuntu" &&
                    SheetContains(dT, L"State", L"10.0.0.1") && SheetContains(dT, L"State", L"(sensitive)") &&
                    !SheetContains(dT, L"State", L"hunter2") &&
                    SpreadsheetDocViewer::InspectOfficeFile(pTfOld, dO) && dO.valid && dO.sheets[0].rows.size() == 3 &&
                    cell(dO, 2, 0) == L"module.vpc.data.aws_vpc.main" && cell(dO, 2, 1) == L"data" && cell(dO, 1, 5) == L"i-1";
        // LevelDB table: the index block lists two data blocks, one Snappy-compressed and one stored plain; every entry
        // of both is listed with its operation and sequence number (internal keys), nothing is made up
        {
            auto varint = [](std::vector<uint8_t>& v, uint64_t x) {
                while (x >= 0x80) { v.push_back(static_cast<uint8_t>(x | 0x80)); x >>= 7; }
                v.push_back(static_cast<uint8_t>(x));
            };
            auto u32 = [](std::vector<uint8_t>& v, uint32_t x) { for (int i = 0; i < 4; ++i) v.push_back(static_cast<uint8_t>(x >> (8 * i))); };
            auto entry = [&](std::vector<uint8_t>& blk, const std::string& userKey, uint64_t seq, uint8_t type, const std::string& val) {
                std::string ikey = userKey;
                uint64_t tag = (seq << 8) | type;
                for (int i = 0; i < 8; ++i) ikey.push_back(static_cast<char>(tag >> (8 * i)));
                varint(blk, 0);
                varint(blk, ikey.size());
                varint(blk, val.size());
                blk.insert(blk.end(), ikey.begin(), ikey.end());
                blk.insert(blk.end(), val.begin(), val.end());
            };
            auto finishBlock = [&](std::vector<uint8_t>& blk) { u32(blk, 0); u32(blk, 1); };
            std::vector<uint8_t> file;
            auto store = [&](const std::vector<uint8_t>& bytes, uint8_t type) {
                uint64_t off = file.size();
                file.insert(file.end(), bytes.begin(), bytes.end());
                file.push_back(type);
                u32(file, 0); // checksum (not verified)
                return std::make_pair(off, static_cast<uint64_t>(bytes.size()));
            };
            std::vector<uint8_t> b1, b2, idx, meta, snappy;
            entry(b1, "apple", 1, 1, "red");
            entry(b1, "banana", 2, 1, "yellow");
            finishBlock(b1);
            varint(snappy, b1.size()); // Snappy: the length, then one literal element
            snappy.push_back(static_cast<uint8_t>((b1.size() - 1) << 2));
            snappy.insert(snappy.end(), b1.begin(), b1.end());
            auto h1 = store(snappy, 1);
            entry(b2, "cherry", 3, 0, "");
            finishBlock(b2);
            auto h2 = store(b2, 0);
            for (const auto& [k, h] : { std::make_pair(std::string("banana"), h1), std::make_pair(std::string("cherry"), h2) }) {
                std::vector<uint8_t> hv;
                varint(hv, h.first);
                varint(hv, h.second);
                varint(idx, 0);
                varint(idx, k.size());
                varint(idx, hv.size());
                idx.insert(idx.end(), k.begin(), k.end());
                idx.insert(idx.end(), hv.begin(), hv.end());
            }
            finishBlock(idx);
            finishBlock(meta);
            auto hi = store(idx, 0);
            auto hm = store(meta, 0);
            size_t footer = file.size();
            varint(file, hm.first); varint(file, hm.second); varint(file, hi.first); varint(file, hi.second);
            while (file.size() < footer + 40) file.push_back(0);
            for (int i = 0; i < 8; ++i) file.push_back(static_cast<uint8_t>(0xDB4775248B80FB57ULL >> (8 * i)));
            std::wstring pSst = tmp.Write(L"000005.ldb", file);
            ParsedOfficeDocument dL;
            bool sstOk = SpreadsheetDocViewer::InspectOfficeFile(pSst, dL) && dL.valid && dL.sheets.size() == 2 &&
                         dL.sheets[0].rows.size() == 4 &&
                         dL.sheets[0].rows[1][0] == L"apple" && dL.sheets[0].rows[1][1] == L"Put" && dL.sheets[0].rows[1][2] == L"1" &&
                         dL.sheets[0].rows[1][3] == L"red" && dL.sheets[0].rows[2][3] == L"yellow" &&
                         dL.sheets[0].rows[3][0] == L"cherry" && dL.sheets[0].rows[3][1] == L"Delete" &&
                         SheetContains(dL, L"SST_Footer", L"2 in the index, 2 read");
            tc.Record(sstOk, L"DocsOffice.LevelDbSst.IndexDrivenSnappyAndPlainBlocks",
                      dL.sheets.empty() ? std::wstring(L"no sheets") : L"rows=" + std::to_wstring(dL.sheets[0].rows.size()));
        }

        // A table larger than the 32 MB a reader is handed (RocksDB writes 64 MB ones): footer, index and data block
        // all lie past that and are read from the file; the title does not claim only the start was read
        {
            std::vector<uint8_t> file(33u * 1024 * 1024, 0); // bytes no block handle points at
            auto varint = [](std::vector<uint8_t>& v, uint64_t x) {
                while (x >= 0x80) { v.push_back(static_cast<uint8_t>(x | 0x80)); x >>= 7; }
                v.push_back(static_cast<uint8_t>(x));
            };
            auto u32 = [](std::vector<uint8_t>& v, uint32_t x) { for (int i = 0; i < 4; ++i) v.push_back(static_cast<uint8_t>(x >> (8 * i))); };
            auto store = [&](const std::vector<uint8_t>& bytes) {
                uint64_t off = file.size();
                file.insert(file.end(), bytes.begin(), bytes.end());
                file.push_back(0); // stored plain
                u32(file, 0);
                return std::make_pair(off, static_cast<uint64_t>(bytes.size()));
            };
            std::string ikey = "zebra";
            for (int i = 0; i < 8; ++i) ikey.push_back(static_cast<char>(((9ull << 8) | 1ull) >> (8 * i)));
            std::vector<uint8_t> data, idx, meta;
            varint(data, 0); varint(data, ikey.size()); varint(data, 3);
            data.insert(data.end(), ikey.begin(), ikey.end());
            data.insert(data.end(), { 'f', 'a', 'r' });
            u32(data, 0); u32(data, 1);
            auto hd = store(data);
            std::vector<uint8_t> hv;
            varint(hv, hd.first); varint(hv, hd.second);
            varint(idx, 0); varint(idx, 5); varint(idx, hv.size());
            idx.insert(idx.end(), { 'z', 'e', 'b', 'r', 'a' });
            idx.insert(idx.end(), hv.begin(), hv.end());
            u32(idx, 0); u32(idx, 1);
            auto hi = store(idx);
            u32(meta, 0); u32(meta, 1);
            auto hm = store(meta);
            size_t footer = file.size();
            varint(file, hm.first); varint(file, hm.second); varint(file, hi.first); varint(file, hi.second);
            while (file.size() < footer + 40) file.push_back(0);
            for (int i = 0; i < 8; ++i) file.push_back(static_cast<uint8_t>(0xDB4775248B80FB57ULL >> (8 * i)));
            std::wstring pBigSst = tmp.Write(L"000042.ldb", file);
            file.clear();
            file.shrink_to_fit();
            ParsedOfficeDocument dBigSst;
            bool bigSstOk = SpreadsheetDocViewer::InspectOfficeFile(pBigSst, dBigSst) && dBigSst.valid && !dBigSst.sheets.empty() &&
                            dBigSst.sheets[0].rows.size() == 2 && dBigSst.sheets[0].rows[1][0] == L"zebra" &&
                            dBigSst.sheets[0].rows[1][3] == L"far" &&
                            dBigSst.formatTitle.find(L"only the first") == std::wstring::npos;
            DeleteFileW(pBigSst.c_str());
            tc.Record(bigSstOk, L"DocsOffice.LevelDbSst.Over32MbBlocksReadFromTheFile", dBigSst.formatTitle);
        }

        // A file larger than the 32 MB the in-memory document readers are given: the title says only its start was read
        {
            std::string big;
            big.reserve(34u * 1024 * 1024);
            for (int i = 0; big.size() < 33u * 1024 * 1024; ++i) {
                big += "{\"i\":" + std::to_string(i) + ",\"pad\":\"xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx\"}\n";
            }
            std::wstring pBig = tmp.Write(L"big.jsonl", std::vector<uint8_t>(big.begin(), big.end()));
            big.clear();
            big.shrink_to_fit();
            ParsedOfficeDocument dBig;
            bool bigOk = SpreadsheetDocViewer::InspectOfficeFile(pBig, dBig) && dBig.valid &&
                         dBig.formatTitle.find(L"only the first") != std::wstring::npos;
            DeleteFileW(pBig.c_str());
            tc.Record(bigOk, L"DocsOffice.ReadLimit.TitleSaysOnlyTheStartWasRead", dBig.formatTitle);
        }

        // A SQLite database larger than the 32 MB a reader is handed: the table whose pages lie past that is read
        // from the file itself, and the title does not claim that only the start was read
        {
            const uint32_t kPage = 4096, kRoot = 8500; // page 8500 starts past 33 MB
            std::vector<uint8_t> db(static_cast<size_t>(kRoot) * kPage, 0);
            std::memcpy(db.data(), "SQLite format 3\0", 16);
            PutU16BE(db.data() + 16, 4096);
            db[18] = 1; db[19] = 1; db[21] = 64; db[22] = 32; db[23] = 32;
            PutU32BE(db.data() + 28, kRoot);
            PutU32BE(db.data() + 44, 4);
            PutU32BE(db.data() + 56, 1);
            auto textCol = [](std::string_view t) -> std::pair<uint64_t, std::vector<uint8_t>> {
                return { 13ULL + 2ULL * t.size(), std::vector<uint8_t>(t.begin(), t.end()) };
            };
            std::vector<uint8_t> master = MakeSqliteRecord({ textCol("table"), textCol("far_away"), textCol("far_away"),
                { 2ULL, { static_cast<uint8_t>(kRoot >> 8), static_cast<uint8_t>(kRoot & 0xFFu) } },
                textCol("CREATE TABLE far_away (id INTEGER PRIMARY KEY, label TEXT)") });
            WriteSqliteLeafPageCells(db.data(), 100, { { 1, master } });
            std::vector<uint8_t> r0 = MakeSqliteRecord({ { 0ULL, {} }, textCol("north") });
            std::vector<uint8_t> r1 = MakeSqliteRecord({ { 0ULL, {} }, textCol("south") });
            WriteSqliteLeafPageCells(db.data() + static_cast<size_t>(kRoot - 1) * kPage, 0, { { 1, r0 }, { 2, r1 } });
            std::wstring pDb = tmp.Write(L"far.sqlite", db);
            db.clear();
            db.shrink_to_fit();
            ParsedOfficeDocument dDb;
            bool dbOk = SpreadsheetDocViewer::InspectOfficeFile(pDb, dDb) && dDb.valid;
            const SpreadsheetSheet* farSheet = nullptr; // ("far" is a macro in the Windows headers)
            for (const auto& sh : dDb.sheets) {
                if (sh.name == L"far_away") farSheet = &sh;
            }
            dbOk = dbOk && farSheet && farSheet->rows.size() == 3 && farSheet->rows[1].size() >= 2 &&
                   farSheet->rows[1][1] == L"north" && farSheet->rows[2][1] == L"south" &&
                   dDb.formatTitle.find(L"only the first") == std::wstring::npos;
            DeleteFileW(pDb.c_str());
            tc.Record(dbOk, L"DocsOffice.Sqlite.PagesPast32MbReadFromTheFile",
                      farSheet ? L"rows=" + std::to_wstring(farSheet->rows.size()) : std::wstring(L"no far_away sheet"));
        }

        tc.Record(sarifOk && cdxOk && spdxOk && tfOk, L"DocsOffice.SecOpsJson.SarifSbomTerraformParsedAsJson",
                  L"sarif=" + std::to_wstring(sarifOk) + L" sbom=" + std::to_wstring(cdxOk) + L"/" + std::to_wstring(spdxOk) +
                  L" tf=" + std::to_wstring(tfOk) + L" [" + cell(dS, 1, 4) + L"|" + cell(dT, 1, 0) + L"]");

        std::wstring repoOdt = tdDir + L"\\writer_document.odt";
        if (GetFileAttributesW(repoOdt.c_str()) != INVALID_FILE_ATTRIBUTES) {
            ParsedOfficeDocument repoOdtDoc;
            bool okRepo = SpreadsheetDocViewer::InspectOfficeFile(repoOdt, repoOdtDoc) &&
                          repoOdtDoc.valid &&
                          repoOdtDoc.formatTitle == L"OpenDocument Text (.odt)" &&
                          !DocContains(repoOdtDoc, L"Empty Word document") &&
                          !repoOdtDoc.paragraphs.empty();
            tc.Record(okRepo, L"DocsOffice.TestData.WriterDocumentOdt");
        }

        // B. Microsoft Access (.accdb Jet4/ACE & .mdb Jet3.5) — MSysObjects + TDEF + Typed DATA Rows + Null Bitmap
        std::wstring accA = tmp.Write(L"plant_a.accdb",
            BuildJet4AceAccdb("Sensors", 501, 73.25, "BoilerRoom_North", 9100, 502, -14.5, "ChillerBay_West"));
        std::wstring accB = tmp.Write(L"warehouse_b.accdb",
            BuildJet4AceAccdb("Inventory", 801, 1499.75, "Aisle_Alpha", 4200, 802, 24.5, "LoadingDock_South"));
        std::wstring mdbC = tmp.Write(L"legacy97.mdb",
            BuildJet35Mdb("LegacyParts", 309, "brass_valve_97"));

        // 1-page header-only .accdb with zero TDEF pages must strictly fail
        std::vector<uint8_t> hdrOnlyAccdb(4096, 0);
        hdrOnlyAccdb[1] = 0x01u;
        std::memcpy(hdrOnlyAccdb.data() + 4, "Standard ACE DB", 15);
        PutU32LE(hdrOnlyAccdb.data() + 0x14, 2u);
        std::wstring accHdrOnly = tmp.Write(L"header_only.accdb", hdrOnlyAccdb);
        std::wstring accBad = tmp.Write(L"bad.accdb", kGarbage);

        ParsedOfficeDocument acDocA, acDocB, mdbDocC;
        bool accOk = SpreadsheetDocViewer::InspectOfficeFile(accA, acDocA) &&
                     SpreadsheetDocViewer::InspectOfficeFile(accB, acDocB) &&
                     SpreadsheetDocViewer::InspectOfficeFile(mdbC, mdbDocC) &&
                     acDocA.valid && acDocB.valid && mdbDocC.valid &&
                     SheetContains(acDocA, L"Sensors", L"501") &&
                     SheetContains(acDocA, L"Sensors", L"73.25") &&
                     SheetContains(acDocA, L"Sensors", L"TRUE") &&
                     SheetContains(acDocA, L"Sensors", L"FALSE") &&
                     SheetContains(acDocA, L"Sensors", L"BoilerRoom_North") &&
                     SheetContains(acDocA, L"Sensors", L"9100") &&
                     SheetContains(acDocA, L"Sensors", L"NULL") &&
                     SheetContains(acDocB, L"Inventory", L"Aisle_Alpha") &&
                     SheetContains(acDocB, L"Inventory", L"1499.75") &&
                     SheetContains(mdbDocC, L"LegacyParts", L"309") &&
                     SheetContains(mdbDocC, L"LegacyParts", L"brass_valve_97") &&
                     HashParsedDoc(acDocA) != HashParsedDoc(acDocB) &&
                     InspectFails(accHdrOnly) && InspectFails(accBad);
        tc.Record(accOk, L"DocsOffice.AccessDb.Jet4AceAndJet3TdefDataPages");

        // C. Mapbox MBTiles (.mbtiles) — Real SQLite3 B-Tree metadata + tiles Tables + TMS Geo Bounds
        std::wstring mbA = tmp.Write(L"prague.mbtiles",
            BuildMbTilesDb("Prague_Basemap", "pbf", "14.22,49.94,14.70,50.18", "14.42,50.08,11", 8, 138, 168, 8, 138, 169));
        std::wstring mbB = tmp.Write(L"tokyo_tms_derived.mbtiles",
            BuildMbTilesDb("Tokyo_Harbor_Raster", "png", "", "", 8, 227, 155, 8, 227, 156));
        std::wstring mbNonMbtiles = tmp.Write(L"not_map.mbtiles",
            BuildSqliteBtreeDb("thermocouples", "probe_1", 21.0, "probe_2", 22.0));
        std::wstring mbBad = tmp.Write(L"bad.mbtiles", kGarbage);

        ParsedOfficeDocument mbDocA, mbDocB;
        bool mbOk = SpreadsheetDocViewer::InspectOfficeFile(mbA, mbDocA) &&
                    SpreadsheetDocViewer::InspectOfficeFile(mbB, mbDocB) &&
                    mbDocA.valid && mbDocB.valid &&
                    mbDocA.hasGeoTrack && mbDocB.hasGeoTrack &&
                    !mbDocA.geoPoints.empty() && !mbDocB.geoPoints.empty() &&
                    std::fabs(mbDocA.geoPoints[0].lat - 49.94) < 1e-3 &&
                    std::fabs(mbDocA.geoPoints[0].lon - 14.22) < 1e-3 &&
                    mbDocB.geoPoints[0].lon > 130.0 && // Derived from TMS tile x=227 at z=8 (~139.2E Tokyo)
                    SheetContains(mbDocA, L"metadata", L"Prague_Basemap") &&
                    SheetContains(mbDocA, L"tiles", L"138") &&
                    SheetContains(mbDocB, L"metadata", L"Tokyo_Harbor_Raster") &&
                    SheetContains(mbDocB, L"tiles", L"227") &&
                    HashParsedDoc(mbDocA) != HashParsedDoc(mbDocB) &&
                    InspectFails(mbNonMbtiles) && InspectFails(mbBad);
        tc.Record(mbOk, L"DocsOffice.MbTiles.SqliteBTreeMetadataAndTiles");
    }

    // ------------------------------------------------------------------------
    // 14. Group D Batch 2: ECMA-376 Excel (.xlsx) & OASIS Calc (.ods)
    // ------------------------------------------------------------------------
    {
        auto strBytes = [](std::string_view sv) -> std::vector<uint8_t> {
            return std::vector<uint8_t>(reinterpret_cast<const uint8_t*>(sv.data()),
                                        reinterpret_cast<const uint8_t*>(sv.data()) + sv.size());
        };

        // A. ECMA-376 OpenXML (.xlsx): custom workbook.xml.rels paths, <rPh> furigana stripping,
        //    styles.xml built-in + custom Date / Percent formats, 1900 vs date1904="1" serials,
        //    t="b", t="str", t="e", t="d", t="inlineStr" multi-<r><t>, formula <f> fallback, sparse rows/cols.
        const std::string wbRelsA =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
            "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
            "<Relationship Id=\"rIdRev\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/revenue_q4.xml\"/>"
            "<Relationship Id=\"rIdOps\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"/xl/worksheets/ops_2026.xml\"/>"
            "<Relationship Id=\"rIdSS\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/sharedStrings\" Target=\"sharedStrings.xml\"/>"
            "<Relationship Id=\"rIdSt\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>"
            "</Relationships>";

        const std::string wbXmlA =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
            "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
            "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
            "<workbookPr date1904=\"0\"/>"
            "<sheets>"
            "<sheet name=\"Q4 &amp; Revenue\" sheetId=\"1\" r:id=\"rIdRev\"/>"
            "<x:sheet r:id=\"rIdOps\" sheetId=\"2\" name=\"Ops_2026\"/>"
            "</sheets>"
            "</workbook>";

        // Shared string 0 has East Asian <rPh> furigana ("トウキョウ" = \xE3\x83\x88\xE3\x82\xA6\xE3\x82\xAD\xE3\x83\xA7\xE3\x82\xA6)
        // which MUST be stripped before concatenating <t> runs!
        const std::string sharedStringsA =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
            "<sst xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" count=\"2\" uniqueCount=\"2\">"
            "<si><t>Tokyo </t><t>HQ</t><rPh sb=\"0\" eb=\"5\"><t>\xE3\x83\x88\xE3\x82\xA6\xE3\x82\xAD\xE3\x83\xA7\xE3\x82\xA6</t></rPh></si>"
            "<si><r><t>Ops&#10;Ready &amp; &#x2605;</t></r></si>"
            "</sst>";

        const std::string stylesXmlA =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
            "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
            "<numFmts count=\"2\">"
            "<numFmt numFmtId=\"164\" formatCode=\"[$-409]yyyy\\-mm\\-dd;@\"/>"
            "<numFmt numFmtId=\"165\" formatCode=\"0.0%\"/>"
            "</numFmts>"
            "<cellXfs count=\"5\">"
            "<xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/>"
            "<xf numFmtId=\"14\" fontId=\"0\" fillId=\"0\" borderId=\"0\" applyNumberFormat=\"1\"/>"
            "<xf numFmtId=\"164\" fontId=\"0\" fillId=\"0\" borderId=\"0\" applyNumberFormat=\"1\"/>"
            "<xf numFmtId=\"10\" fontId=\"0\" fillId=\"0\" borderId=\"0\" applyNumberFormat=\"1\"/>"
            "<xf numFmtId=\"165\" fontId=\"0\" fillId=\"0\" borderId=\"0\" applyNumberFormat=\"1\"/>"
            "</cellXfs>"
            "</styleSheet>";

        // 45658 in 1900 date system == 2025-01-01; 60 == 1900-02-29 (Lotus leap-day compatibility)
        const std::string sheetRevXml =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
            "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
            "<sheetData>"
            "<row r=\"1\">"
            "<c r=\"A1\" t=\"s\"><v>0</v></c>"
            "<c r=\"B1\" s=\"1\"><v>45658</v></c>"
            "<c r=\"C1\" s=\"2\"><v>60</v></c>"
            "<c r=\"D1\" s=\"3\"><v>0.425</v></c>"
            "<c r=\"E1\" s=\"4\"><v>0.875</v></c>"
            "</row>"
            "<row r=\"4\">"
            "<c r=\"A4\" t=\"b\"><v>1</v></c>"
            "<c r=\"B4\" t=\"str\"><v>CachedFormula_OK</v></c>"
            "<c r=\"C4\" t=\"inlineStr\"><is><r><t>Multi</t></r><r><t>Run_Inline</t></r><rPh><t>FURIGANA_NOPE</t></rPh></is></c>"
            "<c r=\"D4\" t=\"e\"><v>#DIV/0!</v></c>"
            "<c r=\"F4\"><f>SUM(D1:E1)</f></c>"
            "</row>"
            "</sheetData>"
            "</worksheet>";

        const std::string sheetOpsXml =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
            "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
            "<sheetData>"
            "<row r=\"1\">"
            "<c r=\"A1\" t=\"s\"><v>1</v></c>"
            "<c r=\"B1\" t=\"d\"><v>2026-05-20</v></c>"
            "</row>"
            "</sheetData>"
            "</worksheet>";

        std::wstring xlsxPathA = tmp.Write(L"custom_rels_a.xlsx", MakeZipStoreArchive({
            { "xl/_rels/workbook.xml.rels", strBytes(wbRelsA) },
            { "xl/workbook.xml",            strBytes(wbXmlA) },
            { "xl/sharedStrings.xml",       strBytes(sharedStringsA) },
            { "xl/styles.xml",              strBytes(stylesXmlA) },
            { "xl/worksheets/revenue_q4.xml", strBytes(sheetRevXml) },
            { "xl/worksheets/ops_2026.xml",   strBytes(sheetOpsXml) },
        }));

        // Workbook B uses date1904="1" (serial 0 == 1904-01-01, serial 44196 == 2025-01-01) and numFmtId=9 (0%)
        const std::string wbRelsB =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
            "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
            "<Relationship Id=\"rIdMac\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/mac_1904.xml\"/>"
            "<Relationship Id=\"rIdSt\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>"
            "</Relationships>";
        const std::string wbXmlB =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
            "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
            "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
            "<workbookPr date1904=\"1\"/>"
            "<sheets><sheet name=\"Mac1904\" sheetId=\"1\" r:id=\"rIdMac\"/></sheets>"
            "</workbook>";
        const std::string stylesXmlB =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
            "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
            "<cellXfs count=\"3\">"
            "<xf numFmtId=\"0\"/><xf numFmtId=\"14\" applyNumberFormat=\"1\"/><xf numFmtId=\"9\" applyNumberFormat=\"1\"/>"
            "</cellXfs></styleSheet>";
        const std::string sheetMacXml =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
            "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
            "<sheetData><row r=\"1\">"
            "<c r=\"A1\" s=\"1\"><v>0</v></c>"
            "<c r=\"B1\" s=\"1\"><v>44196</v></c>"
            "<c r=\"C1\" t=\"b\"><v>0</v></c>"
            "<c r=\"D1\" s=\"2\"><v>0.75</v></c>"
            "</row></sheetData></worksheet>";

        std::wstring xlsxPathB = tmp.Write(L"date1904_b.xlsx", MakeZipStoreArchive({
            { "xl/_rels/workbook.xml.rels", strBytes(wbRelsB) },
            { "xl/workbook.xml",            strBytes(wbXmlB) },
            { "xl/styles.xml",              strBytes(stylesXmlB) },
            { "xl/worksheets/mac_1904.xml", strBytes(sheetMacXml) },
        }));

        std::wstring xlsxBad = tmp.Write(L"bad.xlsx", kGarbage);
        std::wstring xlsxWrongZip = tmp.Write(L"unrelated.xlsx", MakeZipStoreArchive({
            { "readme.txt", strBytes("Not an OpenXML workbook") }
        }));

        ParsedOfficeDocument xDocA, xDocB;
        bool xlsxOk = SpreadsheetDocViewer::InspectOfficeFile(xlsxPathA, xDocA) &&
                      SpreadsheetDocViewer::InspectOfficeFile(xlsxPathB, xDocB) &&
                      xDocA.valid && xDocB.valid &&
                      xDocA.sheets.size() == 2 &&
                      xDocA.sheets[0].name == L"Q4 & Revenue" &&
                      xDocA.sheets[1].name == L"Ops_2026" &&
                      xDocA.sheets[0].rows.size() == 4 && // row 1 + 2 gap rows (r=2,3) + row 4
                      xDocA.sheets[0].rows[0].size() == 5 &&
                      xDocA.sheets[0].rows[0][0] == L"Tokyo HQ" &&
                      !DocContains(xDocA, L"\x30C8\x30A6\x30AD\x30E7\x30A6") &&
                      !DocContains(xDocA, L"FURIGANA_NOPE") &&
                      xDocA.sheets[0].rows[0][1] == L"2025-01-01" &&
                      xDocA.sheets[0].rows[0][2] == L"1900-02-29" &&
                      xDocA.sheets[0].rows[0][3] == L"42.50%" &&
                      xDocA.sheets[0].rows[0][4] == L"87.5%" &&
                      xDocA.sheets[0].rows[3].size() == 6 &&
                      xDocA.sheets[0].rows[3][0] == L"TRUE" &&
                      xDocA.sheets[0].rows[3][1] == L"CachedFormula_OK" &&
                      xDocA.sheets[0].rows[3][2] == L"MultiRun_Inline" &&
                      xDocA.sheets[0].rows[3][3] == L"#DIV/0!" &&
                      xDocA.sheets[0].rows[3][4].empty() &&
                      xDocA.sheets[0].rows[3][5] == L"=SUM(D1:E1)" &&
                      SheetContains(xDocA, L"Ops_2026", L"Ops\nReady & \x2605") &&
                      SheetContains(xDocA, L"Ops_2026", L"2026-05-20") &&
                      xDocB.sheets.size() == 1 &&
                      xDocB.sheets[0].rows[0][0] == L"1904-01-01" &&
                      xDocB.sheets[0].rows[0][1] == L"2025-01-01" &&
                      xDocB.sheets[0].rows[0][2] == L"FALSE" &&
                      xDocB.sheets[0].rows[0][3] == L"75%" &&
                      HashParsedDoc(xDocA) != HashParsedDoc(xDocB) &&
                      InspectFails(xlsxBad) && InspectFails(xlsxWrongZip);
        tc.Record(xlsxOk, L"DocsOffice.ExcelXlsx.RelsFuriganaStyles1904AndCellTypes");

        // B. OASIS OpenDocument Spreadsheet (.ods): 1024 trailing empty column guard, 1048575 trailing empty row guard,
        //    number-columns-repeated gap & value repeat, covered-table-cell alignment, <text:s text:c="3"/>, multi-<text:p>,
        //    office:value / office:boolean-value fallbacks, and corrupt/wrong-mimetype ZIP rejection.
        const std::string odsMime = "application/vnd.oasis.opendocument.spreadsheet";
        const std::string odsXmlA =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
            "<office:document-content xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" "
            "xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\" "
            "xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\">"
            "<office:body><office:spreadsheet>"
            "<table:table table:name=\"Calc_Matrix\">"
            "<table:table-row>"
            "<table:table-cell office:value-type=\"string\"><text:p>Item<text:s text:c=\"3\"/>Code</text:p></table:table-cell>"
            "<table:covered-table-cell table:number-columns-repeated=\"2\"/>"
            "<table:table-cell office:value-type=\"string\"><text:p>Alpha</text:p><text:p>Beta</text:p></table:table-cell>"
            "<table:table-cell table:number-columns-repeated=\"1024\"/>"
            "</table:table-row>"
            "<table:table-row table:number-rows-repeated=\"2\">"
            "<table:table-cell table:number-columns-repeated=\"1024\"/>"
            "</table:table-row>"
            "<table:table-row>"
            "<table:table-cell table:number-columns-repeated=\"2\" office:value-type=\"string\"><text:p>REP</text:p></table:table-cell>"
            "<table:table-cell table:number-columns-repeated=\"2\"/>"
            "<table:table-cell office:value-type=\"float\" office:value=\"98.75\"/>"
            "<table:table-cell office:value-type=\"boolean\" office:boolean-value=\"true\"/>"
            "<table:table-cell table:number-columns-repeated=\"1024\"/>"
            "</table:table-row>"
            "<table:table-row table:number-rows-repeated=\"1048572\">"
            "<table:table-cell table:number-columns-repeated=\"1024\"/>"
            "</table:table-row>"
            "</table:table>"
            "</office:spreadsheet></office:body></office:document-content>";

        const std::string odsXmlB =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
            "<office:document-content xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" "
            "xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\" "
            "xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\">"
            "<office:body><office:spreadsheet>"
            "<table:table table:name=\"Lab_Summary\">"
            "<table:table-row>"
            "<table:table-cell office:value-type=\"date\" office:date-value=\"2026-09-01\"/>"
            "<table:table-cell office:value-type=\"string\"><text:p>Calibrated</text:p></table:table-cell>"
            "<table:table-cell table:number-columns-repeated=\"1024\"/>"
            "</table:table-row>"
            "<table:table-row table:number-rows-repeated=\"1048575\"/>"
            "</table:table>"
            "</office:spreadsheet></office:body></office:document-content>";

        std::wstring odsPathA = tmp.Write(L"matrix_a.ods", MakeZipStoreArchive({
            { "mimetype",    strBytes(odsMime) },
            { "content.xml", strBytes(odsXmlA) },
        }));
        std::wstring odsPathB = tmp.Write(L"summary_b.ods", MakeZipStoreArchive({
            { "mimetype",    strBytes(odsMime) },
            { "content.xml", strBytes(odsXmlB) },
        }));
        std::wstring odsBad = tmp.Write(L"bad.ods", kGarbage);
        std::wstring odsWrongMime = tmp.Write(L"wrong_mime.ods", MakeZipStoreArchive({
            { "mimetype",    strBytes("application/epub+zip") },
            { "content.xml", strBytes(odsXmlA) },
        }));

        ParsedOfficeDocument oDocA, oDocB;
        bool odsOk = SpreadsheetDocViewer::InspectOfficeFile(odsPathA, oDocA) &&
                     SpreadsheetDocViewer::InspectOfficeFile(odsPathB, oDocB) &&
                     oDocA.valid && oDocB.valid &&
                     oDocA.formatTitle == L"OpenDocument Spreadsheet (.ods)" &&
                     oDocA.sheets.size() == 1 &&
                     oDocA.sheets[0].name == L"Calc_Matrix" &&
                     oDocA.sheets[0].rows.size() == 4 && // Trailing 1048572 empty rows NOT materialized!
                     oDocA.sheets[0].maxCols == 6 &&     // Trailing 1024 empty cols NOT materialized!
                     oDocA.sheets[0].rows[0].size() == 4 &&
                     oDocA.sheets[0].rows[0][0] == L"Item   Code" &&
                     oDocA.sheets[0].rows[0][1].empty() &&
                     oDocA.sheets[0].rows[0][2].empty() &&
                     oDocA.sheets[0].rows[0][3] == L"Alpha\nBeta" &&
                     oDocA.sheets[0].rows[1].empty() &&
                     oDocA.sheets[0].rows[2].empty() &&
                     oDocA.sheets[0].rows[3].size() == 6 &&
                     oDocA.sheets[0].rows[3][0] == L"REP" &&
                     oDocA.sheets[0].rows[3][1] == L"REP" &&
                     oDocA.sheets[0].rows[3][2].empty() &&
                     oDocA.sheets[0].rows[3][3].empty() &&
                     oDocA.sheets[0].rows[3][4] == L"98.75" &&
                     oDocA.sheets[0].rows[3][5] == L"TRUE" &&
                     SheetContains(oDocB, L"Lab_Summary", L"2026-09-01") &&
                     SheetContains(oDocB, L"Lab_Summary", L"Calibrated") &&
                     HashParsedDoc(oDocA) != HashParsedDoc(oDocB) &&
                     InspectFails(odsBad) && InspectFails(odsWrongMime);
        tc.Record(odsOk, L"DocsOffice.CalcOds.TrailingRepeatGuardsCoveredCellsAndRichText");
    }

    // ------------------------------------------------------------------------
    // 15. AI Model Inspector (.onnx, .gguf, .safetensors) & Legacy Office OLE2 (.doc, .dot, .ppt, .pps)
    // ------------------------------------------------------------------------
    {
        // A. AI Model Inspector (FileContentPane::InspectAiModelFile + SpreadsheetDocViewer::InspectOfficeFile)
        // 1) .onnx positive + anti-cheat ASCII-scraper / invalid-wiretype negative tests
        std::wstring onnxPath = tmp.Write(L"stage15_matmul.onnx", BuildOnnxModel("TransformerBlock0", "MatMul", 0.25f, -0.75f));
        std::string fakeOnnxAscii = "Conv MatMul Relu Softmax BatchNormalization TorchExport";
        std::wstring onnxAsciiCheat = tmp.Write(L"ascii_cheat.onnx",
            std::vector<uint8_t>(fakeOnnxAscii.begin(), fakeOnnxAscii.end()));
        std::vector<uint8_t> onnxBadWire = { 0x0E, 0x01, 0x0F, 0xFF, 0x3E, 0x12 }; // illegal wire types 6 & 7
        std::wstring onnxWireBadPath = tmp.Write(L"bad_wire.onnx", onnxBadWire);

        auto onnxInfo = FileContentPane::InspectAiModelFile(onnxPath, L".onnx");
        auto onnxCheatInfo = FileContentPane::InspectAiModelFile(onnxAsciiCheat, L".onnx");
        auto onnxWireBadInfo = FileContentPane::InspectAiModelFile(onnxWireBadPath, L".onnx");

        // 2) .gguf v3 with STRING, UINT32, FLOAT32, BOOL, recursive ARRAY (tokenizer) + quantized Q4_K & F32 tensor table
        auto buildGgufV3 = []() {
            std::vector<uint8_t> g;
            auto putGgufStr = [&](std::string_view s) {
                AppendU64LE(g, s.size());
                AppendStr(g, s);
            };
            AppendStr(g, "GGUF");
            AppendU32LE(g, 3); // v3
            AppendU64LE(g, 2); // 2 tensors
            AppendU64LE(g, 7); // 7 KV entries

            // KV 1: general.architecture = "llama" (STRING=8)
            putGgufStr("general.architecture"); AppendU32LE(g, 8); putGgufStr("llama");
            // KV 2: general.name = "TinyLlama-Stage15" (STRING=8)
            putGgufStr("general.name"); AppendU32LE(g, 8); putGgufStr("TinyLlama-Stage15");
            // KV 3: llama.context_length = 8192 (UINT32=4)
            putGgufStr("llama.context_length"); AppendU32LE(g, 4); AppendU32LE(g, 8192);
            // KV 4: llama.rope.freq_base = 10000.0f (FLOAT32=6)
            putGgufStr("llama.rope.freq_base"); AppendU32LE(g, 6); AppendF32LE(g, 10000.0f);
            // KV 5: tokenizer.ggml.add_bos_token = true (BOOL=7)
            putGgufStr("tokenizer.ggml.add_bos_token"); AppendU32LE(g, 7); AppendU8(g, 1);
            // KV 6: tokenizer.ggml.tokens = ["<unk>", "<s>", "</s>", "hello"] (ARRAY=9 of STRING=8)
            putGgufStr("tokenizer.ggml.tokens"); AppendU32LE(g, 9); AppendU32LE(g, 8); AppendU64LE(g, 4);
            putGgufStr("<unk>"); putGgufStr("<s>"); putGgufStr("</s>"); putGgufStr("hello");
            // KV 7: tokenizer.chat_template, a long string (real templates run to kilobytes)
            std::string tmpl = "{% for message in messages %}";
            while (tmpl.size() < 1500) tmpl += "{{ message['role'] }}: {{ message['content'] }} ";
            tmpl += "END_OF_TEMPLATE_MARKER";
            putGgufStr("tokenizer.chat_template"); AppendU32LE(g, 8); putGgufStr(tmpl);

            // Tensor 0: blk.0.attn_q.weight, 2D [64, 64] = 4096 params, Q4_K (12) -> 4096/256 * 144 = 2304 B
            putGgufStr("blk.0.attn_q.weight");
            AppendU32LE(g, 2);
            AppendU64LE(g, 64); AppendU64LE(g, 64);
            AppendU32LE(g, 12); // Q4_K
            AppendU64LE(g, 0);

            // Tensor 1: output_norm.weight, 1D [64] = 64 params, F32 (0) -> 256 B
            putGgufStr("output_norm.weight");
            AppendU32LE(g, 1);
            AppendU64LE(g, 64);
            AppendU32LE(g, 0); // F32
            AppendU64LE(g, 2304);

            while ((g.size() % 32u) != 0) AppendU8(g, 0);
            g.insert(g.end(), 2304 + 256, 0x3Cu);
            return g;
        };
        std::wstring ggufPath = tmp.Write(L"tinyllama_q4k.gguf", buildGgufV3());
        // Truncated/scraped GGUF cheat: "GGUF" + v3 + claims 4 KVs + raw "llama" string without valid KV table
        std::vector<uint8_t> ggufCheat;
        AppendStr(ggufCheat, "GGUF"); AppendU32LE(ggufCheat, 3); AppendU64LE(ggufCheat, 1); AppendU64LE(ggufCheat, 4);
        AppendStr(ggufCheat, "llama\0qwen2\0mistral\0");
        std::wstring ggufCheatPath = tmp.Write(L"cheat_scan.gguf", ggufCheat);

        auto ggufInfo = FileContentPane::InspectAiModelFile(ggufPath, L".gguf");
        auto ggufCheatInfo = FileContentPane::InspectAiModelFile(ggufCheatPath, L".gguf");
        ParsedOfficeDocument ggufDoc;
        bool ggufOfficeOk = SpreadsheetDocViewer::InspectOfficeFile(ggufPath, ggufDoc);

        // 3) .safetensors positive + forged out-of-bounds data_offsets negative test
        auto buildSafeTensors = [](uint64_t claimedEndOffset, size_t payloadBytes) {
            std::string hdr =
                "{\"__metadata__\":{\"format\":\"pt\",\"modelspec.title\":\"FluxAdapterV2\"},"
                "\"lora.down.weight\":{\"dtype\":\"F32\",\"shape\":[2,2],\"data_offsets\":[0,16]},"
                "\"lora.alpha\":{\"dtype\":\"BF16\",\"shape\":[2],\"data_offsets\":[16," + std::to_string(claimedEndOffset) + "]}}";
            std::vector<uint8_t> st;
            AppendU64LE(st, hdr.size());
            AppendStr(st, hdr);
            st.insert(st.end(), payloadBytes, 0x3Fu);
            return st;
        };
        std::wstring stGoodPath = tmp.Write(L"flux_lora.safetensors", buildSafeTensors(20, 20));
        std::wstring stForgedPath = tmp.Write(L"forged_oob.safetensors", buildSafeTensors(4096, 20));

        auto stInfo = FileContentPane::InspectAiModelFile(stGoodPath, L".safetensors");
        auto stForgedInfo = FileContentPane::InspectAiModelFile(stForgedPath, L".safetensors");
        ParsedOfficeDocument stDoc;
        bool stOfficeOk = SpreadsheetDocViewer::InspectOfficeFile(stGoodPath, stDoc);

        // 4) >32 MB streaming regression check (sparse 40 MB .safetensors file — must succeed in both views)
        std::string bigHdr =
            "{\"__metadata__\":{\"modelspec.title\":\"Sparse40MBModel\"},"
            "\"big.weight\":{\"dtype\":\"F32\",\"shape\":[1024,10240],\"data_offsets\":[0,41943040]}}";
        std::vector<uint8_t> bigPrefix;
        AppendU64LE(bigPrefix, bigHdr.size());
        AppendStr(bigPrefix, bigHdr);
        AppendF32LE(bigPrefix, 1.5f);
        AppendF32LE(bigPrefix, -2.25f);
        std::wstring stLargePath = tmp.Write(L"sparse_40mb.safetensors", bigPrefix);
        bool sparseCreated = false;
        {
            HANDLE hSparse = CreateFileW(stLargePath.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                         nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hSparse != INVALID_HANDLE_VALUE) {
                DWORD bytesRet = 0;
                constexpr DWORD kFsctlSetSparse = 0x000900C4u;
                DeviceIoControl(hSparse, kFsctlSetSparse, nullptr, 0, nullptr, 0, &bytesRet, nullptr);
                LARGE_INTEGER targetEnd{};
                targetEnd.QuadPart = static_cast<LONGLONG>(8ULL + bigHdr.size() + 41943040ULL);
                if (SetFilePointerEx(hSparse, targetEnd, nullptr, FILE_BEGIN) && SetEndOfFile(hSparse)) {
                    sparseCreated = true;
                }
                CloseHandle(hSparse);
            }
        }
        auto stLargeInfo = FileContentPane::InspectAiModelFile(stLargePath, L".safetensors");
        ParsedOfficeDocument stLargeDoc;
        bool stLargeOfficeOk = sparseCreated && SpreadsheetDocViewer::InspectOfficeFile(stLargePath, stLargeDoc);

        bool aiOk =
            onnxInfo.valid && !onnxInfo.tensors.empty() && onnxInfo.totalParameters >= 2 &&
            onnxInfo.precisionSummary.find(L"FLOAT32") != std::wstring::npos &&
            !onnxCheatInfo.valid && !onnxWireBadInfo.valid &&
            InspectFails(onnxAsciiCheat) && InspectFails(onnxWireBadPath) &&
            ggufInfo.valid && ggufInfo.arch == L"llama" && ggufInfo.modelTitle == L"TinyLlama-Stage15" &&
            ggufInfo.contextLength == L"8192" && ggufInfo.tensorCount == 2 && ggufInfo.totalParameters == 4160 &&
            ggufInfo.tensors.size() == 2 &&
            ggufInfo.precisionSummary.find(L"Q4_K") != std::wstring::npos &&
            !ggufCheatInfo.valid && InspectFails(ggufCheatPath) &&
            ggufOfficeOk && ggufDoc.valid &&
            SheetContains(ggufDoc, L"GGUF_Metadata", L"TinyLlama-Stage15") &&
            SheetContains(ggufDoc, L"GGUF_Metadata", L"END_OF_TEMPLATE_MARKER") &&
            SheetContains(ggufDoc, L"GGUF_Tensors", L"blk.0.attn_q.weight") &&
            stInfo.valid && stInfo.modelTitle == L"FluxAdapterV2" &&
            stInfo.tensorCount == 2 && stInfo.totalParameters == 6 && stInfo.tensors.size() == 2 &&
            stInfo.precisionSummary.find(L"BF16") != std::wstring::npos &&
            !stForgedInfo.valid && InspectFails(stForgedPath) &&
            stOfficeOk && stDoc.valid &&
            SheetContains(stDoc, L"SafeTensors_Metadata", L"FluxAdapterV2") &&
            SheetContains(stDoc, L"SafeTensors_Tensors", L"lora.down.weight") &&
            sparseCreated && stLargeInfo.valid && stLargeInfo.totalParameters == 10485760ULL &&
            stLargeOfficeOk && stLargeDoc.valid &&
            SheetContains(stLargeDoc, L"SafeTensors_Metadata", L"Sparse40MBModel") &&
            SheetContains(stLargeDoc, L"SafeTensors_Tensors", L"1.5");
        tc.Record(aiOk, L"DocsOffice.AiModels.OnnxGgufSafetensorsAndNegativeGuards");

        // B. Legacy Microsoft Word (.doc/.dot [MS-DOC] Clx Piece Table) & PowerPoint (.ppt/.pps [MS-PPT] Record Tree + Escher)
        auto buildWord97Doc = [](bool encryptedFlag) {
            // Piece 0 (CP1252 compressed): "Executive \x93Smart\x94 Summary \x97 Q4\r"
            const std::string p0 = "Executive \x93" "Smart\x94" " Summary \x97" " Q4\r";
            // Piece 1 (UTF-16LE uncompressed): L"Portal: \x0013HYPERLINK \"https://corp.local\"\x0014VisiblePortalLink\x0015\r"
            const std::wstring p1 = L"Portal: \x0013" L"HYPERLINK \"https://corp.local\"\x0014" L"VisiblePortalLink\x0015\r";
            // Piece 2 (CP1252 compressed Word table): "Metric\x07Target\x07\x07Latency\x0712 ms\x07\x07"
            const std::string p2 = "Metric\x07" "Target\x07\x07" "Latency\x07" "12 ms\x07\x07";

            const uint32_t ccp0 = static_cast<uint32_t>(p0.size());
            const uint32_t ccp1 = static_cast<uint32_t>(p1.size());
            const uint32_t ccp2 = static_cast<uint32_t>(p2.size());
            const uint32_t ccpTotal = ccp0 + ccp1 + ccp2;

            // WordDocument stream: 1024B FIB header + piece data at 1024+
            std::vector<uint8_t> wdoc(1024, 0);
            const uint32_t off0 = static_cast<uint32_t>(wdoc.size());
            AppendStr(wdoc, p0);
            if ((wdoc.size() & 1u) != 0) AppendU8(wdoc, 0);
            const uint32_t off1 = static_cast<uint32_t>(wdoc.size());
            for (wchar_t ch : p1) AppendU16LE(wdoc, static_cast<uint16_t>(ch));
            const uint32_t off2 = static_cast<uint32_t>(wdoc.size());
            AppendStr(wdoc, p2);

            // 1Table stream: Clx = optional RgPrc (0x01, cb=2) + Pcdt (0x02, lcb=40)
            std::vector<uint8_t> tbl;
            AppendU8(tbl, 0x01u); AppendU16LE(tbl, 2); AppendU8(tbl, 0); AppendU8(tbl, 0);
            AppendU8(tbl, 0x02u);
            // PlcPcd for 3 pieces: 4 * u32 aCP (16B) + 3 * 8B Pcd (24B) = 40B
            AppendU32LE(tbl, 40);
            AppendU32LE(tbl, 0);
            AppendU32LE(tbl, ccp0);
            AppendU32LE(tbl, ccp0 + ccp1);
            AppendU32LE(tbl, ccpTotal);
            auto appendPcd = [&](uint32_t fcEncoded) {
                AppendU16LE(tbl, 0);
                AppendU32LE(tbl, fcEncoded);
                AppendU16LE(tbl, 0);
            };
            appendPcd((off0 * 2u) | 0x40000000u); // CP1252 compressed
            appendPcd(off1);                      // UTF-16LE uncompressed
            appendPcd((off2 * 2u) | 0x40000000u); // CP1252 compressed

            // Populate [MS-DOC] §2.5.2 FIB: FibBase(32) + csw(14 -> 28B) + cslw(22 -> 88B) + cbRgFcLcb(93 -> 744B)
            PutU16LE(wdoc.data() + 0, 0xA5ECu); // wIdent (Word 97-2003)
            PutU16LE(wdoc.data() + 2, 0x00C1u); // nFib
            uint16_t flags = 0x0200u;           // fWhichTblStm = 1 ("1Table")
            if (encryptedFlag) flags |= 0x0100u;// fEncrypted
            PutU16LE(wdoc.data() + 10, flags);
            PutU16LE(wdoc.data() + 32, 14);     // csw = 14 -> FibRgLw97 starts at 34 + 28 = 62
            PutU16LE(wdoc.data() + 62, 22);     // cslw = 22 -> ccpText at 64 + 3*4 = 76; cbRgFcLcb at 64 + 88 = 152
            PutU32LE(wdoc.data() + 76, ccpTotal);
            PutU16LE(wdoc.data() + 152, 93);    // FibRgFcLcb starts at 154; fcClx is pair #33 at 154 + 33*8 = 418
            PutU32LE(wdoc.data() + 418, 0);
            PutU32LE(wdoc.data() + 422, static_cast<uint32_t>(tbl.size()));

            return MakeOle2MultiStream({
                { L"WordDocument", std::move(wdoc) },
                { L"1Table",       std::move(tbl)  }
            });
        };

        auto buildPpt97 = [](bool encryptedSession) {
            auto makeRec = [](uint16_t verInst, uint16_t recType, const std::vector<uint8_t>& payload) {
                std::vector<uint8_t> r;
                AppendU16LE(r, verInst);
                AppendU16LE(r, recType);
                AppendU32LE(r, static_cast<uint32_t>(payload.size()));
                r.insert(r.end(), payload.begin(), payload.end());
                return r;
            };
            auto makeUtf16Atom = [&](uint16_t recType, std::wstring_view ws) {
                std::vector<uint8_t> p;
                for (wchar_t ch : ws) AppendU16LE(p, static_cast<uint16_t>(ch));
                return makeRec(0x0000u, recType, p);
            };
            auto makeAsciiAtom = [&](uint16_t recType, std::string_view sv) {
                return makeRec(0x0000u, recType, std::vector<uint8_t>(sv.begin(), sv.end()));
            };
            auto concatRecs = [](std::initializer_list<std::vector<uint8_t>> parts) {
                std::vector<uint8_t> out;
                for (const auto& p : parts) out.insert(out.end(), p.begin(), p.end());
                return out;
            };

            // RT_SlideListWithText (0x0FF0, ver=0xF, inst=0) with 2 slides
            std::vector<uint8_t> persistDummy(20, 0);
            auto slwt = makeRec(0x000Fu, 0x0FF0u, concatRecs({
                makeRec(0x0000u, 0x03F3u, persistDummy), // Slide 1 PersistAtom
                makeUtf16Atom(0x0FA0u, L"Q4 Architecture Keynote\rScalable Storage Engine"),
                makeRec(0x0000u, 0x03F3u, persistDummy), // Slide 2 PersistAtom
                makeAsciiAtom(0x0FA8u, "Zero-Copy Networking")
            }));
            auto docContainer = makeRec(0x000Fu, 0x03E8u, slwt); // RT_Document

            // Slide 1 container (RT_Slide 0x03EE -> RT_Drawing 0x040C -> msofbtDgContainer 0xF002 -> msofbtSpContainer 0xF004 -> msofbtClientTextbox 0xF00D)
            auto clientTb = makeRec(0x000Fu, 0xF00Du, makeUtf16Atom(0x0FA0u, L"Diagram Callout: RDMA Fabric"));
            auto spCont   = makeRec(0x000Fu, 0xF004u, clientTb);
            auto dgCont   = makeRec(0x000Fu, 0xF002u, spCont);
            auto ppDraw   = makeRec(0x000Fu, 0x040Cu, dgCont);
            auto slide1   = makeRec(0x000Fu, 0x03EEu, ppDraw);
            // Slide 2 container duplicating "Zero-Copy Networking" (tests per-slide deduplication!) + unique shape callout
            auto slide2Tb = makeRec(0x000Fu, 0xF00Du, concatRecs({
                makeAsciiAtom(0x0FA8u, "Zero-Copy Networking"),
                makeUtf16Atom(0x0FA0u, L"Latency P99 < 80 us")
            }));
            auto slide2   = makeRec(0x000Fu, 0x03EEu, makeRec(0x000Fu, 0x040Cu, slide2Tb));

            std::vector<uint8_t> pptStream = concatRecs({ docContainer, slide1, slide2 });

            std::vector<uint8_t> curUser(28, 0);
            PutU16LE(curUser.data() + 0, 0x0000u);
            PutU16LE(curUser.data() + 2, 0x0FF6u); // RT_CurrentUserAtom
            PutU32LE(curUser.data() + 4, 20);
            PutU32LE(curUser.data() + 8, 20);
            PutU32LE(curUser.data() + 12, encryptedSession ? 0xF3D1C4DFu : 0xE391C05Fu);

            return MakeOle2MultiStream({
                { L"PowerPoint Document", std::move(pptStream) },
                { L"Current User",        std::move(curUser)   }
            });
        };

        std::wstring docGoodPath = tmp.Write(L"report_97.doc", buildWord97Doc(false));
        std::wstring docEncPath  = tmp.Write(L"encrypted_97.doc", buildWord97Doc(true));
        std::wstring pptGoodPath = tmp.Write(L"keynote_97.ppt", buildPpt97(false));
        std::wstring pptEncPath  = tmp.Write(L"encrypted_97.ppt", buildPpt97(true));

        // A file with a password to open it is read as a note that says so, with none of its text
        const auto saysPasswordProtected = [](const std::wstring& path, const wchar_t* textOfTheFile) {
            ParsedOfficeDocument doc;
            return SpreadsheetDocViewer::InspectOfficeFile(path, doc) && doc.valid &&
                   doc.formatTitle.find(L"password-protected") != std::wstring::npos && !DocContains(doc, textOfTheFile);
        };

        ParsedOfficeDocument wDoc, pDoc;
        bool legacyOk =
            SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".doc") &&
            SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".dot") &&
            SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".ppt") &&
            SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".pps") &&
            SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".gguf") &&
            SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".safetensors") &&
            SpreadsheetDocViewer::InspectOfficeFile(docGoodPath, wDoc) && wDoc.valid &&
            DocContains(wDoc, L"Executive \x201CSmart\x201D Summary \x2014 Q4") &&
            DocContains(wDoc, L"Portal: VisiblePortalLink") &&
            !DocContains(wDoc, L"HYPERLINK") &&
            DocContains(wDoc, L"Metric | Target") &&
            DocContains(wDoc, L"Latency | 12 ms") &&
            SheetContains(wDoc, L"Word_Tables", L"12 ms") &&
            saysPasswordProtected(docEncPath, L"Summary") &&
            SpreadsheetDocViewer::InspectOfficeFile(pptGoodPath, pDoc) && pDoc.valid &&
            DocContains(pDoc, L"--- Slide 1 ---") &&
            DocContains(pDoc, L"Q4 Architecture Keynote") &&
            DocContains(pDoc, L"Scalable Storage Engine") &&
            DocContains(pDoc, L"Diagram Callout: RDMA Fabric") &&
            DocContains(pDoc, L"--- Slide 2 ---") &&
            DocContains(pDoc, L"Zero-Copy Networking") &&
            DocContains(pDoc, L"Latency P99 < 80 us") &&
            saysPasswordProtected(pptEncPath, L"Keynote");
        tc.Record(legacyOk, L"DocsOffice.LegacyOfficeOle.WordDocClxPieceTableAndPowerPointPpt");
    }

    // ------------------------------------------------------------------------
    // C. PowerPoint OOXML (.pptx/.ppsx/.pptm) & OpenDocument Impress (.odp/.otp):
    //    Real Apache POI & LibreOffice samples (Notes, Bar Chart, SmartArt, Spanned ODP Tables, Nested Bullets),
    //    Slide Reordering via <p:sldIdLst>, <a:tbl> Tables, Hyperlinks, Comments, and Strict Fake-ZIP Rejection
    // ------------------------------------------------------------------------
    {
        const std::wstring docsSampleDir = TestDataDir() + L"\\docs";
        ParsedOfficeDocument docNotes, docChart, docSmart, docOdpTbl, docOdpBul;

        bool okNotes  = SpreadsheetDocViewer::InspectOfficeFile(docsSampleDir + L"\\poi_sample_notes.pptx", docNotes) && docNotes.valid;
        bool okChart  = SpreadsheetDocViewer::InspectOfficeFile(docsSampleDir + L"\\poi_bar_chart.pptx", docChart) && docChart.valid;
        bool okSmart  = SpreadsheetDocViewer::InspectOfficeFile(docsSampleDir + L"\\poi_smartart_venn.pptx", docSmart) && docSmart.valid;
        bool okOdpTbl = SpreadsheetDocViewer::InspectOfficeFile(docsSampleDir + L"\\libre_table_span.odp", docOdpTbl) && docOdpTbl.valid;
        bool okOdpBul = SpreadsheetDocViewer::InspectOfficeFile(docsSampleDir + L"\\libre_nested_bullets.odp", docOdpBul) && docOdpBul.valid;

        bool realSamplesOk =
            SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".pptx") &&
            SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".ppsx") &&
            SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".pptm") &&
            SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".potx") &&
            SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".odp") &&
            SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".otp") &&
            // 1. poi_sample_notes.pptx: 2 slides + multi-run speaker notes (no bogus slide-number "1" note)
            okNotes &&
            DocContains(docNotes, L"Title of the first slide") &&
            DocContains(docNotes, L"Subtitle of the first slide") &&
            DocContains(docNotes, L"[Notes] I am the notes of the first slide") &&
            DocContains(docNotes, L"This is the second slide") &&
            DocContains(docNotes, L"[Notes] These are the notes of the 2nd slide") &&
            !DocContains(docNotes, L"[Notes] 1") &&
            // 2. poi_bar_chart.pptx: concatenated multi-run title "My Bar Chart" + chart1.xml series/categories/values
            okChart &&
            DocContains(docChart, L"My Bar Chart") &&
            DocContains(docChart, L"[Chart: Sales]") &&
            DocContains(docChart, L"1st Qtr: 8.2") &&
            DocContains(docChart, L"4th Qtr: 1.2") &&
            // 3. poi_smartart_venn.pptx: slide text + SmartArt diagram data1.xml nodes
            okSmart &&
            DocContains(docSmart, L"This file contains a SmartArt diagram") &&
            DocContains(docSmart, L"[SmartArt] abc") &&
            DocContains(docSmart, L"[SmartArt] def") &&
            DocContains(docSmart, L"[SmartArt] ghi") &&
            // 4. libre_table_span.odp: ODF <table:table> with row/col spans (0,0 | 0,1 0,2 | 0,3) & <draw:page-thumbnail> ignored
            okOdpTbl &&
            docOdpTbl.formatTitle.find(L"1 slide)") != std::wstring::npos &&
            DocContains(docOdpTbl, L"0,0 | 0,1 0,2 | 0,3") &&
            DocContains(docOdpTbl, L"2,1 | 2,2 | 2,3") &&
            // 5. libre_nested_bullets.odp: footer-decl title + nested <text:list> items Alice..Emily
            okOdpBul &&
            docOdpBul.formatTitle.find(L"1 slide)") != std::wstring::npos &&
            DocContains(docOdpBul, L"My Great Presentation") &&
            DocContains(docOdpBul, L"Alice") &&
            DocContains(docOdpBul, L"Emily");

        tc.Record(realSamplesOk, L"DocsOffice.PowerPointPptxOdp.RealSamples_NotesChartsSmartArtAndOdpTables");

        // Build synthetic reordered + hidden slide + <a:tbl> + hyperlink + comment + mc:AlternateContent .pptx
        auto strVec = [](std::string_view sv) {
            return std::vector<uint8_t>(sv.begin(), sv.end());
        };
        std::vector<uint8_t> reorderedPptx = MakeZipStoreArchive({
            { "[Content_Types].xml", strVec(
                "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
                "<Override PartName=\"/ppt/presentation.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.presentationml.presentation.main+xml\"/>"
                "</Types>") },
            { "docProps/core.xml", strVec(
                "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                "<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
                "<dc:title>Q3 Systems Architecture</dc:title><dc:creator>Ada Lovelace</dc:creator>"
                "</cp:coreProperties>") },
            { "ppt/presentation.xml", strVec(
                "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                "<p:presentation xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
                "<p:sldIdLst>"
                "<p:sldId id=\"257\" r:id=\"rIdSlideB\"/>"
                "<p:sldId id=\"256\" r:id=\"rIdSlideA\" show=\"0\"/>"
                "</p:sldIdLst>"
                "</p:presentation>") },
            { "ppt/_rels/presentation.xml.rels", strVec(
                "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                "<Relationship Id=\"rIdSlideA\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/slide\" Target=\"slides/slide1.xml\"/>"
                "<Relationship Id=\"rIdSlideB\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/slide\" Target=\"slides/slide2.xml\"/>"
                "</Relationships>") },
            { "ppt/commentAuthors.xml", strVec(
                "<p:cmAuthorLst xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\">"
                "<p:cmAuthor id=\"0\" name=\"Grace Hopper\" initials=\"GH\"/>"
                "</p:cmAuthorLst>") },
            // slide2.xml MUST appear as Slide 1 because <p:sldIdLst> puts rIdSlideB first!
            { "ppt/slides/slide2.xml", strVec(
                "<p:sld xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\" xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\" xmlns:mc=\"http://schemas.openxmlformats.org/markup-compatibility/2006\">"
                "<p:cSld><p:spTree>"
                "<p:sp><p:nvSpPr><p:nvPr><p:ph type=\"title\"/></p:nvPr></p:nvSpPr>"
                "<p:txBody><a:p><a:r><a:t>Executive OverviewFirst</a:t></a:r></a:p></p:txBody></p:sp>"
                "<mc:AlternateContent>"
                "<mc:Choice Requires=\"p14\"><p:sp><p:txBody><a:p><a:r><a:rPr><a:hlinkClick r:id=\"rIdLink1\"/></a:rPr><a:t>Spec Docs</a:t></a:r></a:p></p:txBody></p:sp></mc:Choice>"
                "<mc:Fallback><p:sp><p:txBody><a:p><a:r><a:t>FALLBACK_DUPLICATE_TRAP</a:t></a:r></a:p></p:txBody></p:sp></mc:Fallback>"
                "</mc:AlternateContent>"
                "<p:graphicFrame><a:graphic><a:graphicData><a:tbl>"
                "<a:tr><a:tc><a:txBody><a:p><a:r><a:t>Node</a:t></a:r></a:p></a:txBody></a:tc><a:tc><a:txBody><a:p><a:r><a:t>Throughput</a:t></a:r></a:p></a:txBody></a:tc></a:tr>"
                "<a:tr><a:tc><a:txBody><a:p><a:r><a:t>Core-A</a:t></a:r></a:p></a:txBody></a:tc><a:tc><a:txBody><a:p><a:r><a:t>40 Gbps</a:t></a:r></a:p></a:txBody></a:tc></a:tr>"
                "</a:tbl></a:graphicData></a:graphic></p:graphicFrame>"
                "</p:spTree></p:cSld></p:sld>") },
            { "ppt/slides/_rels/slide2.xml.rels", strVec(
                "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                "<Relationship Id=\"rIdLink1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/hyperlink\" Target=\"https://example.org/spec\" TargetMode=\"External\"/>"
                "<Relationship Id=\"rIdCm1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/comments\" Target=\"../comments/comment1.xml\"/>"
                "</Relationships>") },
            { "ppt/comments/comment1.xml", strVec(
                "<p:cmLst xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\">"
                "<p:cm authorId=\"0\" idx=\"1\"><p:text>Verify 40G NIC thermal budget</p:text></p:cm>"
                "</p:cmLst>") },
            // slide1.xml MUST appear second and be marked [Hidden]!
            { "ppt/slides/slide1.xml", strVec(
                "<p:sld xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\" xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\">"
                "<p:cSld><p:spTree>"
                "<p:sp><p:nvSpPr><p:nvPr><p:ph type=\"title\"/></p:nvPr></p:nvSpPr>"
                "<p:txBody><a:p><a:r><a:t>Backup AppendixSecond</a:t></a:r></a:p></p:txBody></p:sp>"
                "</p:spTree></p:cSld></p:sld>") }
        });

        // Negative traps: arbitrary ZIP, Word .docx renamed to .pptx, 0-slide .pptx shell, and Calc .ods renamed to .odp
        std::vector<uint8_t> genericZipAsPptx = MakeZipStoreArchive({
            { "readme.txt", strVec("Just a plain zip file, NOT a PowerPoint presentation!") }
        });
        std::vector<uint8_t> docxAsPptx = MakeZipStoreArchive({
            { "[Content_Types].xml", strVec("<Types><Override PartName=\"/word/document.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml\"/></Types>") },
            { "word/document.xml", strVec("<w:document><w:body><w:p><w:r><w:t>Word text</w:t></w:r></w:p></w:body></w:document>") }
        });
        std::vector<uint8_t> emptyShellPptx = MakeZipStoreArchive({
            { "ppt/presentation.xml", strVec("<p:presentation><p:sldIdLst/></p:presentation>") }
        });
        std::vector<uint8_t> odsAsOdp = MakeZipStoreArchive({
            { "mimetype", strVec("application/vnd.oasis.opendocument.spreadsheet") },
            { "content.xml", strVec("<office:document-content><office:body><office:spreadsheet/></office:body></office:document-content>") }
        });

        ParsedOfficeDocument reordDoc;
        bool okReord = SpreadsheetDocViewer::InspectOfficeFile(tmp.Write(L"reordered.pptx", reorderedPptx), reordDoc) && reordDoc.valid;

        // Verify Slide 1 ("Executive OverviewFirst") precedes Slide 2 ("Backup AppendixSecond [Hidden]")
        int idxSlideB = -1, idxSlideA = -1;
        bool sawTableFlag = false;
        for (size_t i = 0; i < reordDoc.paragraphs.size(); ++i) {
            if (reordDoc.paragraphs[i].text.find(L"Executive OverviewFirst") != std::wstring::npos) idxSlideB = static_cast<int>(i);
            if (reordDoc.paragraphs[i].text.find(L"Backup AppendixSecond [Hidden]") != std::wstring::npos) idxSlideA = static_cast<int>(i);
            if (reordDoc.paragraphs[i].isTableRow && reordDoc.paragraphs[i].text == L"Core-A | 40 Gbps") sawTableFlag = true;
        }

        bool strictAndReordOk =
            okReord &&
            idxSlideB >= 0 && idxSlideA > idxSlideB && sawTableFlag &&
            DocContains(reordDoc, L"Q3 Systems Architecture") &&
            DocContains(reordDoc, L"Ada Lovelace") &&
            DocContains(reordDoc, L"Spec Docs [https://example.org/spec]") &&
            DocContains(reordDoc, L"Grace Hopper") &&
            DocContains(reordDoc, L"Verify 40G NIC thermal budget") &&
            !DocContains(reordDoc, L"FALLBACK_DUPLICATE_TRAP") &&
            InspectFails(tmp.Write(L"fake_zip.pptx", genericZipAsPptx)) &&
            InspectFails(tmp.Write(L"fake_zip.ppsx", genericZipAsPptx)) &&
            InspectFails(tmp.Write(L"word_as_ppt.pptx", docxAsPptx)) &&
            InspectFails(tmp.Write(L"zero_slides.pptx", emptyShellPptx)) &&
            InspectFails(tmp.Write(L"calc_as_impress.odp", odsAsOdp));

        tc.Record(strictAndReordOk, L"DocsOffice.PowerPointPptxOdp.SlideReorderTablesCommentsAndRejectFakeZips");
    }

    // ------------------------------------------------------------------------
    // D. Microsoft Visio Drawing (.vsdx) & Apple Numbers 2D Tile Grid (.numbers)
    // ------------------------------------------------------------------------
    {
        auto strBytes = [](std::string_view sv) {
            return std::vector<uint8_t>(sv.begin(), sv.end());
        };
        std::vector<uint8_t> vsdxPkg = MakeZipStoreArchive({
            { "visio/pages/pages.xml", strBytes(
                "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                "<Pages><Page ID=\"0\" Name=\"Topology\"><Rel r:id=\"rIdPg1\"/></Page></Pages>") },
            { "visio/pages/_rels/pages.xml.rels", strBytes(
                "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                "<Relationships><Relationship Id=\"rIdPg1\" Target=\"page1.xml\"/></Relationships>") },
            { "visio/pages/page1.xml", strBytes(
                "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                "<PageContents>"
                "<Shapes>"
                "<Shape ID=\"1\" Name=\"Gateway\" Type=\"Shape\"><Cell N=\"PinX\" V=\"2.5\"/><Cell N=\"PinY\" V=\"4.0\"/><Text>Edge Gateway</Text></Shape>"
                "<Shape ID=\"2\" Name=\"Cluster\" Type=\"Group\"><Text>Storage Cluster</Text>"
                "<Shapes><Shape ID=\"3\" Name=\"Shard0\" Type=\"Shape\"><Cell N=\"Label\" V=\"Primary NVMe\"/></Shape></Shapes>"
                "</Shape>"
                "</Shapes>"
                "<Connects><Connect FromSheet=\"1\" FromCell=\"BeginX\" ToSheet=\"2\" ToCell=\"PinX\"/></Connects>"
                "</PageContents>") }
        });
        std::vector<uint8_t> nonVisioZip = MakeZipStoreArchive({
            { "readme.txt", strBytes("Plain zip archive, not Visio") }
        });

        ParsedOfficeDocument vsdxDoc;
        bool vsdxOk =
            SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".vsdx") &&
            SpreadsheetDocViewer::InspectOfficeFile(tmp.Write(L"network.vsdx", vsdxPkg), vsdxDoc) && vsdxDoc.valid &&
            SheetContains(vsdxDoc, L"Visio_Shapes", L"Topology") &&
            SheetContains(vsdxDoc, L"Visio_Shapes", L"Edge Gateway") &&
            SheetContains(vsdxDoc, L"Visio_Shapes", L"Cluster / Shard0") &&
            SheetContains(vsdxDoc, L"Visio_Shapes", L"Primary NVMe") &&
            SheetContains(vsdxDoc, L"Visio_Connections", L"Gateway (#1)") &&
            SheetContains(vsdxDoc, L"Visio_Connections", L"Cluster (#2)") &&
            InspectFails(tmp.Write(L"fake_visio.vsdx", nonVisioZip));
        tc.Record(vsdxOk, L"DocsOffice.VisioVsdx.PagesHierarchicalShapesConnectionsAndRejectFakeZip");

        // Apple Numbers '13+ 2D Grid Reconstruction (TST::TableModelArchive 6001 + TST::Tile 6002 + TST::TableDataList 6005)
        auto pbVar = [](std::vector<uint8_t>& b, uint64_t v) {
            do {
                uint8_t byte = static_cast<uint8_t>(v & 0x7Fu);
                v >>= 7;
                if (v != 0) byte |= 0x80u;
                b.push_back(byte);
            } while (v != 0);
        };
        auto pbFldVar = [&](std::vector<uint8_t>& b, uint32_t fn, uint64_t v) {
            pbVar(b, (static_cast<uint64_t>(fn) << 3) | 0u);
            pbVar(b, v);
        };
        auto pbFldBytes = [&](std::vector<uint8_t>& b, uint32_t fn, const std::vector<uint8_t>& pay) {
            pbVar(b, (static_cast<uint64_t>(fn) << 3) | 2u);
            pbVar(b, pay.size());
            b.insert(b.end(), pay.begin(), pay.end());
        };
        auto frameIwaLiteral = [&](uint64_t objId, uint32_t msgType, const std::vector<uint8_t>& msgPay) {
            std::vector<uint8_t> mi, ai, rawIwa, snappy, framed;
            pbFldVar(mi, 1, msgType);
            pbFldVar(mi, 3, msgPay.size());
            pbFldVar(ai, 1, objId);
            pbFldBytes(ai, 2, mi);
            pbVar(rawIwa, ai.size());
            rawIwa.insert(rawIwa.end(), ai.begin(), ai.end());
            rawIwa.insert(rawIwa.end(), msgPay.begin(), msgPay.end());

            pbVar(snappy, rawIwa.size());
            const size_t lm1 = rawIwa.size() - 1u;
            if (lm1 < 60u) {
                snappy.push_back(static_cast<uint8_t>(lm1 << 2));
            } else {
                snappy.push_back(static_cast<uint8_t>(60u << 2));
                snappy.push_back(static_cast<uint8_t>(lm1 & 0xFFu));
            }
            snappy.insert(snappy.end(), rawIwa.begin(), rawIwa.end());

            framed = { 0xFFu, 6u, 0u, 0u, 's','N','a','P','p','Y', 0x00u,
                       static_cast<uint8_t>(snappy.size() & 0xFFu),
                       static_cast<uint8_t>((snappy.size() >> 8) & 0xFFu),
                       static_cast<uint8_t>((snappy.size() >> 16) & 0xFFu) };
            framed.insert(framed.end(), snappy.begin(), snappy.end());
            return framed;
        };

        // 1. String Table (objId=60, msgType=6005): key=1 -> "EMEA_North"
        std::vector<uint8_t> dlEnt, dlMsg;
        pbFldVar(dlEnt, 1, 1);
        pbFldBytes(dlEnt, 3, strBytes("EMEA_North"));
        pbFldBytes(dlMsg, 3, dlEnt);

        // 2. Tile (objId=50, msgType=6002): storageVersion=5, row 0 with col 0 (string key=1) & col 1 (double 812.5)
        std::vector<uint8_t> cellBuf, offBuf, tileRow, tileMsg;
        // Cell 0 @ byte 0: ver=5, cellType=3 (string), flags=0x0008 (hasStr) @ +4, strKey=1 @ +12 (16B total)
        cellBuf = { 5u, 3u, 0u, 0u, 0x08u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 1u, 0u, 0u, 0u };
        const uint16_t offCol1 = static_cast<uint16_t>(cellBuf.size());
        // Cell 1 @ byte 16: ver=5, cellType=2 (number), flags=0x0002 (hasDbl) @ +4, double 812.5 @ +12 (20B)
        std::vector<uint8_t> cell1 = { 5u, 2u, 0u, 0u, 0x02u, 0u, 0u, 0u, 0u, 0u, 0u, 0u };
        AppendF64LE(cell1, 812.5);
        cellBuf.insert(cellBuf.end(), cell1.begin(), cell1.end());
        AppendU16LE(offBuf, 0u);
        AppendU16LE(offBuf, offCol1);
        pbFldVar(tileRow, 1, 0); // tileRowIndex = 0
        pbFldVar(tileRow, 2, 2); // cellCount = 2
        pbFldBytes(tileRow, 3, cellBuf);
        pbFldBytes(tileRow, 4, offBuf);
        pbFldVar(tileRow, 5, 5); // storageVersion = 5
        pbFldVar(tileMsg, 1, 1);
        pbFldVar(tileMsg, 2, 0);
        pbFldBytes(tileMsg, 5, tileRow);
        pbFldVar(tileMsg, 6, 5);

        // 3. TableModelArchive (objId=40, msgType=6001): name="Quarterly_Grid", numRows=2, numCols=2, stringTable=60, tile=(0 -> 50)
        std::vector<uint8_t> refTile, refStr, tileEnt, tileStore, dataStore, tblModel;
        pbFldVar(refTile, 1, 50);
        pbFldVar(refStr, 1, 60);
        pbFldVar(tileEnt, 1, 0);
        pbFldBytes(tileEnt, 2, refTile);
        pbFldBytes(tileStore, 1, tileEnt);
        pbFldVar(tileStore, 2, 256);
        pbFldBytes(dataStore, 3, tileStore);
        pbFldBytes(dataStore, 4, refStr);
        pbFldBytes(tblModel, 4, dataStore);
        pbFldVar(tblModel, 6, 2);
        pbFldVar(tblModel, 7, 2);
        pbFldBytes(tblModel, 8, strBytes("Quarterly_Grid"));

        std::vector<uint8_t> numbersGridPkg = MakeZipStoreArchive({
            { "Index/Tables/DataList.iwa", frameIwaLiteral(60, 6005, dlMsg) },
            { "Index/Tables/Tile.iwa",     frameIwaLiteral(50, 6002, tileMsg) },
            { "Index/Document.iwa",        frameIwaLiteral(40, 6001, tblModel) }
        });

        ParsedOfficeDocument numGridDoc;
        bool numGridOk =
            SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".numbers") &&
            SpreadsheetDocViewer::InspectOfficeFile(tmp.Write(L"grid_2d.numbers", numbersGridPkg), numGridDoc) &&
            numGridDoc.valid && !numGridDoc.sheets.empty() &&
            numGridDoc.sheets[0].name == L"Quarterly_Grid" &&
            !numGridDoc.sheets[0].rows.empty() &&
            numGridDoc.sheets[0].rows[0].size() >= 2 &&
            numGridDoc.sheets[0].rows[0][0] == L"EMEA_North" &&
            numGridDoc.sheets[0].rows[0][1] == L"812.5";
        tc.Record(numGridOk, L"DocsOffice.AppleNumbers.TwoDimensionalTileGridReconstruction");
    }

    tmp.Cleanup();
    RunFormatTestsDocsAnalyticsForensics(tc);
    RunFormatTestsDocsGameLoc(tc);
    RunFormatTestsDocsCaptionsAudio(tc);
}

} // namespace Explorer2::SelfTestSuite
