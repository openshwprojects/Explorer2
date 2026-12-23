#pragma once
// SeaArcArchive.h — SEA ARC / PKPAK / PAK / Spark archive reader (.arc — 0x1A + method): stored, RLE90, squeezed,
// crunched, squashed, crushed and distilled files, folders of ARC 6 and Spark.

#include "../common/ArchiveFormatCommon.h"
#include <climits>

namespace Explorer2::Formats {

namespace DetailSeaArc {

// Method 4: Richard Greenlaw / CP/M USQ Binary Huffman Squeeze + RLE90
inline bool DecodeArcSqueeze4(
    const uint8_t* src,
    size_t srcLen,
    uint32_t origSize,
    std::vector<uint8_t>& outBytes,
    size_t maxOut = 128u * 1024u * 1024u)
{
    outBytes.clear();
    if (origSize == 0u) return true;
    if (!src || srcLen < 2u || origSize > maxOut) return false;

    const uint16_t numNodes = ByteIO::RdU16LE(src + 0u);
    if (numNodes == 0u || numNodes > 258u) return false;
    const size_t treeBytes = 2u + static_cast<size_t>(numNodes) * 4u;
    if (treeBytes > srcLen) return false;

    struct SqNode {
        int16_t child[2];
    };
    std::vector<SqNode> nodes(numNodes);
    for (uint16_t i = 0; i < numNodes; ++i) {
        const uint8_t* np = src + 2u + static_cast<size_t>(i) * 4u;
        nodes[i].child[0] = static_cast<int16_t>(ByteIO::RdU16LE(np + 0u));
        nodes[i].child[1] = static_cast<int16_t>(ByteIO::RdU16LE(np + 2u));
    }

    std::vector<uint8_t> huffOut;
    huffOut.reserve(std::min<size_t>(origSize + 256u, maxOut));

    constexpr int kSpEof = 256;
    int curNode = 0;
    bool sawEof = false;

    for (size_t byteIdx = treeBytes; byteIdx < srcLen && !sawEof; ++byteIdx) {
        const uint8_t b = src[byteIdx];
        for (int bit = 0; bit < 8; ++bit) {
            const int branch = (b >> bit) & 1;
            if (curNode < 0 || curNode >= static_cast<int>(numNodes)) return false;
            const int next = nodes[static_cast<size_t>(curNode)].child[branch];
            if (next < 0) {
                const int sym = -(next + 1);
                if (sym == kSpEof) {
                    sawEof = true;
                    break;
                }
                if (sym < 0 || sym > 255 || huffOut.size() >= maxOut) return false;
                huffOut.push_back(static_cast<uint8_t>(sym));
                curNode = 0;
            } else {
                curNode = next;
            }
        }
    }

    return DetailUnixAndLegacyArc::DecodeRle90(huffOut.data(), huffOut.size(), outBytes, maxOut, origSize);
}

// Methods 5, 6, 7: LZW with codes of 12 bits, highest bit first. A code is the place of its string in a hash
// table, so the hash and the way out of a collision are part of the format. No clear code: a full table stays.
inline bool DecodeArcCrunch12(const uint8_t* src, size_t srcLen, bool fastHash, size_t maxOut, std::vector<uint8_t>& out) {
    constexpr uint16_t kNone = 0xFFFFu;
    struct Slot { uint16_t parent = 0xFFFFu, next = 0; uint8_t last = 0; bool used = false; };
    out.clear();
    std::vector<Slot> table(4096u);
    size_t filled = 0;
    auto add = [&](uint16_t parent, uint8_t last) {
        if (filled >= 4096u) return;
        const uint32_t sum = (static_cast<uint32_t>(parent) + last) & 0xFFFFu;
        const uint32_t mid = sum | 0x0800u;
        size_t at = fastHash ? (sum * 15073u) & 0xFFFu : ((mid * mid) >> 6) & 0xFFFu;
        if (table[at].used) {
            for (int guard = 0; table[at].next != 0u && guard < 4096; ++guard) at = table[at].next;
            size_t free = (at + 101u) & 0xFFFu;
            while (table[free].used) free = (free + 1u) & 0xFFFu;
            table[at].next = static_cast<uint16_t>(free); // 0 reads as "no next one", in ARC as well
            at = free;
        }
        table[at] = Slot{ parent, 0, last, true };
        ++filled;
    };
    for (int c = 0; c < 256; ++c) add(kNone, static_cast<uint8_t>(c));

    std::vector<uint8_t> text;
    uint16_t before = kNone;
    uint8_t first = 0;
    for (size_t bit = 0; bit + 12u <= srcLen * 8u && out.size() < maxOut; bit += 12u) {
        const uint8_t* p = src + bit / 8u;
        const uint16_t code = static_cast<uint16_t>((bit & 7u) ? ((p[0] & 0x0Fu) << 8) | p[1] : (p[0] << 4) | (p[1] >> 4));
        text.clear();
        uint16_t at = code;
        if (!table[at].used) { // the string that this very code is about to add
            if (before == kNone) return false;
            text.push_back(first);
            at = before;
        }
        for (; at != kNone; at = table[at].parent) {
            if (!table[at].used || text.size() > 4096u) return false;
            text.push_back(table[at].last);
        }
        first = text.back();
        out.insert(out.end(), text.rbegin(), text.rend());
        if (before != kNone) add(before, first);
        before = code;
    }
    if (out.size() > maxOut) out.resize(maxOut);
    return true;
}

// Bits from the lowest one up
struct ArcLsbBits {
    const uint8_t* data;
    size_t size;
    size_t bit = 0;
    bool overread = false;

    uint32_t Read(int count) {
        uint32_t v = 0;
        for (int k = 0; k < count; ++k, ++bit) {
            if (bit / 8u >= size) { overread = true; return 0; }
            v |= static_cast<uint32_t>((data[bit / 8u] >> (bit & 7u)) & 1u) << k;
        }
        return v;
    }
};

// Method 10, "crushed" by PAK: LZW with 8192 strings. When the table is full, the string that was used least gives
// way. While strings are rare among the last 500 codes, a bit tells literals from strings; code 256 ends the data.
inline bool DecodeArcCrush(const uint8_t* src, size_t srcLen, size_t maxOut, std::vector<uint8_t>& out) {
    constexpr int kTable = 8192, kFirst = 257, kRecent = 500;
    out.clear();
    std::vector<int16_t> parent(kTable, -1);
    std::vector<uint8_t> last(kTable, 0);
    std::vector<int> usage(kTable, 0);
    for (int c = 0; c < 256; ++c) last[c] = static_cast<uint8_t>(c);
    bool recent[kRecent] = {};
    int strings = 0, ring = 0, count = kFirst, before = -1, scan = kFirst;
    int width = 1, widerAt = 2;
    bool flagged = true;
    std::vector<uint8_t> text;
    auto spell = [&](int code) { // backwards; the walk also ends on a loop of damaged data
        text.clear();
        for (; code >= 0 && text.size() <= static_cast<size_t>(kTable); code = parent[code]) text.push_back(last[code]);
        return code < 0;
    };
    ArcLsbBits in{ src, srcLen };
    while (out.size() < maxOut) {
        int code;
        if (flagged) {
            code = in.Read(1) ? static_cast<int>(in.Read(width)) + 256 : static_cast<int>(in.Read(8));
        } else {
            code = static_cast<int>(in.Read(width));
            if (code < 256) code ^= 0xFF;
        }
        if (in.overread || code == 256) return code == 256;
        if (code > count || code >= kTable || (code == count && before < 0)) return false;

        usage[code] = 4;
        if (code != count) {
            if (!spell(code)) return false;
            for (int at = parent[code]; at >= 0; at = parent[at]) usage[at] = 4;
        }
        strings -= recent[ring];
        recent[ring] = code >= 256;
        strings += recent[ring];
        ring = (ring + 1) % kRecent;
        const bool fewStrings = strings < 375;
        if (fewStrings != flagged) {
            flagged = fewStrings;
            widerAt = (1 << width) - (flagged ? 0 : 256);
        }

        int slot = -1;
        if (count < kTable) {
            if (before >= 0) slot = count++;
        } else {
            int least = INT_MAX, at = scan;
            do {
                if (++at == kTable) at = kFirst;
                if (usage[at] < least) { least = usage[at]; slot = at; }
                if (--usage[at] == 0) break;
            } while (at != scan);
            scan = at;
        }
        if (slot >= 0) {
            parent[slot] = static_cast<int16_t>(before);
            if (!spell(code == slot ? before : code) || text.empty()) return false;
            last[slot] = text.back();
            usage[slot] = 2;
        }
        before = code;
        if (!spell(code)) return false;
        out.insert(out.end(), text.rbegin(), text.rend());
        if (count - kFirst >= widerAt) {
            ++width;
            widerAt = (1 << width) - (flagged ? 0 : 256);
        }
    }
    if (out.size() > maxOut) out.resize(maxOut);
    return true;
}

// Method 11, "distilled" by PAK: LZ77 in 8 KB with one Huffman tree for literals and lengths, which comes first,
// and a fixed code for the upper six bits of the distance. How many lower bits follow depends on the place.
inline bool DecodeArcDistill(const uint8_t* src, size_t srcLen, size_t outLen, std::vector<uint8_t>& out) {
    out.clear();
    if (srcLen < 3u) return false;
    const size_t nodes = ByteIO::RdU16LE(src);
    const int nodeBits = src[2];
    if (nodes < 2u || nodes > 628u || nodeBits < 1 || nodeBits > 16) return false;
    ArcLsbBits in{ src + 3, srcLen - 3u };
    std::vector<uint32_t> tree(nodes);
    for (uint32_t& v : tree) v = in.Read(nodeBits);
    if (in.overread) return false;

    static constexpr uint8_t kUpper[64] = { // lowest bit first
        0x00, 0x02, 0x04, 0x0C, 0x01, 0x06, 0x0A, 0x0E, 0x11, 0x16, 0x1A, 0x1E, 0x05, 0x09, 0x0D, 0x15,
        0x19, 0x1D, 0x25, 0x29, 0x2D, 0x35, 0x39, 0x3D, 0x03, 0x07, 0x0B, 0x13, 0x17, 0x1B, 0x23, 0x27,
        0x2B, 0x33, 0x37, 0x3B, 0x43, 0x47, 0x4B, 0x53, 0x57, 0x5B, 0x63, 0x67, 0x6B, 0x73, 0x77, 0x7B,
        0x0F, 0x1F, 0x2F, 0x3F, 0x4F, 0x5F, 0x6F, 0x7F, 0x8F, 0x9F, 0xAF, 0xBF, 0xCF, 0xDF, 0xEF, 0xFF };
    auto upperBits = [](size_t i) { return i < 1 ? 3 : i < 4 ? 4 : i < 12 ? 5 : i < 24 ? 6 : i < 48 ? 7 : 8; };
    uint8_t upperOf[256] = {};
    for (size_t i = 0; i < 64; ++i) {
        for (size_t v = kUpper[i]; v < 256u; v += size_t{ 1 } << upperBits(i)) upperOf[v] = static_cast<uint8_t>(i);
    }

    while (out.size() < outLen) {
        size_t at = nodes - 2u;
        for (int depth = 0; at < nodes; ++depth) {
            if (at + 1u >= nodes || depth > 628) return false;
            at = tree[at + in.Read(1)];
        }
        const size_t symbol = at - nodes;
        if (in.overread) return false;
        if (symbol < 256u) { out.push_back(static_cast<uint8_t>(symbol)); continue; }
        if (symbol == 256u) break;
        const size_t length = symbol - 254u;
        if (length > 60u) return false;

        uint32_t peek = 0;
        for (int k = 0; k < 8; ++k) {
            const size_t bit = in.bit + static_cast<size_t>(k);
            if (bit / 8u < in.size) peek |= static_cast<uint32_t>((in.data[bit / 8u] >> (bit & 7u)) & 1u) << k;
        }
        const size_t upper = upperOf[peek];
        in.Read(upperBits(upper));
        int lower = 0;
        while (lower < 7 && out.size() + 60u >= (size_t{ 64 } << lower)) ++lower;
        const size_t dist = (upper << lower) + in.Read(lower) + 1u;
        if (in.overread) return false;
        for (size_t k = 0; k < length && out.size() < outLen; ++k) out.push_back(dist <= out.size() ? out[out.size() - dist] : uint8_t{ 0 });
    }
    return out.size() == outLen;
}

struct SeaArcEntryRecord {
    std::wstring pathInArchive;
    uint32_t origSize = 0;
    uint32_t compSize = 0;
    size_t   dataOffset = 0;
    uint16_t crc16 = 0;
    uint16_t dosDate = 0;
    uint16_t dosTime = 0;
    uint8_t  method = 0; // 1..11, 0x7F as Unix compress does it
    bool     isFolder = false;
};

inline bool ValidateSeaArcNameField(const uint8_t* field13, std::string& outName) {
    const size_t len = strnlen(reinterpret_cast<const char*>(field13), 13u);
    outName.assign(reinterpret_cast<const char*>(field13), len);
    if (len == 0u || len == 13u || field13[0] == ' ') return false;
    return std::none_of(outName.begin(), outName.end(), [](char c) { return static_cast<uint8_t>(c) < 0x20u || c == 0x7F; });
}

// Header: 1A, method, name[13], packed size, DOS date and time, CRC-16, original size (not in method 1). Spark for
// RISC OS adds 80h to the method and three numbers of its own. 1E opens a folder whose files follow, 1F closes it.
inline bool EnumerateSeaArcEntries(const uint8_t* data, size_t size, std::vector<SeaArcEntryRecord>& outEntries) {
    outEntries.clear();
    if (!data || size < 27u || data[0] != 0x1Au) return false;

    size_t pos = 0;
    std::vector<std::wstring> folders;
    while (size - pos >= 2u && outEntries.size() < 32768u) {
        if (data[pos] != 0x1Au) return false;
        const uint8_t raw = data[pos + 1u];
        if (raw == 0x1Fu || (raw & 0x7Fu) == 0u) { // the end of a folder, or of the archive
            if (raw == 0u || folders.empty()) break;
            folders.pop_back();
            pos += 2u;
            continue;
        }
        const bool spark = (raw & 0x80u) != 0u;
        const uint8_t method = raw & 0x7Fu;
        const size_t hdrLen = (method == 1u ? 25u : 29u) + (spark ? 12u : 0u);
        if (size - pos < hdrLen) return false;
        const uint8_t* h = data + pos;

        std::string rawName;
        if (!ValidateSeaArcNameField(h + 2u, rawName)) return false;
        if (spark) std::replace(rawName.begin(), rawName.end(), '/', '.'); // RISC OS: the other way round
        while (rawName.size() > 1u && (rawName.back() == ' ' || rawName.back() == '.')) rawName.pop_back();
        std::wstring path = ArchivePath::Normalize(PathUtils::OemNameToWide(rawName));
        if (path.empty()) return false;
        if (!folders.empty()) path = folders.back() + L"/" + path;

        SeaArcEntryRecord rec;
        rec.pathInArchive = path;
        rec.compSize      = ByteIO::RdU32LE(h + 15u);
        rec.dosDate       = ByteIO::RdU16LE(h + 19u);
        rec.dosTime       = ByteIO::RdU16LE(h + 21u);
        rec.crc16         = ByteIO::RdU16LE(h + 23u);
        rec.origSize      = (method == 1u) ? rec.compSize : ByteIO::RdU32LE(h + 25u);
        rec.dataOffset    = pos + hdrLen;
        rec.method        = method;
        pos += hdrLen;
        const bool sparkFolder = spark && method == 2u && (ByteIO::RdU32LE(h + 29u) & 0xFFFFFF00u) == 0xFFFDDC00u;
        if (method == 0x1Eu || sparkFolder) { // its size counts the entries that follow
            if (folders.size() >= 64u) return false;
            folders.push_back(path);
            rec.isFolder = true;
            rec.compSize = rec.origSize = 0;
            outEntries.push_back(std::move(rec));
            continue;
        }
        if (rec.compSize > size - pos) return false;
        if (method == 2u && rec.compSize != rec.origSize) return false;
        pos += rec.compSize;
        if (method >= 20u && method < 30u) continue; // comments and the like of ARC 6
        outEntries.push_back(std::move(rec));
    }
    return !outEntries.empty();
}

} // namespace DetailSeaArc

inline bool InspectSeaArcArchive(const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    std::vector<DetailSeaArc::SeaArcEntryRecord> entries;
    if (!DetailSeaArc::EnumerateSeaArcEntries(data, size, entries)) return false;

    outInfo.formatName = L"SEA ARC / PKPAK Archive (.arc)";
    outInfo.entries.reserve(entries.size());
    for (const auto& r : entries) {
        ArchiveItemEntry item;
        item.pathInArchive     = r.pathInArchive;
        item.name              = ArchivePath::BaseName(r.pathInArchive);
        item.uncompressedSize  = r.origSize;
        item.compressedSize    = r.compSize;
        item.crc32             = r.crc16;
        item.dosDate           = r.dosDate;
        item.dosTime           = r.dosTime;
        item.isDirectory       = r.isFolder;
        item.rawDataOffset     = (!r.isFolder && r.method <= 2u) ? r.dataOffset : 0ULL;
        item.compressionMethod = (r.method <= 2u) ? 0u : r.method;
        outInfo.entries.push_back(std::move(item));
    }
    outInfo.valid = !outInfo.entries.empty();
    return outInfo.valid;
}

inline bool ExtractSeaArcEntry(
    const uint8_t* data,
    size_t size,
    const std::wstring& normTarget,
    std::vector<uint8_t>& outBytes)
{
    std::vector<DetailSeaArc::SeaArcEntryRecord> entries;
    if (!DetailSeaArc::EnumerateSeaArcEntries(data, size, entries)) return false;

    const std::wstring want = ArchivePath::Normalize(normTarget);
    for (const auto& r : entries) {
        if (r.isFolder || _wcsicmp(r.pathInArchive.c_str(), want.c_str()) != 0) continue;
        if (r.origSize > 128u * 1024u * 1024u) return false;
        if (r.origSize == 0u) {
            outBytes.clear();
            return true;
        }
        if (r.dataOffset > size || r.compSize > size - r.dataOffset) return false;

        const uint8_t* src = data + r.dataOffset;
        const size_t cLen  = r.compSize;
        constexpr size_t kMaxPacked = 128u * 1024u * 1024u;
        if (cLen == 0u) return false;
        bool ok = false;

        if (r.method == 1u || r.method == 2u) { // Unpacked
            if (cLen != r.origSize) return false;
            outBytes.assign(src, src + r.origSize);
            ok = true;
        } else if (r.method == 3u) { // RLE90 Pack
            ok = DetailUnixAndLegacyArc::DecodeRle90(src, cLen, outBytes, 128u * 1024u * 1024u, r.origSize);
        } else if (r.method == 4u) { // Huffman Squeeze + RLE90
            ok = DetailSeaArc::DecodeArcSqueeze4(src, cLen, r.origSize, outBytes);
        } else if (r.method == 5u) { // LZW alone
            ok = DetailSeaArc::DecodeArcCrunch12(src, cLen, false, r.origSize, outBytes);
        } else if (r.method == 6u || r.method == 7u || r.method == 8u || r.method == 10u) { // LZW over RLE90
            std::vector<uint8_t> packed;
            if (r.method == 8u) { // codes of 9 to 12 bits; the first byte says 12
                const int maxBits = src[0];
                ok = maxBits >= 9 && maxBits <= 16 && DetailUnixAndLegacyArc::DecodeUnixCompressLzw(src + 1u, cLen - 1u, maxBits, true, packed, kMaxPacked);
            } else {
                ok = r.method == 10u ? DetailSeaArc::DecodeArcCrush(src, cLen, kMaxPacked, packed)
                                     : DetailSeaArc::DecodeArcCrunch12(src, cLen, r.method == 7u, kMaxPacked, packed);
            }
            ok = ok && DetailUnixAndLegacyArc::DecodeRle90(packed.data(), packed.size(), outBytes, kMaxPacked, r.origSize);
        } else if (r.method == 9u) { // Squashed: codes of 9 to 13 bits, no RLE90
            ok = DetailUnixAndLegacyArc::DecodeUnixCompressLzw(src, cLen, 13, true, outBytes, kMaxPacked, r.origSize);
        } else if (r.method == 11u) {
            ok = DetailSeaArc::DecodeArcDistill(src, cLen, r.origSize, outBytes);
        } else if (r.method == 0x7Fu) { // Spark: Unix compress, the first byte gives the bits
            const int maxBits = src[0] & 0x1Fu;
            ok = maxBits >= 9 && maxBits <= 16 && DetailUnixAndLegacyArc::DecodeUnixCompressLzw(src + 1u, cLen - 1u, maxBits, true, outBytes, kMaxPacked, r.origSize);
        } else {
            return false;
        }

        if (!ok || outBytes.size() != r.origSize) {
            outBytes.clear();
            return false;
        }
        if (DetailUnixAndLegacyArc::Crc16Arc(outBytes.data(), outBytes.size()) != r.crc16) {
            outBytes.clear();
            return false;
        }
        return true;
    }
    return false;
}

} // namespace Explorer2::Formats
