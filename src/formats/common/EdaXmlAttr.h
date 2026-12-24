#pragma once
// EdaXmlAttr.h — XML attributes as text, float and int for the Eagle readers
// Part of EdaFormatCommon.h, which includes it in order; not included on its own.

// Helper for XML attribute extraction in Eagle .brd / .sch files
inline bool GetXmlAttr(std::string_view tag, std::string_view attrName, std::string_view& outVal) {
    return XmlTagScan::FindAttr(tag, attrName, outVal, /*byLocalName=*/false);
}

inline float GetXmlFloat(std::string_view tag, std::string_view attrName, float defVal = 0.0f) {
    std::string_view v;
    if (!GetXmlAttr(tag, attrName, v) || v.empty()) return defVal;
    char buf[64] = {};
    size_t n = std::min<size_t>(v.size(), 63);
    std::memcpy(buf, v.data(), n);
    return std::strtof(buf, nullptr);
}

inline int GetXmlInt(std::string_view tag, std::string_view attrName, int defVal = 0) {
    std::string_view v;
    if (!GetXmlAttr(tag, attrName, v) || v.empty()) return defVal;
    char buf[32] = {};
    size_t n = std::min<size_t>(v.size(), 31);
    std::memcpy(buf, v.data(), n);
    return std::atoi(buf);
}
