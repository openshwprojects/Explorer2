#pragma once
// PanasonicRw2.h - Panasonic Lumix (and Leica) sensor data in the camera's five packings (.rw2, .rwl)

namespace Formats {

namespace DetailVectorAndRawImg {

// Panasonic's own tags stand in the first directory of the file, beside those of TIFF
inline void ReadPanasonicTag(uint16_t tag, uint32_t count, const uint8_t* p, size_t avail, bool be, PanasonicMetaParams& out)
{
    if (avail < 2) return;
    const uint16_t v = Rd16(p, be);
    // The lists of encoding 8 begin with their length
    auto list = [&](size_t item, size_t most) -> size_t {
        const size_t bytes = std::min<size_t>(avail, count);
        return bytes < 2u + item ? 0u : std::min({ static_cast<size_t>(v), most, (bytes - 2u) / item });
    };
    auto longs = [&](std::vector<uint32_t>& to, size_t most) {
        to.clear();
        for (size_t i = 0, n = list(4, most); i < n; ++i) to.push_back(Rd32(p + 2 + i * 4, be));
    };
    auto shorts = [&](std::vector<uint32_t>& to, size_t most) {
        to.clear();
        for (size_t i = 0, n = list(2, most); i < n; ++i) to.push_back(Rd16(p + 2 + i * 2, be));
    };
    std::vector<uint32_t> tmp;
    switch (tag) {
        case 0x0002: out.width = v; break;
        case 0x0003: out.height = v; break;
        case 0x0004: case 0x0005: case 0x0006: case 0x0007: out.border[tag - 4u] = v; break; // top, left, bottom, right
        case 0x000A: out.bits = v; break;
        case 0x000E: case 0x000F: case 0x0010: out.white = out.white ? std::min(out.white, v) : v; break;
        case 0x0011: if (out.wb[1] == 0.0f) out.oldWb[0] = v; break;
        case 0x0012: if (out.wb[1] == 0.0f) out.oldWb[1] = v; break;
        case 0x001C: case 0x001D: case 0x001E: out.black[tag - 0x1Cu] = v; break;
        case 0x0024: case 0x0025: case 0x0026: out.wb[tag - 0x24u] = v; break;
        case 0x002D: out.version = v; break;
        case 0x0039: longs(tmp, 6); for (uint32_t s : tmp) if (s != 65536u) out.plain = false; break; // a tone curve: slopes
        case 0x003A: longs(tmp, 6); for (uint32_t s : tmp) if (s != 0u) out.plain = false; break;      // and points
        case 0x003C: case 0x003D: case 0x003E: case 0x003F: out.first[tag - 0x3Cu] = v; break;
        case 0x0040:
            out.codes = 0;
            for (size_t i = 0, n = list(4, 17); i < n; ++i, ++out.codes) {
                out.codeLen[i] = Rd16(p + 2 + i * 4, be);
                out.codeBits[i] = Rd16(p + 4 + i * 4, be);
            }
            break;
        case 0x0041: shorts(tmp, 17); for (uint32_t s : tmp) if (s != 0u) out.plain = false; break;
        case 0x0044: longs(out.stripOff, 25); break;
        case 0x0045: longs(out.stripPos, 25); break;
        case 0x0046: longs(out.stripBits, 25); break;
        case 0x0047: shorts(out.stripW, 25); break;
        case 0x0048: shorts(out.stripH, 25); break;
        default: break;
    }
}

// 16 bytes hold 9 to 14 samples. They are one little-endian number, which encodings 4 and 6 read from its top
struct PanasonicPacket {
    uint64_t lo = 0, hi = 0;
    int32_t Top(int n) {
        const int32_t v = static_cast<int32_t>(hi >> (64 - n));
        hi = hi << n | lo >> (64 - n);
        lo <<= n;
        return v;
    }
    uint16_t Low(int n) {
        const uint16_t v = static_cast<uint16_t>(lo & ((1u << n) - 1u));
        lo = lo >> n | hi << (64 - n);
        hi >>= n;
        return v;
    }
};

struct PanasonicPackets {
    const uint8_t* src;
    size_t size;
    bool swapped; // each block of 16 KB begins with its second part, which starts at 0x2008
    size_t missing = 0;

    uint64_t Half(size_t at) {
        if (swapped) at = (at & ~static_cast<size_t>(0x3FFF)) + ((at + 0x1FF8u) & 0x3FFFu);
        if (at + 8u > size) { missing += 8u; return 0; }
        uint64_t v = 0;
        for (int i = 7; i >= 0; --i) v = v << 8 | src[at + i];
        return v;
    }
    PanasonicPacket Get(size_t index) {
        PanasonicPacket p;
        p.lo = Half(index * 16u);
        p.hi = Half(index * 16u + 8u);
        return p;
    }
};

// Encodings 2 to 4 (most cameras up to 2017): 14 samples of 12 bits, as differences in steps of 1, 2 or 4
inline void UnpackPanasonicDeltas(PanasonicPackets& in, uint32_t width, uint32_t height, std::vector<uint16_t>& out)
{
    size_t index = 0;
    for (uint32_t y = 0; y < height; ++y) {
        uint16_t* row = &out[static_cast<size_t>(y) * width];
        for (uint32_t x = 0; x + 14u <= width; x += 14u) {
            PanasonicPacket p = in.Get(index++);
            int32_t pred[2] = {}, whole[2] = {};
            int shift = 0;
            for (uint32_t i = 0; i < 14u; ++i) {
                const uint32_t c = i & 1u;
                if (i % 3u == 2u) shift = 4 >> (3 - p.Top(2));
                if (whole[c]) {
                    const int32_t j = p.Top(8);
                    if (j) {
                        pred[c] -= 0x80 << shift;
                        if (pred[c] < 0 || shift == 4) pred[c] &= (1 << shift) - 1;
                        pred[c] += j << shift;
                    }
                } else {
                    whole[c] = p.Top(8);
                    if (whole[c] || i > 11u) pred[c] = whole[c] << 4 | p.Top(4);
                }
                row[x + i] = static_cast<uint16_t>(std::clamp(pred[c], 0, 65535));
            }
        }
    }
}

// Encoding 6: 11 samples of 14 bits or 14 of 12 bits, the first two whole, the others in steps of 1, 2, 4 or 16
inline void UnpackPanasonicSteps(PanasonicPackets& in, uint32_t width, uint32_t height, bool fourteen, std::vector<uint16_t>& out)
{
    const uint32_t count = fourteen ? 11u : 14u;
    const int whole = fourteen ? 14 : 12, part = fourteen ? 10 : 8;
    const int32_t zero = fourteen ? 0x200 : 0x80, most = fourteen ? 0x2000 : 0x800;
    size_t index = 0;
    for (uint32_t y = 0; y < height; ++y) {
        uint16_t* row = &out[static_cast<size_t>(y) * width];
        for (uint32_t x = 0; x + count <= width; x += count) {
            PanasonicPacket p = in.Get(index++);
            int32_t last[2] = {}, base = 0;
            bool seen[2] = {};
            int shift = 0;
            for (uint32_t i = 0; i < count; ++i) {
                const uint32_t c = i & 1u;
                if (i % 3u == 2u) {
                    shift = p.Top(2);
                    if (shift == 3) shift = 4;
                    base = zero << shift;
                }
                int32_t v = p.Top(i < 2u ? whole : part);
                if (seen[c]) {
                    v <<= shift;
                    if (base < most && last[c] > base) v += last[c] - base;
                    last[c] = v;
                } else {
                    seen[c] = v != 0;
                    if (v) last[c] = v;
                    else v = last[c];
                }
                row[x + i] = static_cast<uint16_t>(std::clamp(v - 15, 0, 65535));
            }
        }
    }
}

// Encodings 5 and 7: nothing is packed, 9 samples of 14 bits or 10 of 12 bits stand in 16 bytes
inline void UnpackPanasonicPlain(PanasonicPackets& in, uint32_t width, uint32_t height, int bits, std::vector<uint16_t>& out)
{
    const uint32_t count = 128u / static_cast<uint32_t>(bits);
    size_t index = 0;
    for (uint32_t y = 0; y < height; ++y) {
        uint16_t* row = &out[static_cast<size_t>(y) * width];
        for (uint32_t x = 0; x < width; x += count) {
            PanasonicPacket p = in.Get(index++);
            for (uint32_t i = 0; i < count && x + i < width; ++i) row[x + i] = p.Low(bits);
        }
    }
}

// Encoding 8 (GH6, S5 II and later): the picture in up to 5x5 strips, where every sample of a block of 2x2 is the
// difference to the block on its left. The file brings the table of codes, one for each count of bits in a difference
inline bool UnpackPanasonicStrips(const uint8_t* data, size_t size, const PanasonicMetaParams& m,
    uint32_t width, uint32_t height, std::vector<uint16_t>& out)
{
    const size_t strips = m.stripOff.size();
    if (!m.plain || m.codes == 0 || strips == 0 || m.stripPos.size() < strips || m.stripBits.size() < strips ||
        m.stripW.size() < strips || m.stripH.size() < strips) return false;

    std::vector<uint16_t> lookup(65536, 0); // length of the code, bits of the difference
    for (size_t i = m.codes; i-- > 0;) {
        const uint32_t len = m.codeLen[i], code = m.codeBits[i];
        if (len == 0 || len > 16 || code >> len) return false;
        std::fill_n(lookup.begin() + (static_cast<size_t>(code) << (16u - len)), static_cast<size_t>(1) << (16u - len),
                    static_cast<uint16_t>(len | i << 8));
    }
    uint8_t mirror[256];
    for (uint32_t i = 0; i < 256u; ++i) {
        uint32_t v = 0;
        for (uint32_t b = 0; b < 8u; ++b) v |= (i >> b & 1u) << (7u - b);
        mirror[i] = static_cast<uint8_t>(v);
    }

    uint64_t covered = 0;
    for (size_t s = 0; s < strips; ++s) {
        const uint32_t left = m.stripPos[s] & 0xFFFFu, top = m.stripPos[s] >> 16, w = m.stripW[s], h = m.stripH[s];
        const size_t bytes = (static_cast<size_t>(m.stripBits[s]) + 7u) / 8u;
        if (w == 0 || h == 0 || ((left | top | w | h) & 1u) || left + w > width || top + h > height ||
            m.stripOff[s] > size || bytes > size - m.stripOff[s]) return false;
        covered += static_cast<uint64_t>(w) * h;

        const uint8_t* q = data + m.stripOff[s];
        const uint8_t* const end = q + bytes;
        uint64_t acc = 0;
        int have = 0, borrowed = 0; // zeros behind the end of the data
        int32_t rowStart[4] = { m.first[0], m.first[2], m.first[1], m.first[3] };
        for (uint32_t y = 0; y < h; y += 2) {
            uint16_t* rows[2] = { &out[static_cast<size_t>(top + y) * width + left], &out[static_cast<size_t>(top + y + 1u) * width + left] };
            int32_t pred[4] = { rowStart[0], rowStart[1], rowStart[2], rowStart[3] };
            for (uint32_t x = 0; x < w; x += 2) {
                for (uint32_t k = 0; k < 4u; ++k) { // down first, then to the right
                    while (have < 32) {
                        acc = acc << 8 | (q < end ? mirror[*q] : 0u);
                        if (q < end) ++q; else borrowed += 8;
                        have += 8;
                    }
                    const uint16_t code = lookup[acc >> (have - 16) & 0xFFFFu];
                    if (code == 0) return false;
                    have -= code & 0xFF;
                    const int n = code >> 8;
                    if (n) {
                        have -= n;
                        int32_t d = static_cast<int32_t>(acc >> have & ((1u << n) - 1u));
                        if ((d >> (n - 1)) == 0) d -= (1 << n) - 1;
                        pred[k] = std::clamp(pred[k] + d, 0, 65535);
                    }
                    rows[k & 1u][x + (k >> 1)] = static_cast<uint16_t>(pred[k]);
                }
                if (x == 0) std::copy_n(pred, 4, rowStart);
            }
            if (borrowed > have) return false;
        }
    }
    return covered == static_cast<uint64_t>(width) * height;
}

inline bool UnpackPanasonicSensor(const uint8_t* data, size_t size, const PanasonicMetaParams& m, std::vector<uint16_t>& out)
{
    const uint32_t width = m.width, height = m.height;
    if (width < 28 || height < 2 || width > 20000 || height > 20000 || m.dataOff < 8 || m.dataOff >= size) return false;
    const size_t avail = size - m.dataOff, count = static_cast<size_t>(width) * height;
    if (avail < count / 16u) return false;
    const int bits = m.bits == 14 ? 14 : 12;
    out.assign(count, 0);
    if (m.version == 8) return UnpackPanasonicStrips(data, size, m, width, height, out);

    PanasonicPackets in{ data + m.dataOff, avail, !m.old && m.version < 6 };
    if (m.old && avail >= count * 2u) { // the first cameras: 12 bits at the top of a word
        for (size_t i = 0; i < count; ++i) out[i] = static_cast<uint16_t>(Rd16(in.src + i * 2u, false) >> 4);
    } else if (m.old && avail >= count * 3u / 2u) {
        UnpackPanasonicPlain(in, width, height, 12, out);
    } else if (m.old || m.version < 5) {
        if (width % 14u) return false;
        UnpackPanasonicDeltas(in, width, height, out);
    } else if (m.version == 5 || m.version == 7) {
        UnpackPanasonicPlain(in, width, height, bits, out);
    } else if (m.version == 6) {
        UnpackPanasonicSteps(in, width, height, bits == 14, out);
    } else {
        return false;
    }
    return in.missing < count / 64u; // else the file is cut: the camera's own JPEG is the better picture
}

} // namespace DetailVectorAndRawImg

inline bool DecodePanasonicRw2(const uint8_t* data, size_t size, ExtendedImageInfo& outInfo) {
    return DetailVectorAndRawImg::ParseTiffRawIfds(data, size, L"Panasonic Lumix RW2 RAW (.rw2)", outInfo);
}

} // namespace Formats
