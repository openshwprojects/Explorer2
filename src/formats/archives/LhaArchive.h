#pragma once
// LhaArchive.h — LHArc / LZH archive reader & -lh0-/-lh1-/-lh4..7-/-lzs-/-lz5- extractor (.lzh, .lha), header levels
// 0 to 3. Extracted data is checked against the CRC-16 in the header. Not read: -lh2-, -lh3- and PMarc's -pm1-, -pm2-.

#include "../common/ArchiveFormatCommon.h"

namespace Explorer2::Formats {

namespace DetailUnixAndLegacyArc {

inline bool DecodeLhaLzs(const uint8_t* src, size_t compSize, uint64_t uncompSize, std::vector<uint8_t>& outBytes) {
    outBytes.clear();
    if (uncompSize == 0) return true;
    if (!src || compSize == 0 || uncompSize > 256ULL * 1024 * 1024) return false;

    uint8_t ring[2048];
    std::memset(ring, 0x20, sizeof(ring));
    size_t r = 2048u - 17u;
    outBytes.reserve(static_cast<size_t>(std::min<uint64_t>(uncompSize, static_cast<uint64_t>(compSize) * 16ULL + 4096ULL)));
    LhaMsbBitReader br(src, compSize);

    while (outBytes.size() < uncompSize) {
        uint32_t flag = br.ReadBits(1u);
        if (br.overread) { outBytes.clear(); return false; }
        if (flag != 0u) {
            uint8_t b = static_cast<uint8_t>(br.ReadBits(8u));
            if (br.overread) { outBytes.clear(); return false; }
            ring[r] = b;
            r = (r + 1u) & 2047u;
            outBytes.push_back(b);
        } else {
            uint32_t off = br.ReadBits(11u);
            uint32_t len = br.ReadBits(4u) + 2u;
            if (br.overread) { outBytes.clear(); return false; }
            for (uint32_t k = 0; k < len && outBytes.size() < uncompSize; ++k) {
                uint8_t b = ring[(off + k) & 2047u];
                ring[r] = b;
                r = (r + 1u) & 2047u;
                outBytes.push_back(b);
            }
        }
    }
    return outBytes.size() == uncompSize;
}

inline bool DecodeLhaLz5(const uint8_t* src, size_t compSize, uint64_t uncompSize, std::vector<uint8_t>& outBytes) {
    outBytes.clear();
    if (uncompSize == 0) return true;
    if (!src || compSize == 0 || uncompSize > 256ULL * 1024 * 1024) return false;

    uint8_t ring[4096];
    size_t rp = 0;
    for (int i = 0; i < 256; ++i) {
        for (int j = 0; j < 13; ++j) ring[rp++] = static_cast<uint8_t>(i);
    }
    for (int i = 0; i < 256; ++i) ring[rp++] = static_cast<uint8_t>(i);
    for (int i = 255; i >= 0; --i) ring[rp++] = static_cast<uint8_t>(i);
    for (int i = 0; i < 128; ++i) ring[rp++] = 0u;
    for (int i = 0; i < 110; ++i) ring[rp++] = 0x20u;
    for (int i = 0; i < 18; ++i)  ring[rp++] = 0u;

    size_t r = 4096u - 18u;
    outBytes.reserve(static_cast<size_t>(std::min<uint64_t>(uncompSize, static_cast<uint64_t>(compSize) * 16ULL + 4096ULL)));
    size_t pos = 0;
    while (outBytes.size() < uncompSize) {
        if (pos >= compSize) { outBytes.clear(); return false; }
        uint8_t flags = src[pos++];
        for (int bit = 0; bit < 8 && outBytes.size() < uncompSize; ++bit, flags >>= 1) {
            if ((flags & 1u) != 0u) {
                if (pos >= compSize) { outBytes.clear(); return false; }
                uint8_t b = src[pos++];
                ring[r] = b;
                r = (r + 1u) & 4095u;
                outBytes.push_back(b);
            } else {
                if (pos + 2u > compSize) { outBytes.clear(); return false; }
                uint8_t b0 = src[pos++];
                uint8_t b1 = src[pos++];
                size_t off = static_cast<size_t>(b0) | (static_cast<size_t>(b1 & 0xF0u) << 4);
                size_t len = static_cast<size_t>(b1 & 0x0Fu) + 3u;
                for (size_t k = 0; k < len && outBytes.size() < uncompSize; ++k) {
                    uint8_t b = ring[(off + k) & 4095u];
                    ring[r] = b;
                    r = (r + 1u) & 4095u;
                    outBytes.push_back(b);
                }
            }
        }
    }
    return outBytes.size() == uncompSize;
}

// -lh1- (LHarc 1.x): LZHUF, an adaptive Huffman code over 256 literals and 58 match lengths, matches up to 4 KB back
class LhaLh1Decoder {
    static constexpr int kChars = 314, kNodes = 2 * kChars - 1, kRoot = kNodes - 1;
    // Nodes in the order of their frequency; the children of node n are son[n] and son[n] + 1, a leaf holds
    // kNodes + symbol. The last frequency is a sentinel.
    uint16_t freq[kNodes + 1] = {};
    int16_t parent[kNodes + kChars] = {};
    int16_t son[kNodes] = {};

    void LinkParents() {
        for (int i = 0; i < kNodes; ++i) {
            const int k = son[i];
            parent[k] = static_cast<int16_t>(i);
            if (k < kNodes) parent[k + 1] = static_cast<int16_t>(i);
        }
        parent[kRoot] = 0;
    }

    // Halves all counts and builds the tree anew from its leaves
    void Rebuild() {
        int n = 0;
        for (int i = 0; i < kNodes; ++i) {
            if (son[i] < kNodes) continue;
            freq[n] = static_cast<uint16_t>((freq[i] + 1) / 2);
            son[n++] = son[i];
        }
        for (int i = 0; n < kNodes; i += 2, ++n) {
            const uint16_t f = static_cast<uint16_t>(freq[i] + freq[i + 1]);
            int k = n;
            while (k > 0 && f < freq[k - 1]) { freq[k] = freq[k - 1]; son[k] = son[k - 1]; --k; }
            freq[k] = f;
            son[k] = static_cast<int16_t>(i);
        }
        LinkParents();
    }

    void Count(int symbol) {
        if (freq[kRoot] == 0x8000u) Rebuild();
        int c = parent[symbol + kNodes];
        do {
            const uint16_t k = ++freq[c];
            if (k > freq[c + 1]) { // changes places with the last node that has the old count
                int l = c + 1;
                while (k > freq[l + 1]) ++l;
                freq[c] = freq[l];
                freq[l] = k;
                const int16_t a = son[c], b = son[l];
                parent[a] = static_cast<int16_t>(l);
                if (a < kNodes) parent[a + 1] = static_cast<int16_t>(l);
                parent[b] = static_cast<int16_t>(c);
                if (b < kNodes) parent[b + 1] = static_cast<int16_t>(c);
                son[l] = a;
                son[c] = b;
                c = l;
            }
            c = parent[c];
        } while (c != 0);
    }

public:
    LhaLh1Decoder() {
        for (int i = 0; i < kChars; ++i) { freq[i] = 1; son[i] = static_cast<int16_t>(i + kNodes); }
        for (int i = 0, n = kChars; n < kNodes; i += 2, ++n) {
            freq[n] = static_cast<uint16_t>(freq[i] + freq[i + 1]);
            son[n] = static_cast<int16_t>(i);
        }
        freq[kNodes] = 0xFFFFu;
        LinkParents();
    }

    bool Decode(const uint8_t* src, size_t compSize, uint64_t uncompSize, std::vector<uint8_t>& out) {
        out.clear();
        if (uncompSize == 0) return true;
        if (!src || compSize == 0 || uncompSize > 256ULL * 1024 * 1024) return false;
        out.reserve(static_cast<size_t>(std::min<uint64_t>(uncompSize, static_cast<uint64_t>(compSize) * 16ULL + 4096ULL)));
        LhaMsbBitReader br(src, compSize);
        while (out.size() < uncompSize) {
            int c = son[kRoot];
            while (c < kNodes) c = son[c + static_cast<int>(br.ReadBits(1u))];
            if (br.overread) { out.clear(); return false; }
            c -= kNodes;
            Count(c);
            if (c < 256) { out.push_back(static_cast<uint8_t>(c)); continue; }
            // Distance: the upper six bits in a fixed code of 1, 3, 8, 12, 24 and 16 values with 3 to 8 bits, six bits as they are
            static constexpr uint8_t kCount[9] = { 0, 0, 0, 1, 3, 8, 12, 24, 16 };
            uint32_t code = br.ReadBits(3u), first = 0, value = 0;
            for (uint32_t len = 3; len <= 8; ++len) {
                if (code - first < kCount[len]) { value += code - first; break; }
                value += kCount[len];
                first = (first + kCount[len]) << 1;
                code = (code << 1) | br.ReadBits(1u);
            }
            const size_t dist = ((static_cast<size_t>(value) << 6) | br.ReadBits(6u)) + 1u;
            if (br.overread) { out.clear(); return false; }
            for (int k = c - 256 + 3; k > 0 && out.size() < uncompSize; --k) {
                out.push_back(out.size() < dist ? static_cast<uint8_t>(0x20u) : out[out.size() - dist]);
            }
        }
        return true;
    }
};

// Names: the code page of an extended header, else UTF-8, else Shift-JIS (LHA's home), else the system's code page.
// Amiga archives (operating system 'A') hold Latin-1.
inline std::wstring DecodeLhaName(const std::string& name, uint8_t osId, uint32_t codePage) {
    auto convert = [&](UINT cp, DWORD flags) {
        std::wstring w;
        const int n = MultiByteToWideChar(cp, flags, name.data(), static_cast<int>(name.size()), nullptr, 0);
        if (n > 0) {
            w.resize(static_cast<size_t>(n));
            MultiByteToWideChar(cp, flags, name.data(), static_cast<int>(name.size()), w.data(), n);
        }
        return w;
    };
    if (name.empty()) return {};
    std::wstring w;
    if (codePage != 0u) w = convert(codePage, 0);
    if (w.empty() && PathUtils::ValidUtf8PrefixLength(name) < name.size()) w = osId == 'A' ? convert(1252, 0) : convert(932, MB_ERR_INVALID_CHARS);
    return w.empty() ? PathUtils::Utf8ToWide(name) : w;
}

inline uint16_t MapLhaMethodCode(const std::string& method) {
    if (method == "-lh0-" || method == "-lz4-" || method == "-pm0-" || method == "-lhd-") return 0;
    if (method == "-lh1-") return 1;
    if (method == "-lh4-") return 4;
    if (method == "-lh5-") return 5;
    if (method == "-lh6-") return 6;
    if (method == "-lh7-") return 7;
    if (method == "-lzs-") return 16;
    if (method == "-lz5-") return 17;
    return 99;
}

inline bool ParseLhaArchive(const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    // #36. LZH / LHA: "-lh0-".."-lh7-" / "-lzs-" / "-lz5-" / "-lhd-" at offset 2
    if (size >= 24 && data[2] == '-' && (data[3] == 'l' || data[3] == 'p') && data[6] == '-') {
        outInfo.formatName = L"LHArc Archive (.lzh/.lha)";
        size_t pos = 0;
        while (pos + 22 <= size && outInfo.entries.size() < 40000) {
            if (data[pos] == 0) break;
            if (data[pos + 2] != '-' || data[pos + 6] != '-') break;
            std::string method(reinterpret_cast<const char*>(data + pos + 2), 5);
            uint32_t packSz = RdU32LE(data + pos + 7);
            uint32_t origSz = RdU32LE(data + pos + 11);
            uint32_t dosDT  = RdU32LE(data + pos + 15);
            uint8_t lvl     = data[pos + 20];

            std::string fname, dirName;
            size_t dataStart = 0;
            uint32_t crc = 0, codePage = 0, unixTime = 0, unixMode = 0;
            uint8_t osId = 0;
            // One extended header: its type, then n bytes at p
            auto readExt = [&](uint8_t type, const uint8_t* p, size_t n) {
                const char* const text = reinterpret_cast<const char*>(p);
                if (type == 0x01u && n > 0u) {
                    fname.assign(text, strnlen(text, n));
                } else if (type == 0x02u && n > 0u) {
                    dirName.assign(text, strnlen(text, n));
                    for (char& c : dirName) if (static_cast<uint8_t>(c) == 0xFFu) c = '/';
                } else if (type == 0x46u && n >= 4u) {
                    codePage = RdU32LE(p);
                } else if (type == 0x50u && n >= 2u) {
                    unixMode = RdU16LE(p);
                } else if (type == 0x54u && n >= 4u) {
                    unixTime = RdU32LE(p);
                }
            };
            if (lvl == 0 || lvl == 1) {
                uint8_t hdrSz = data[pos];
                uint8_t nLen  = data[pos + 21];
                if (pos > size || 2u + hdrSz > size - pos || 22u + nLen > 2u + hdrSz) break;
                fname.assign(reinterpret_cast<const char*>(data + pos + 22), nLen);
                for (char& c : fname) if (static_cast<uint8_t>(c) == 0xFFu) c = '/';
                dataStart = pos + 2u + hdrSz;
                if (2u + hdrSz >= 24u + nLen) crc = RdU16LE(data + pos + 22u + nLen);

                if (lvl == 1) {
                    if (2u + hdrSz >= 25u + nLen) osId = data[pos + 24u + nLen];
                    // In LHA Level 1, the last 2 bytes of the basic header hold the first extended header size,
                    // and packSz (skip_size) includes all extended header bytes plus the compressed payload!
                    if (2u + hdrSz >= 27u + nLen) {
                        size_t sizeFieldPos = pos + 2u + hdrSz - 2u;
                        size_t totalExtBytes = 0;
                        bool extBad = false;
                        for (int extGuard = 0; extGuard < 1024; ++extGuard) {
                            if (sizeFieldPos + 2u > size) { extBad = true; break; }
                            uint16_t nextExt = RdU16LE(data + sizeFieldPos);
                            if (nextExt == 0u) break;
                            size_t extStart = sizeFieldPos + 2u;
                            if (nextExt < 3u || extStart > size || nextExt > size - extStart) {
                                extBad = true;
                                break;
                            }
                            readExt(data[extStart], data + extStart + 1u, static_cast<size_t>(nextExt) - 3u);
                            sizeFieldPos += nextExt;
                            totalExtBytes += nextExt;
                            if (totalExtBytes > packSz) { extBad = true; break; }
                        }
                        if (extBad) break;
                        dataStart = pos + 2u + hdrSz + totalExtBytes;
                        packSz -= static_cast<uint32_t>(totalExtBytes);
                    }
                }
            } else if (lvl == 2 || lvl == 3) {
                // Level 3 has 32-bit sizes instead of 16-bit ones, and its total size moved behind the fixed part
                const size_t word = lvl == 2 ? 2u : 4u, fixed = lvl == 2 ? 24u : 28u;
                if (size - pos < fixed + word || (lvl == 3 && RdU16LE(data + pos) != 4u)) break;
                const size_t totalHdr = lvl == 2 ? RdU16LE(data + pos) : RdU32LE(data + pos + 24u);
                if (totalHdr < fixed + word || totalHdr > size - pos) break;
                dataStart = pos + totalHdr;
                crc = RdU16LE(data + pos + 21u);
                osId = data[pos + 23u];
                unixTime = dosDT;
                size_t sizeFieldPos = pos + fixed;
                for (int extGuard = 0; extGuard < 1024 && sizeFieldPos + word <= dataStart; ++extGuard) {
                    const size_t nextExt = lvl == 2 ? RdU16LE(data + sizeFieldPos) : RdU32LE(data + sizeFieldPos);
                    if (nextExt == 0u) break;
                    size_t extStart = sizeFieldPos + word;
                    if (nextExt < word + 1u || extStart > dataStart || nextExt > dataStart - extStart) break;
                    readExt(data[extStart], data + extStart + 1u, nextExt - word - 1u);
                    sizeFieldPos += nextExt;
                }
            } else {
                break;
            }

            if (dataStart > size || packSz > size - dataStart) break;
            if (!dirName.empty() && dirName.back() != '/' && dirName.back() != '\\') {
                dirName.push_back('/');
            }
            std::string fullP = dirName + fname;
            // A symbolic link is a folder entry without data named "link|target"
            const bool isLink = method == "-lhd-" && (unixMode & 0xF000u) == 0xA000u && fullP.find('|') != std::string::npos;
            if (isLink) fullP.resize(fullP.find('|'));
            if (!fullP.empty()) {
                ArchiveItemEntry item;
                item.pathInArchive = ArchivePath::Normalize(DecodeLhaName(fullP, osId, codePage));
                item.name = ArchivePath::BaseName(item.pathInArchive);
                item.isDirectory = (method == "-lhd-" && !isLink);
                item.crc32 = crc;
                item.compressedSize = packSz;
                item.uncompressedSize = origSz;
                if (unixTime != 0u) {
                    DetailDiskAndGameArc::UnixSecondsToDosDateTime(unixTime, item.dosDate, item.dosTime);
                } else if (lvl == 0 || lvl == 1) {
                    item.dosTime = static_cast<uint16_t>(dosDT & 0xFFFFu);
                    item.dosDate = static_cast<uint16_t>((dosDT >> 16u) & 0xFFFFu);
                }
                item.rawDataOffset = dataStart;
                item.compressionMethod = MapLhaMethodCode(method);
                outInfo.entries.push_back(std::move(item));
            }
            pos = dataStart + packSz;
        }
        outInfo.valid = !outInfo.entries.empty();
        return outInfo.valid;
    }
    return false;
}

} // namespace DetailUnixAndLegacyArc

inline bool InspectLhaArchive(const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    return DetailUnixAndLegacyArc::ParseLhaArchive(data, size, outInfo);
}

inline bool ExtractLhaArchiveEntry(
    const uint8_t* data,
    size_t size,
    const std::wstring& want,
    std::vector<uint8_t>& outBytes)
{
    if (size >= 24 && data[2] == '-' && (data[3] == 'l' || data[3] == 'p') && data[6] == '-') {
        ArchiveSummaryInfo info;
        if (DetailUnixAndLegacyArc::ParseLhaArchive(data, size, info)) {
            for (const auto& e : info.entries) {
                if (!e.isDirectory && _wcsicmp(e.pathInArchive.c_str(), want.c_str()) == 0) {
                    if (e.rawDataOffset > size || e.compressedSize > size - static_cast<size_t>(e.rawDataOffset)) {
                        return false;
                    }
                    if (e.uncompressedSize > 256ULL * 1024 * 1024) return false;
                    const uint8_t* p = data + static_cast<size_t>(e.rawDataOffset);
                    const size_t cLen = static_cast<size_t>(e.compressedSize);
                    using namespace DetailUnixAndLegacyArc;
                    bool ok = false;
                    switch (e.compressionMethod) {
                    case 0:
                        if (e.uncompressedSize > cLen) return false;
                        outBytes.assign(p, p + static_cast<size_t>(e.uncompressedSize));
                        ok = true;
                        break;
                    case 1:  ok = LhaLh1Decoder().Decode(p, cLen, e.uncompressedSize, outBytes); break;
                    case 4:
                    case 5:  ok = DecodeLhaArjBlockHuff(p, cLen, e.uncompressedSize, 14u, 4u, outBytes); break;
                    case 6:  ok = DecodeLhaArjBlockHuff(p, cLen, e.uncompressedSize, 16u, 5u, outBytes); break;
                    case 7:  ok = DecodeLhaArjBlockHuff(p, cLen, e.uncompressedSize, 17u, 5u, outBytes); break;
                    case 16: ok = DecodeLhaLzs(p, cLen, e.uncompressedSize, outBytes); break;
                    case 17: ok = DecodeLhaLz5(p, cLen, e.uncompressedSize, outBytes); break;
                    default: break;
                    }
                    if (ok && Crc16Arc(outBytes.data(), outBytes.size()) == e.crc32) return true;
                    outBytes.clear();
                    return false;
                }
            }
        }
        return false;
    }
    return false;
}

} // namespace Explorer2::Formats
