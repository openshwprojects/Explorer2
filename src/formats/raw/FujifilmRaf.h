#pragma once
// FujifilmRaf.h - Fujifilm raw photos with a Bayer or X-Trans sensor, and their JPEG (.raf)

namespace Formats {

namespace DetailVectorAndRawImg {

struct RafSensor {
    uint32_t width = 0, height = 0;
    uint32_t bits = 0;            // of a sample, 0 when the file does not say it
    const uint8_t* data = nullptr;
    size_t size = 0;
    bool known = false;           // the samples begin at data; else a head can stand before them
    bool be = false;
    bool diagonal = false;        // SuperCCD: the lines of the sensor are turned by 45 degrees
    uint16_t patternSize = 2;
    std::vector<uint8_t> pattern = { 0, 1, 1, 2 };
    std::vector<float> black;
    float wb[3] = {};             // red, green, blue
    uint32_t crop[4] = {};        // top, left, height, width
};

// The head of the file is big-endian: where the JPEG, the list of facts about the sensor and its samples are
inline bool ReadRafSensor(const uint8_t* data, size_t size, RafSensor& out)
{
    const uint32_t factsOff = Rd32(data + 92, true), factsLen = Rd32(data + 96, true);
    const uint32_t dataOff = Rd32(data + 100, true), dataLen = Rd32(data + 104, true);
    if (dataOff < 108u || dataOff >= size || dataLen < 16u) return false;
    const uint8_t* const body = data + dataOff;
    const size_t bodyLen = std::min<size_t>(dataLen, size - dataOff);
    if (bodyLen < 16u) return false; // the data can begin just before the end of a cut file

    if (factsOff >= 108u && static_cast<uint64_t>(factsOff) + 4u <= size) {
        const size_t end = factsLen >= 8u ? std::min<size_t>(size, static_cast<size_t>(factsOff) + factsLen) : size;
        const uint32_t count = std::min<uint32_t>(Rd32(data + factsOff, true), 1024u);
        size_t at = static_cast<size_t>(factsOff) + 4u;
        for (uint32_t i = 0; i < count && at + 4u <= end; ++i) {
            const uint16_t tag = Rd16(data + at, true), len = Rd16(data + at + 2, true);
            const uint8_t* const p = data + at + 4u;
            at += 4u + len;
            if (at > end) break;
            if (tag == 0x0100u && len >= 4u) {
                out.height = Rd16(p, true);
                out.width = Rd16(p + 2, true);
            } else if (tag == 0x0110u && len >= 4u) {
                out.crop[0] = Rd16(p, true);
                out.crop[1] = Rd16(p + 2, true);
            } else if (tag == 0x0111u && len >= 4u) {
                out.crop[2] = Rd16(p, true);
                out.crop[3] = Rd16(p + 2, true);
            } else if (tag == 0x0130u && len >= 2u) {
                out.diagonal = (p[0] & 0x80u) != 0 || (p[1] & 8u) == 0;
            } else if (tag == 0x0131u && len == 36u) { // the pattern of the sensor's corner, from its last place to the first
                out.patternSize = 6;
                out.pattern.assign(36, 0);
                for (int k = 0; k < 36; ++k) out.pattern[static_cast<size_t>(35 - k)] = static_cast<uint8_t>(std::min<int>(p[k] & 3, 2));
            } else if (tag == 0x2FF0u && len >= 8u) {
                out.wb[1] = Rd16(p, true);
                out.wb[0] = Rd16(p + 2, true);
                out.wb[2] = Rd16(p + 6, true);
            }
        }
    }

    out.data = body;
    out.size = bodyLen;
    const bool be = body[0] == 'M' && body[1] == 'M';
    if (!be && (body[0] != 'I' || body[1] != 'I')) return true; // the first cameras
    if (Rd16(body + 2, be) != 42u) return true;

    // Since about 2010 a small TIFF directory describes the samples
    auto entry = [&](size_t dir, uint16_t i) -> const uint8_t* {
        if (dir + 2u > bodyLen || i >= Rd16(body + dir, be) || dir + 2u + (i + 1u) * 12u > bodyLen) return nullptr;
        return body + dir + 2u + i * 12u;
    };
    size_t inner = 0;
    for (uint16_t i = 0; const uint8_t* e = entry(Rd32(body + 4, be), i); ++i) {
        if (Rd16(e, be) == 0xF000u) inner = Rd32(e + 8, be);
    }
    if (inner == 0) return true;
    size_t samples = 0, bytes = 0;
    for (uint16_t i = 0; const uint8_t* e = entry(inner, i); ++i) {
        const uint16_t tag = Rd16(e, be);
        uint16_t type = 0;
        uint32_t count = 0;
        const uint8_t* const p = GetTiffTagPayload(body, bodyLen, e, be, type, count);
        if (!p || (type != 3 && type != 4 && type != 13)) continue;
        auto value = [&](uint32_t k) { return type == 3 ? static_cast<uint32_t>(Rd16(p + k * 2u, be)) : Rd32(p + k * 4u, be); };
        if (tag == 0xF001u) out.width = value(0);
        else if (tag == 0xF002u) out.height = value(0);
        else if (tag == 0xF003u) out.bits = value(0);
        else if (tag == 0xF007u) samples = value(0);
        else if (tag == 0xF008u) bytes = value(0);
        else if (tag == 0xF00Au && (count == 4u || count == 36u)) {
            out.black.clear();
            for (uint32_t k = 0; k < count; ++k) out.black.push_back(static_cast<float>(value(k)));
        } else if (tag == 0xF00Eu && count >= 3u && out.wb[1] <= 0.0f) {
            out.wb[1] = static_cast<float>(value(0));
            out.wb[0] = static_cast<float>(value(1));
            out.wb[2] = static_cast<float>(value(2));
        }
    }
    if (samples > 0 && samples < bodyLen) {
        out.data = body + samples;
        out.size = bytes > 0 ? std::min(bytes, bodyLen - samples) : bodyLen - samples;
        out.be = be;
        out.known = true;
    }
    return true;
}

// Words of 16 bits, or 14 or 12 bits packed in words of 32. Less data than that is compressed
inline bool UnpackRafSensor(RafSensor& s, std::vector<uint16_t>& out)
{
    if (s.diagonal || s.width < 2u || s.height < 2u || s.width > 20000u || s.height > 20000u) return false;
    const size_t count = static_cast<size_t>(s.width) * s.height;
    if (!s.known && s.size > count * 2u && s.size - count * 2u <= 4096u && (s.size - count * 2u) % 512u == 0u) {
        s.data += s.size - count * 2u;
        s.size = count * 2u;
    }
    if (s.size >= count * 2u) {
        if (!s.known) { // 14 bits fit only one of the two orders
            size_t little = 0, big = 0;
            for (size_t i = 0, n = std::min<size_t>(count, 512u); i < n; ++i) {
                little += Rd16(s.data + i * 2u, false) < 16384u;
                big += Rd16(s.data + i * 2u, true) < 16384u;
            }
            s.be = big > little;
        }
        out.resize(count);
        for (size_t i = 0; i < count; ++i) out[i] = Rd16(s.data + i * 2u, s.be);
        return true;
    }
    const int bits = s.size >= (count * 14u + 7u) / 8u ? 14 : s.size >= (count * 12u + 7u) / 8u ? 12 : 0;
    if (bits == 0) return false;
    s.bits = static_cast<uint32_t>(bits);
    out.resize(count);
    uint64_t acc = 0;
    int have = 0;
    for (size_t i = 0, at = 0; i < count; ++i) {
        if (have < bits) {
            uint32_t word = 0;
            for (int k = 0; k < 4; ++k) word |= (at < s.size ? static_cast<uint32_t>(s.data[at++]) : 0u) << (k * 8);
            acc = acc << 32 | word;
            have += 32;
        }
        have -= bits;
        out[i] = static_cast<uint16_t>(acc >> have & ((1u << bits) - 1u));
    }
    return true;
}

} // namespace DetailVectorAndRawImg

inline bool DecodeFujifilmRaf(const uint8_t* data, size_t size, ExtendedImageInfo& outInfo) {
    using namespace DetailVectorAndRawImg;
    if (!data || size < 108u || std::memcmp(data, "FUJIFILMCCD-RAW", 15) != 0) return false;
    const std::wstring label = L"Fujifilm RAF RAW (.raf)";

    // The JPEG of the camera; how the camera was held stands only there
    const uint32_t jpgOff = Rd32(data + 84, true), jpgLen = Rd32(data + 88, true);
    const uint8_t* jpeg = nullptr;
    uint16_t orientation = 1;
    if (jpgOff >= 108u && jpgLen >= 32u && static_cast<uint64_t>(jpgOff) + jpgLen <= size &&
        data[jpgOff] == 0xFFu && data[jpgOff + 1u] == 0xD8u && data[jpgOff + 2u] == 0xFFu)
    {
        jpeg = data + jpgOff;
        if (jpeg[3] == 0xE1u && std::memcmp(jpeg + 6, "Exif\0", 6) == 0) {
            const uint8_t* const tiff = jpeg + 12;
            const size_t len = jpgLen - 12u;
            const bool be = tiff[0] == 'M';
            const size_t dir = Rd32(tiff + 4, be);
            const uint16_t entries = dir + 2u <= len ? Rd16(tiff + dir, be) : static_cast<uint16_t>(0);
            for (size_t i = 0; i < entries && dir + 2u + (i + 1u) * 12u <= len; ++i) {
                const uint8_t* const e = tiff + dir + 2u + i * 12u;
                if (Rd16(e, be) == 0x0112u) orientation = Rd16(e + 8, be);
            }
            if (orientation < 1u || orientation > 8u) orientation = 1;
        }
    }

    RafSensor s;
    std::vector<uint16_t> samples;
    if (ReadRafSensor(data, size, s) && UnpackRafSensor(s, samples)) {
        const bool hasWb = s.wb[0] > 0.0f && s.wb[1] > 0.0f && s.wb[2] > 0.0f;
        const float neutral[3] = { hasWb ? s.wb[1] / s.wb[0] : 1.0f, 1.0f, hasWb ? s.wb[1] / s.wb[2] : 1.0f };
        const bool cropped = s.crop[2] >= 2u && s.crop[3] >= 2u && s.crop[0] + s.crop[2] <= s.height && s.crop[1] + s.crop[3] <= s.width;
        const uint32_t area[4] = { s.crop[0], s.crop[1], s.crop[0] + s.crop[2], s.crop[1] + s.crop[3] };
        const uint16_t n = s.patternSize;
        if (cropped) { // the pattern counts from the corner of the sensor, the picture from its own
            const std::vector<uint8_t> whole = s.pattern;
            for (uint32_t y = 0; y < n; ++y)
                for (uint32_t x = 0; x < n; ++x) s.pattern[y * n + x] = whole[(y + area[0]) % n * n + (x + area[1]) % n];
        }
        const uint16_t levels = s.black.size() == 36u ? static_cast<uint16_t>(6) : s.black.size() == 4u ? static_cast<uint16_t>(2) : static_cast<uint16_t>(0);
        const float white = s.bits >= 10u && s.bits <= 16u ? static_cast<float>((1u << s.bits) - 1u) : 0.0f;
        DemosaicAndToneMapSensor(samples, s.width, s.height, 1, 32803, 16, n, n, s.pattern, levels, levels, s.black, white,
            hasWb, neutral, cropped, area, orientation, cropped ? s.crop[3] : s.width, cropped ? s.crop[2] : s.height, label, outInfo);
        if (outInfo.valid) return true;
    }

    if (!jpeg) return false;
    DetailBlpJpeg::RawJpegDecoded jd;
    if (DetailBlpJpeg::DecodeBaselineJpegRawChannels(jpeg, jpgLen, jd) && jd.width > 0 && jd.height > 0 && (jd.components == 3u || jd.components == 1u)) {
        outInfo.width = outInfo.origWidth = jd.width;
        outInfo.height = outInfo.origHeight = jd.height;
        outInfo.channels = 4u;
        outInfo.bitsPerChannel = 8u;
        outInfo.formatName = label;
        outInfo.bgraPixels.resize(static_cast<size_t>(jd.width) * jd.height * 4u);
        for (size_t i = 0; i < static_cast<size_t>(jd.width) * jd.height; ++i) {
            uint8_t r = 0, g = 0, b = 0;
            if (jd.components == 3u) {
                const int yv = jd.pixels[i * 3u + 0u];
                const int cb = static_cast<int>(jd.pixels[i * 3u + 1u]) - 128;
                const int cr = static_cast<int>(jd.pixels[i * 3u + 2u]) - 128;
                r = static_cast<uint8_t>(std::clamp(yv + ((1436 * cr + 512) >> 10), 0, 255));
                g = static_cast<uint8_t>(std::clamp(yv - ((352 * cb + 731 * cr + 512) >> 10), 0, 255));
                b = static_cast<uint8_t>(std::clamp(yv + ((1815 * cb + 512) >> 10), 0, 255));
            } else {
                r = g = b = jd.pixels[i];
            }
            WritePremulBGRA(&outInfo.bgraPixels[i * 4u], r, g, b, 255u);
        }
        outInfo.valid = true;
    } else if (!DetailLayeredAndHdrImg::DecodeEmbeddedWicBuffer(jpeg, jpgLen, label, outInfo)) {
        return false;
    }
    if (orientation > 1u && outInfo.bgraPixels.size() == static_cast<size_t>(outInfo.width) * outInfo.height * 4u) {
        ApplyExifOrientationBGRA(orientation, outInfo.width, outInfo.height, outInfo.bgraPixels);
        if (orientation >= 5u) std::swap(outInfo.origWidth, outInfo.origHeight);
    }
    return true;
}

} // namespace Formats
