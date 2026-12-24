#pragma once
// AltiumRecordCommon.h — Altium: pipe-separated records, coordinates, layers and length-prefixed blocks
// Part of EdaFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailAltium {

using KvMap = std::unordered_map<std::string, std::string>;

inline KvMap ParsePipeRecord(std::string_view rec) {
    KvMap kv;
    size_t pos = 0;
    while (pos < rec.size()) {
        while (pos < rec.size() && (rec[pos] == '|' || rec[pos] == '\r' || rec[pos] == '\n' || rec[pos] == '\0')) ++pos;
        if (pos >= rec.size()) break;
        size_t nextBar = rec.find('|', pos);
        if (nextBar == std::string_view::npos) nextBar = rec.size();
        std::string_view item = rec.substr(pos, nextBar - pos);
        pos = nextBar + 1;
        size_t eq = item.find('=');
        if (eq == std::string_view::npos || eq == 0) continue;
        std::string k = PathUtils::ToLowerAscii(DetailSiliconAndBusEda::TrimAsciiView(item.substr(0, eq)));
        std::string v = DetailSiliconAndBusEda::TrimAsciiView(item.substr(eq + 1));
        if (k.rfind("%utf8%", 0) == 0 && k.size() > 6) {
            std::string baseK = k.substr(6);
            if (!v.empty()) kv[baseK] = v;
            kv[std::move(k)] = std::move(v);
        } else if (!kv.count("%utf8%" + k)) {
            kv[std::move(k)] = std::move(v);
        }
    }
    return kv;
}

inline std::string GetKvStr(const KvMap& kv, const char* keyLower) {
    auto it = kv.find(keyLower);
    return (it != kv.end()) ? it->second : std::string{};
}

inline int GetKvInt(const KvMap& kv, const char* keyLower, int defVal = 0) {
    auto it = kv.find(keyLower);
    return (it != kv.end() && !it->second.empty()) ? std::atoi(it->second.c_str()) : defVal;
}

// Altium PcbDoc ASCII coordinate string: "1250mil", "25.4mm", or internal units (1e4 = 1 mil = 0.0254 mm)
inline float ParsePcbCoordStrMm(const std::string& s, float defMm = 0.0f) {
    if (s.empty()) return defMm;
    char* endp = nullptr;
    double v = std::strtod(s.c_str(), &endp);
    if (endp == s.c_str()) return defMm;
    std::string unit = PathUtils::ToLowerAscii(DetailSiliconAndBusEda::TrimAsciiView(std::string_view(endp)));
    if (unit == "mm") return static_cast<float>(v);
    if (unit == "mil" || unit == "mils") return static_cast<float>(v * 0.0254);
    if (unit == "in" || unit == "inch") return static_cast<float>(v * 25.4);
    if (std::fabs(v) > 2500.0) return static_cast<float>(v * 0.00000254); // internal units
    return static_cast<float>(v * 0.0254); // default mils
}

inline EdaLayerId MapAltiumPcbLayerByte(uint8_t lyr) {
    if (lyr == 1) return EdaLayerId::TopCopper;
    if (lyr == 32) return EdaLayerId::BottomCopper;
    if (lyr >= 2 && lyr <= 31) return EdaLayerId::InnerCopper;
    if (lyr == 33) return EdaLayerId::TopSilk;
    if (lyr == 34) return EdaLayerId::BottomSilk;
    if (lyr == 74) return EdaLayerId::PadsThrough;
    if (lyr == 55 || lyr == 56 || (lyr >= 57 && lyr <= 72)) return EdaLayerId::EdgeCuts;
    return EdaLayerId::TopCopper;
}

inline EdaLayerId MapAltiumPcbLayerStr(const std::string& s) {
    std::string low = PathUtils::ToLowerAscii(s);
    if (low.find("bottom") != std::string::npos) {
        return (low.find("overlay") != std::string::npos || low.find("silk") != std::string::npos)
            ? EdaLayerId::BottomSilk : EdaLayerId::BottomCopper;
    }
    if (low.find("overlay") != std::string::npos || low.find("silk") != std::string::npos) return EdaLayerId::TopSilk;
    if (low.find("multi") != std::string::npos) return EdaLayerId::PadsThrough;
    if (low.find("keepout") != std::string::npos || low.find("mechanical") != std::string::npos || low.find("outline") != std::string::npos)
        return EdaLayerId::EdgeCuts;
    if (low.find("mid") != std::string::npos || low.find("internal") != std::string::npos) return EdaLayerId::InnerCopper;
    return EdaLayerId::TopCopper;
}

inline void WalkLengthPrefixedBlocks(
    const std::vector<uint8_t>& stream,
    std::vector<KvMap>& outRecords,
    bool onlyWithRecordKey)
{
    size_t pos = 0;
    while (pos + 4 <= stream.size() && outRecords.size() < 32000) {
        uint32_t hdr = DetailSiliconAndBusEda::RdU32LE(stream.data() + pos);
        uint32_t len = hdr & 0x00FFFFFFu;
        uint8_t flags = static_cast<uint8_t>(hdr >> 24);
        pos += 4;
        if (len == 0) continue;
        if (len > stream.size() - pos) break;
        if (flags == 0) {
            std::string_view sv(reinterpret_cast<const char*>(stream.data() + pos), len);
            if (!onlyWithRecordKey || DetailSiliconAndBusEda::ContainsAsciiI(sv, "RECORD=")) {
                KvMap kv = ParsePipeRecord(sv);
                if (!kv.empty()) outRecords.push_back(std::move(kv));
            }
        }
        pos += len;
    }
}

} // namespace DetailAltium

} // namespace Formats
