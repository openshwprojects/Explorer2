#pragma once
// EasyEdaCommon.h — EasyEDA: JSON checks, field splitting, numbers and layers
// Part of EdaFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailEasyEda {

inline bool IsBalancedJsonText(std::string_view sv) {
    int braces = 0, brackets = 0;
    bool inStr = false;
    bool sawStruct = false;
    for (size_t i = 0; i < sv.size(); ++i) {
        unsigned char uc = static_cast<unsigned char>(sv[i]);
        if (uc == 0) return false;
        char c = sv[i];
        if (inStr) {
            if (c == '\\' && i + 1 < sv.size()) { ++i; continue; }
            if (c == '"') inStr = false;
        } else {
            if (c == '"') inStr = true;
            else if (c == '{') { ++braces; sawStruct = true; }
            else if (c == '}') { if (--braces < 0) return false; }
            else if (c == '[') { ++brackets; sawStruct = true; }
            else if (c == ']') { if (--brackets < 0) return false; }
        }
    }
    return sawStruct && !inStr && braces == 0 && brackets == 0;
}

inline std::vector<std::string_view> SplitByChar(std::string_view sv, char delim) {
    std::vector<std::string_view> out;
    size_t p = 0;
    while (p <= sv.size()) {
        size_t e = sv.find(delim, p);
        if (e == std::string_view::npos) {
            out.push_back(sv.substr(p));
            break;
        }
        out.push_back(sv.substr(p, e - p));
        p = e + 1;
    }
    return out;
}

inline std::vector<std::string_view> SplitBySubstr(std::string_view sv, std::string_view delim) {
    std::vector<std::string_view> out;
    size_t p = 0;
    while (p <= sv.size()) {
        size_t e = sv.find(delim, p);
        if (e == std::string_view::npos) {
            out.push_back(sv.substr(p));
            break;
        }
        out.push_back(sv.substr(p, e - p));
        p = e + delim.size();
    }
    return out;
}

inline float ParseF32Sv(std::string_view sv, float defVal = 0.0f) {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) sv.remove_prefix(1);
    if (sv.empty()) return defVal;
    char b[64] = {};
    std::memcpy(b, sv.data(), std::min<size_t>(sv.size(), 63));
    char* endp = nullptr;
    float v = std::strtof(b, &endp);
    return (endp != b && std::isfinite(v)) ? v : defVal;
}

inline void ParseSpaceFloats(std::string_view sv, std::vector<float>& outNums) {
    outNums.clear();
    size_t p = 0;
    while (p < sv.size()) {
        while (p < sv.size() && (sv[p] == ' ' || sv[p] == '\t' || sv[p] == ',' ||
               sv[p] == 'M' || sv[p] == 'L' || sv[p] == 'Z' || sv[p] == 'z' || sv[p] == 'm' || sv[p] == 'l')) ++p;
        if (p >= sv.size()) break;
        // Skip SVG arc flags if 'A' encountered; caller handles 'A' separately when needed
        if ((sv[p] >= 'A' && sv[p] <= 'Z') || (sv[p] >= 'a' && sv[p] <= 'z')) { ++p; continue; }
        size_t e = p;
        while (e < sv.size() && ((sv[e] >= '0' && sv[e] <= '9') || sv[e] == '.' || sv[e] == '-' || sv[e] == '+' || sv[e] == 'e' || sv[e] == 'E')) ++e;
        if (e == p) { ++p; continue; }
        outNums.push_back(ParseF32Sv(sv.substr(p, e - p)));
        p = e;
    }
}

inline EdaLayerId MapEasyEdaStdLayer(int layerId) {
    if (layerId == 1) return EdaLayerId::TopCopper;
    if (layerId == 2) return EdaLayerId::BottomCopper;
    if (layerId == 3) return EdaLayerId::TopSilk;
    if (layerId == 4) return EdaLayerId::BottomSilk;
    if (layerId == 10 || layerId == 12 || layerId == 99 || layerId == 100) return EdaLayerId::EdgeCuts;
    if (layerId == 11) return EdaLayerId::PadsThrough;
    if (layerId >= 21 && layerId <= 52) return EdaLayerId::InnerCopper;
    return EdaLayerId::TopSilk;
}

// EasyEDA documents and JSON-Lines records are read with the shared JSON reader (JsonDom.h)
using JVal = ::Explorer2::Json::Value;

// EasyEDA's readers treat a JSON boolean as the number 1 / 0 (e.g. layer visibility flags)
inline void BoolsAsNumbers(JVal& v, int depth = 0) {
    if (depth > 64) return;
    if (v.kind == JVal::Kind::Bool) v.numVal = v.boolVal ? 1.0 : 0.0;
    for (auto& e : v.arrVal) BoolsAsNumbers(e, depth + 1);
    for (auto& kv : v.objVal) BoolsAsNumbers(kv.second, depth + 1);
}

// One JSON value starting at sv[p] (leading whitespace skipped); p moves past it
inline bool ParseJsonValue(std::string_view sv, size_t& p, int depth, JVal& out) {
    if (p > sv.size()) return false;
    ::Explorer2::Json::Limits limits;
    limits.maxDepth = std::max(1, 48 - depth);
    limits.maxNodes = 8000000;
    ::Explorer2::Json::Parser parser(sv.substr(p), limits);
    if (!parser.ParseValue(out)) return false;
    p += parser.Position();
    BoolsAsNumbers(out);
    return true;
}

} // namespace DetailEasyEda

} // namespace Formats
