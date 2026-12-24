#pragma once
// WordXmlCommon.h — Tag, attribute and paragraph helpers shared by DOCX and ODT
// Part of DocFormatCommon.h, which includes it in order; not included on its own.

namespace DetailWordOdt {

inline bool IsXmlTagDelim(char c) {
    return c == '>' || c == '/' || c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

inline std::string_view GetXmlAttr(std::string_view tagBody, std::string_view attrName) {
    std::string_view v;
    return ::Explorer2::XmlTagScan::FindAttr(tagBody, attrName, v, false) ? v : std::string_view();
}

inline int ParsePositiveIntAttr(std::string_view val, int defVal) {
    if (val.empty()) return defVal;
    int acc = 0;
    for (char c : val) {
        if (c < '0' || c > '9') return defVal;
        acc = acc * 10 + (c - '0');
        if (acc > 10000) return 10000;
    }
    return (acc > 0) ? acc : defVal;
}

inline void EmitDocParagraph(ParsedOfficeDocument& out, DocParagraph&& para) {
    if (para.text.empty()) return;
    CountDocText(out, para.text);
    out.paragraphs.push_back(std::move(para));
}


} // namespace DetailWordOdt
