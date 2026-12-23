#pragma once
// CalsRaster.h - CALS raster scans (.cal, .cals; MIL-STD-1840 with MIL-PRF-28002 type 1): sixteen header records of 128
// characters, then one fax Group 4 picture. Archives of technical drawings are full of them.

namespace Formats {

// The text of a header record, e.g. "rpelcnt: 002550,003300"; empty when there is none
inline std::string CalsRecord(const uint8_t* data, size_t size, std::string_view name) {
    for (size_t at = 0; at + 128 <= size && at < 2048; at += 128) {
        const std::string_view record(reinterpret_cast<const char*>(data + at), 128);
        if (record.substr(0, name.size()) != name || record.substr(name.size(), 1) != ":") continue;
        const size_t from = record.find_first_not_of(' ', name.size() + 1);
        const size_t to = record.find_last_not_of(std::string_view(" \r\n\0", 4));
        return from == std::string_view::npos || to < from ? std::string() : std::string(record.substr(from, to - from + 1));
    }
    return {};
}

inline bool IsCalsRaster(const uint8_t* data, size_t size) {
    return data && size > 2048 && std::memcmp(data, "srcdocid:", 9) == 0 && !CalsRecord(data, size, "rpelcnt").empty();
}

inline bool DecodeCalsRaster(const uint8_t* data, size_t size, ExtendedImageInfo& outInfo) {
    if (!IsCalsRaster(data, size) || CalsRecord(data, size, "rtype").substr(0, 1) == "2") return false;     // 2: in tiles
    const auto numbers = [&](std::string_view name, uint32_t& a, uint32_t& b) {
        const std::string s = CalsRecord(data, size, name);
        const char *at = s.data(), *end = at + s.size();
        const auto one = std::from_chars(at, end, a);
        if (one.ec != std::errc()) return false;
        for (at = one.ptr; at < end && (*at == ',' || *at == ' '); ++at) {}
        return std::from_chars(at, end, b).ec == std::errc();
    };
    uint32_t width = 0, height = 0, along = 0, onward = 270, dpi = 0, none = 0;
    if (!numbers("rpelcnt", width, height) || width == 0 || height == 0 || width > 1000000u || height > 1000000u) return false;
    numbers("rorient", along, onward);
    numbers("rdensty", dpi, none);

    // Where the dots of a row run to, counter-clockwise from "to the right", and where the rows run to from there, as the
    // numbers of the TIFF tag "Orientation"
    static constexpr uint16_t kTurned[4][2] = { { 1, 4 }, { 8, 7 }, { 3, 2 }, { 6, 5 } };
    const uint16_t orientation = kTurned[along / 90u % 4u][onward % 360u == 90u ? 1 : 0];

    // The picture is what a TIFF with one strip holds, so the TIFF reader paints it
    std::vector<uint8_t> tiff = { 'I', 'I', 42, 0, 8, 0, 0, 0 };
    const auto put = [&](uint32_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) tiff.push_back(static_cast<uint8_t>(v >> (8 * i)));
    };
    const auto tag = [&](uint16_t id, uint32_t value) {
        put(id, 2);
        put(4, 2);
        put(1, 4);
        put(value, 4);
    };
    const uint32_t packed = static_cast<uint32_t>(std::min<size_t>(size - 2048, 0x7FFFFFFFu));
    put(9, 2);
    tag(256, width);
    tag(257, height);
    tag(258, 1);
    tag(259, 4);                                               // fax Group 4
    tag(262, 0);                                               // white is zero
    tag(273, 8u + 2u + 9u * 12u + 4u);
    tag(274, orientation);
    tag(278, height);
    tag(279, packed);
    put(0, 4);
    tiff.insert(tiff.end(), data + 2048, data + 2048 + packed);
    if (!DecodeTiffOrBigTiff(tiff.data(), tiff.size(), L".cal", outInfo)) return false;
    outInfo.formatName = L"CALS Raster (.cal), fax Group 4";
    if (dpi > 0 && dpi <= 9600) outInfo.formatName += L", " + std::to_wstring(dpi) + L" dpi";
    outInfo.layerNames.clear();
    return true;
}

} // namespace Formats
