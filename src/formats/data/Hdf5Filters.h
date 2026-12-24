#pragma once
// Hdf5Filters.h - the packings of HDF5 chunks: the six of the HDF5 library itself (deflate, shuffle, Fletcher-32, szip, n-bit,
// scale-offset) and the common ones of its register of others (LZF, Blosc, LZ4, bitshuffle, Zstandard, bzip2, Snappy).
// NOTE: Included inside `namespace Explorer2` in src/DocReadersSciAiData.cpp. Do NOT add `#include` directives here.

namespace Formats {
namespace AiDataDetail {
namespace Hdf5Filters {

using ::Explorer2::ByteIO::RdU32BE;
using ::Explorer2::ByteIO::RdU64BE;

// Bits from the highest of each byte down
struct Bits {
    const uint8_t* p;
    size_t size;
    size_t at = 0;                  // in bits
    bool over = false;

    uint64_t Get(unsigned n) {
        if (n > 64 || size * 8 - at < n) { over = true; return 0; }
        uint64_t v = 0;
        while (n) {
            const unsigned room = 8 - static_cast<unsigned>(at & 7), take = std::min(room, n);
            v = v << take | (p[at >> 3] >> (room - take) & ((1u << take) - 1u));
            at += take;
            n -= take;
        }
        return v;
    }
    // The number of zeros before the next one, which is passed over
    uint32_t Zeros() {
        uint32_t n = 0;
        while (at < size * 8) {
            if ((at & 7) == 0 && p[at >> 3] == 0) { n += 8; at += 8; continue; }
            const bool one = (p[at >> 3] >> (7 - (at & 7)) & 1) != 0;
            ++at;
            if (one) return n;
            ++n;
        }
        over = true;
        return 0;
    }
};

inline void PutValue(uint8_t* to, size_t size, bool big, uint64_t v) {
    for (size_t i = 0; i < size; ++i) to[big ? size - 1 - i : i] = i < 8 ? static_cast<uint8_t>(v >> (8 * i)) : 0;
}

// szip, i.e. the lossless coding of CCSDS 121.0-B: blocks of a few samples, each written in the way that suits it best.
// Parameters: options, samples per block, bits per sample, samples per line (a line begins with a plain sample).
inline bool UnpackSzip(const uint8_t* src, size_t srcLen, const std::vector<uint32_t>& cd, size_t maxOut, std::vector<uint8_t>& out) {
    if (cd.size() < 4 || srcLen < 4) return false;
    const uint32_t options = cd[0], block = cd[1], pixel = cd[2], line = cd[3];
    const size_t total = RdU32LE(src);
    if (total > maxOut || block < 2 || block > 256 || line == 0 || line > 65536) return false;
    const bool planes = pixel == 32 || pixel == 64;             // wide values are coded byte by byte, all first bytes first
    const unsigned bits = planes ? 8 : pixel;
    if (bits == 0 || bits > 32) return false;
    const size_t bytes = bits <= 8 ? 1 : bits <= 16 ? 2 : 4, samples = total / bytes;
    const unsigned idBits = bits > 16 ? 5 : bits > 8 ? 4 : 3;
    const bool differences = (options & 32u) != 0, big = (options & 16u) != 0;
    const size_t blocks = (line + block - 1) / block;
    const uint32_t top = bits == 32 ? 0xFFFFFFFFu : (1u << bits) - 1u;
    out.assign(total, 0);
    Bits in{ src + 4, srcLen - 4 };
    std::vector<uint32_t> row(blocks * block);
    const size_t width = pixel / 8, count = planes ? total / width : 0;

    for (size_t done = 0; done < samples;) {
        const size_t want = std::min<size_t>(line, samples - done);
        for (size_t b = 0; b < blocks && b * block < want;) {
            uint32_t* const v = row.data() + b * block;
            const uint32_t first = differences && b == 0 ? 1 : 0;
            const uint64_t id = in.Get(idBits);
            if (id == 0) {
                const bool pairs = in.Get(1) != 0;
                if (first) v[0] = static_cast<uint32_t>(in.Get(bits));
                if (!pairs) {                                   // blocks of nothing but zeros
                    size_t n = static_cast<size_t>(in.Zeros()) + 1;
                    if (n == 5) n = std::min(blocks - b, 64 - b % 64);
                    else if (n > 5) --n;
                    n = std::min(n, blocks - b);
                    std::fill(v + first, v + n * block, 0u);
                    b += n;
                    if (in.over) return false;
                    continue;
                }
                for (uint32_t i = first; i < block; ++i) {      // two samples in one number
                    const uint32_t m = in.Zeros();
                    if (m > 65535) return false;
                    uint32_t k = 0;
                    while ((k + 1) * (k + 2) / 2 <= m) ++k;
                    const uint32_t second = m - k * (k + 1) / 2;
                    if ((i & 1) == 0) v[i++] = k - second;
                    if (i < block) v[i] = second;
                }
            } else if (id == (1u << idBits) - 1u) {
                for (uint32_t i = 0; i < block; ++i) v[i] = static_cast<uint32_t>(in.Get(bits));
            } else {
                const unsigned low = static_cast<unsigned>(id) - 1;
                if (first) v[0] = static_cast<uint32_t>(in.Get(bits));
                for (uint32_t i = first; i < block; ++i) v[i] = static_cast<uint32_t>(static_cast<uint64_t>(in.Zeros()) << low);
                if (low) for (uint32_t i = first; i < block; ++i) v[i] |= static_cast<uint32_t>(in.Get(low));
            }
            if (in.over) return false;
            ++b;
        }
        uint32_t x = row[0] & top;
        for (size_t i = 0; i < want; ++i) {
            if (!differences) {
                x = row[i] & top;
            } else if (i) {                                     // the difference, folded so that it stays in range
                const uint32_t d = row[i], half = (d >> 1) + (d & 1), side = x > (top >> 1) ? top : 0u;
                if (half <= (side ^ x)) x = (d & 1 ? x - half : x + half) & top;
                else x = (side ^ d) & top;
            }
            const size_t s = done + i;
            if (planes) { if (s < count * width) out[s % count * width + s / count] = static_cast<uint8_t>(x); }
            else PutValue(out.data() + s * bytes, bytes, big, x);
        }
        done += want;
    }
    return true;
}

// n-bit: only the bits that a type uses. The parameters describe the type: 1 a number (size, byte order, bits, offset),
// 2 an array (size, its type), 3 a structure (size, members with offset and type), 4 anything else (size)
inline bool NbitValue(Bits& in, const std::vector<uint32_t>& cd, size_t& at, uint8_t* to, size_t room, int depth) {
    if (depth > 16 || at + 2 > cd.size()) return false;
    const uint32_t kind = cd[at++], size = cd[at++];
    if (size == 0 || size > room) return false;
    if (kind == 1) {
        if (at + 3 > cd.size()) return false;
        const bool big = cd[at++] != 0;
        const uint32_t bits = cd[at++], offset = cd[at++];
        if (bits == 0 || bits > 64 || size > 8 || offset + bits > size * 8) return false;
        PutValue(to, size, big, in.Get(bits) << offset);
        return !in.over;
    }
    if (kind == 2) {
        if (at + 2 > cd.size() || cd[at + 1] == 0) return false;
        const size_t from = at, each = cd[at + 1], n = size / each;
        for (size_t i = 0; i < n; ++i) {
            at = from;
            if (!NbitValue(in, cd, at, to + i * each, each, depth + 1)) return false;
        }
        return n > 0;
    }
    if (kind == 3) {
        if (at >= cd.size()) return false;
        const uint32_t members = cd[at++];
        for (uint32_t i = 0; i < members; ++i) {
            if (at >= cd.size()) return false;
            const uint32_t offset = cd[at++];
            if (offset >= size || !NbitValue(in, cd, at, to + offset, size - offset, depth + 1)) return false;
        }
        return true;
    }
    if (kind != 4) return false;
    for (uint32_t i = 0; i < size; ++i) to[i] = static_cast<uint8_t>(in.Get(8));
    return !in.over;
}
inline bool UnpackNbit(const std::vector<uint8_t>& src, const std::vector<uint32_t>& cd, size_t maxOut, std::vector<uint8_t>& out) {
    if (cd.size() < 5) return false;
    if (cd[1]) { out = src; return true; }                      // the type uses all its bits
    const size_t count = cd[2], size = cd[4];
    if (size == 0 || count > maxOut / size) return false;
    out.assign(count * size, 0);
    Bits in{ src.data(), src.size() };
    for (size_t i = 0; i < count; ++i) {
        size_t at = 3;
        if (!NbitValue(in, cd, at, out.data() + i * size, size, 0)) return false;
    }
    return true;
}

// Scale-offset: the distance from the smallest value in as few bits as the largest needs; fractions are first multiplied by a
// power of ten
inline bool UnpackScaleOffset(const std::vector<uint8_t>& src, const std::vector<uint32_t>& cd, size_t maxOut, std::vector<uint8_t>& out) {
    if (cd.size() < 8 || src.size() < 5) return false;
    const uint32_t scale = cd[1], count = cd[2], size = cd[4];
    const bool fractions = cd[3] == 1, big = cd[6] == 1, hasFill = cd[7] == 1;
    if ((size != 1 && size != 2 && size != 4 && size != 8) || count > maxOut / size || (fractions && size < 4)) return false;
    const uint32_t bits = RdU32LE(src.data()), known = src[4];
    if (bits > size * 8) return false;
    uint64_t least = 0, fill = 0;
    for (uint32_t i = 0; i < std::min(known, 8u) && 5 + i < src.size(); ++i) least |= static_cast<uint64_t>(src[5 + i]) << (8 * i);
    for (size_t i = 0; i < 2 && 8 + i < cd.size(); ++i) fill |= static_cast<uint64_t>(cd[8 + i]) << (32 * i);
    constexpr size_t kHead = 21;
    out.assign(static_cast<size_t>(count) * size, 0);
    const uint8_t* const body = src.data() + std::min(kHead, src.size());
    const size_t bodyLen = src.size() - std::min(kHead, src.size());
    if (bits == size * 8) {                                     // nothing to gain: stored as it was
        if (bodyLen < out.size()) return false;
        for (uint32_t i = 0; i < count; ++i) for (uint32_t b = 0; b < size; ++b) out[i * size + (big ? size - 1 - b : b)] = body[i * size + b];
        return true;
    }
    Bits in{ body, bodyLen };
    const uint64_t none = bits ? (~0ull >> (64 - bits)) : 0ull;
    double leastF = 0.0, step = 1.0;
    if (fractions) {
        if (size == 4) { float f; const uint32_t v = static_cast<uint32_t>(least); std::memcpy(&f, &v, 4); leastF = f; }
        else std::memcpy(&leastF, &least, 8);
        step = std::pow(10.0, static_cast<double>(static_cast<int32_t>(scale)));
    }
    for (uint32_t i = 0; i < count; ++i) {
        uint64_t v = bits ? in.Get(bits) : 0;
        if (in.over) return false;
        if (hasFill && v == none) v = fill;
        else if (!fractions) v += least;
        else if (size == 4) { const float f = static_cast<float>(static_cast<float>(static_cast<int32_t>(v)) / static_cast<float>(step) + static_cast<float>(leastF)); uint32_t u; std::memcpy(&u, &f, 4); v = u; }
        else { const double d = static_cast<double>(static_cast<int64_t>(v)) / step + leastF; std::memcpy(&v, &d, 8); }
        PutValue(out.data() + static_cast<size_t>(i) * size, size, big, v);
    }
    return true;
}

// LZ4 blocks behind each other: total size (8 bytes), block size, then each block with its packed size, all big-endian. The
// same frame holds bitshuffled data, there with blocks whose bits are sorted by their place in the value (`value` bytes)
inline bool UnpackBlocks(const std::vector<uint8_t>& src, size_t value, bool zstd, size_t maxOut, std::vector<uint8_t>& out) {
    if (src.size() < 12) return false;
    const uint64_t total = RdU64BE(src.data());
    size_t block = RdU32BE(src.data() + 8), at = 12;
    if (total > maxOut || (block == 0 && total)) return false;
    out.clear();
    out.reserve(static_cast<size_t>(total));
    std::vector<uint8_t> work, plain;
    while (out.size() < total) {
        size_t want = std::min<size_t>(block, static_cast<size_t>(total) - out.size());
        if (value) {
            if (want < block) want = want / (8 * value) * (8 * value);
            if (want == 0) {                                    // fewer than eight values: stored plainly
                const size_t rest = static_cast<size_t>(total) - out.size();
                if (rest > src.size() - at) return false;
                out.insert(out.end(), src.begin() + static_cast<std::ptrdiff_t>(at), src.begin() + static_cast<std::ptrdiff_t>(at + rest));
                break;
            }
        }
        if (src.size() - at < 4) return false;
        const size_t packed = RdU32BE(src.data() + at);
        at += 4;
        if (packed > src.size() - at) return false;
        work.clear();
        if (!value && packed == want) work.assign(src.begin() + static_cast<std::ptrdiff_t>(at), src.begin() + static_cast<std::ptrdiff_t>(at + packed));
        else if (zstd ? !StreamCodecs::DecompressZstdFrame(src.data() + at, packed, work, want) : !Lz4::DecodeBlockAppend(src.data() + at, packed, work, 0, want)) return false;
        if (work.size() != want) return false;
        at += packed;
        if (value) {
            plain.resize(want);
            Blosc::UndoBitShuffle(work.data(), plain.data(), want, value);
            out.insert(out.end(), plain.begin(), plain.end());
        } else {
            out.insert(out.end(), work.begin(), work.end());
        }
    }
    return true;
}

inline bool UnpackBitshuffle(const std::vector<uint8_t>& src, const std::vector<uint32_t>& cd, uint32_t typeSize, size_t maxOut, std::vector<uint8_t>& out) {
    const size_t value = cd.size() > 2 && cd[2] ? cd[2] : std::max(1u, typeSize);
    const uint32_t packer = cd.size() > 4 ? cd[4] : 0;
    if (packer == 2 || packer == 3) return UnpackBlocks(src, value, packer == 3, maxOut, out);
    if (packer != 0) return false;
    size_t block = cd.size() > 3 && cd[3] ? cd[3] : std::max<size_t>(8192 / value / 8 * 8, 128);
    out.resize(src.size());
    size_t at = 0;
    while (at < src.size()) {
        size_t n = std::min(block * value, src.size() - at);
        if (n < block * value) n = n / (8 * value) * (8 * value);
        if (n == 0) { std::memcpy(out.data() + at, src.data() + at, src.size() - at); break; }
        Blosc::UndoBitShuffle(src.data() + at, out.data() + at, n, value);
        at += n;
    }
    return true;
}

inline std::wstring Name(uint16_t id) {
    switch (id) {
    case 1: return L"deflate";
    case 2: return L"shuffle";
    case 3: return L"Fletcher-32";
    case 4: return L"szip";
    case 5: return L"n-bit";
    case 6: return L"scale-offset";
    case 307: return L"bzip2";
    case 32000: return L"LZF";
    case 32001: return L"Blosc";
    case 32003: return L"Snappy";
    case 32004: return L"LZ4";
    case 32008: return L"bitshuffle";
    case 32013: return L"ZFP";
    case 32015: return L"Zstandard";
    case 32017: return L"SZ";
    case 32026: return L"Blosc2";
    default: return L"filter " + std::to_wstring(id);
    }
}
inline bool Known(uint16_t id) {
    return (id >= 1 && id <= 6) || id == 307 || id == 32000 || id == 32001 || id == 32003 || id == 32004 || id == 32008 || id == 32015;
}

// Takes one packing off `data`
inline bool Undo(uint16_t id, const std::vector<uint32_t>& cd, uint32_t typeSize, size_t chunkBytes, std::vector<uint8_t>& data) {
    const size_t maxOut = chunkBytes + 65536;
    std::vector<uint8_t> out;
    bool ok = false;
    switch (id) {
    case 1: ok = ZipDeflate::InflateZlib(data.data(), data.size(), out, maxOut) || ZipDeflate::InflateRaw(data.data(), data.size(), out, maxOut); break;
    case 2: {
        const size_t value = !cd.empty() && cd[0] ? cd[0] : typeSize;
        if (value < 2 || data.size() < value) return true;
        out.resize(data.size());
        Blosc::UndoByteShuffle(data.data(), out.data(), data.size(), value);
        ok = true;
        break;
    }
    case 3: if (data.size() < 4) return false; data.resize(data.size() - 4); return true;
    case 4: ok = UnpackSzip(data.data(), data.size(), cd, maxOut, out); break;
    case 5: ok = UnpackNbit(data, cd, maxOut, out); break;
    case 6: ok = UnpackScaleOffset(data, cd, maxOut, out); break;
    case 307: ok = StreamCodecs::DecompressBzip2Stream(data.data(), data.size(), out, maxOut); break;
    case 32000: ok = StreamCodecs::DecompressLibLzf(data.data(), data.size(), out, chunkBytes, maxOut); break;
    case 32001: ok = Blosc::Decompress(data.data(), data.size(), out, maxOut); break;
    case 32003: ok = StreamCodecs::SnappyDecompress(data.data(), data.size(), out, maxOut); break;
    case 32004: ok = UnpackBlocks(data, 0, false, maxOut, out); break;
    case 32008: ok = UnpackBitshuffle(data, cd, typeSize, maxOut, out); break;
    case 32015: ok = StreamCodecs::DecompressZstdFrame(data.data(), data.size(), out, maxOut); break;
    default: return false;
    }
    if (ok) data = std::move(out);
    return ok;
}

} // namespace Hdf5Filters
} // namespace AiDataDetail
} // namespace Formats
