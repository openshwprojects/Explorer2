#pragma once
// PresentationXmlCommon.h — The XML tree, ZIP paths and relationships shared by PPTX and ODP
// Part of DocFormatCommon.h, which includes it in order; not included on its own.

namespace DetailPptxOdp {

struct XmlAttr {
    std::string name;      // full name (lowercase)
    std::string localName; // name after ':' (lowercase)
    std::string value;     // entity-decoded UTF-8
};

struct XmlNode {
    bool isText = false;
    std::string fullTag;   // lowercase e.g. "draw:page"
    std::string localTag;  // lowercase e.g. "page"
    std::string text;      // for isText == true (entity-decoded UTF-8)
    std::vector<XmlAttr> attrs;
    std::vector<XmlNode> children;

    std::string_view Attr(std::string_view exactOrLocal) const {
        for (const auto& a : attrs) {
            if (a.name == exactOrLocal || a.localName == exactOrLocal) return a.value;
        }
        return {};
    }

    const XmlNode* FindFirstLocal(std::string_view loc) const {
        for (const auto& ch : children) {
            if (!ch.isText && ch.localTag == loc) return &ch;
        }
        return nullptr;
    }

};

inline std::string LowerAsciiStr(std::string_view sv) { return ::Explorer2::PathUtils::ToLowerAscii(sv); }

inline std::string LocalXmlName(const std::string& fullLower) {
    size_t col = fullLower.find(':');
    return (col == std::string::npos) ? fullLower : fullLower.substr(col + 1);
}

inline std::wstring TrimWideWs(std::wstring_view sv) { return ::Explorer2::PathUtils::Trim(sv); }

// BOM / UTF-16 / declared encoding handled by the shared XML helper
inline std::string XmlBytesToUtf8(const std::vector<uint8_t>& raw) {
    return ::Explorer2::XmlTagScan::DocumentToUtf8(raw.data(), raw.size());
}

inline std::string DecodeXmlUtf8(std::string_view raw) {
    if (raw.find('&') == std::string_view::npos) return std::string(raw);
    return ::Explorer2::XmlTagScan::DecodeText(raw);
}

// Fast iterative XML tree parser (preserves mixed-content text nodes & element hierarchy)
inline bool ParseXmlTreePptx(std::string_view sv, XmlNode& outRoot) {
    outRoot = XmlNode{};
    outRoot.fullTag = "#doc";
    outRoot.localTag = "#doc";

    std::vector<XmlNode*> stack;
    stack.reserve(32);
    stack.push_back(&outRoot);

    size_t pos = 0;
    size_t nodeCount = 0;
    constexpr size_t kMaxNodes = 250000;

    while (pos < sv.size() && nodeCount < kMaxNodes) {
        if (sv[pos] != '<') {
            size_t nextLt = sv.find('<', pos);
            if (nextLt == std::string_view::npos) nextLt = sv.size();
            std::string_view chunk = sv.substr(pos, nextLt - pos);
            pos = nextLt;
            if (stack.size() > 1 && !chunk.empty()) {
                // Keep text node if non-whitespace OR if inside an inline/run/text element (<a:t>, <text:span>, <text:p>, etc.)
                bool anyNonWs = false;
                for (unsigned char c : chunk) {
                    if (c > 0x20u) { anyNonWs = true; break; }
                }
                const std::string& pLoc = stack.back()->localTag;
                if (anyNonWs || pLoc == "t" || pLoc == "p" || pLoc == "h" || pLoc == "span" || pLoc == "a" || pLoc == "v" || pLoc == "text") {
                    XmlNode tn;
                    tn.isText = true;
                    tn.text = DecodeXmlUtf8(chunk);
                    stack.back()->children.push_back(std::move(tn));
                    ++nodeCount;
                }
            }
            continue;
        }

        if (pos + 4 <= sv.size() && sv.substr(pos, 4) == "<!--") {
            size_t endC = sv.find("-->", pos + 4);
            pos = (endC == std::string_view::npos) ? sv.size() : (endC + 3);
            continue;
        }
        if (pos + 9 <= sv.size() && sv.substr(pos, 9) == "<![CDATA[") {
            size_t endCd = sv.find("]]>", pos + 9);
            if (endCd == std::string_view::npos) break;
            if (stack.size() > 1) {
                XmlNode tn;
                tn.isText = true;
                tn.text = std::string(sv.substr(pos + 9, endCd - (pos + 9)));
                stack.back()->children.push_back(std::move(tn));
                ++nodeCount;
            }
            pos = endCd + 3;
            continue;
        }
        if (pos + 2 <= sv.size() && (sv[pos + 1] == '?' || sv[pos + 1] == '!')) {
            size_t gt = sv.find('>', pos + 2);
            pos = (gt == std::string_view::npos) ? sv.size() : (gt + 1);
            continue;
        }

        // Find closing '>' respecting quoted attribute strings
        size_t gt = pos + 1;
        char inQuote = 0;
        while (gt < sv.size()) {
            char ch = sv[gt];
            if (inQuote) {
                if (ch == inQuote) inQuote = 0;
            } else {
                if (ch == '"' || ch == '\'') inQuote = ch;
                else if (ch == '>') break;
            }
            ++gt;
        }
        if (gt >= sv.size()) break;

        std::string_view tagBody = sv.substr(pos + 1, gt - (pos + 1));
        pos = gt + 1;
        while (!tagBody.empty() && static_cast<unsigned char>(tagBody.front()) <= 0x20u) tagBody.remove_prefix(1);
        while (!tagBody.empty() && static_cast<unsigned char>(tagBody.back()) <= 0x20u) tagBody.remove_suffix(1);
        if (tagBody.empty()) continue;

        bool isClosing = (tagBody.front() == '/');
        if (isClosing) {
            tagBody.remove_prefix(1);
            while (!tagBody.empty() && static_cast<unsigned char>(tagBody.front()) <= 0x20u) tagBody.remove_prefix(1);
            size_t ne = 0;
            while (ne < tagBody.size() && !DetailWordOdt::IsXmlTagDelim(tagBody[ne])) ++ne;
            std::string closeFull = LowerAsciiStr(tagBody.substr(0, ne));
            std::string closeLoc  = LocalXmlName(closeFull);
            for (size_t s = stack.size(); s > 1; --s) {
                if (stack[s - 1]->fullTag == closeFull || stack[s - 1]->localTag == closeLoc) {
                    stack.resize(s - 1);
                    break;
                }
            }
            continue;
        }

        bool selfClose = (!tagBody.empty() && tagBody.back() == '/');
        if (selfClose) tagBody.remove_suffix(1);

        size_t ne = 0;
        while (ne < tagBody.size() && !DetailWordOdt::IsXmlTagDelim(tagBody[ne])) ++ne;
        if (ne == 0) continue;

        XmlNode elem;
        elem.fullTag  = LowerAsciiStr(tagBody.substr(0, ne));
        elem.localTag = LocalXmlName(elem.fullTag);

        std::string_view attrSv = tagBody.substr(ne);
        size_t ap = 0;
        while (ap < attrSv.size()) {
            while (ap < attrSv.size() && (static_cast<unsigned char>(attrSv[ap]) <= 0x20u || attrSv[ap] == '/')) ++ap;
            if (ap >= attrSv.size()) break;
            size_t as = ap;
            while (ap < attrSv.size() && attrSv[ap] != '=' && static_cast<unsigned char>(attrSv[ap]) > 0x20u) ++ap;
            std::string_view aName = attrSv.substr(as, ap - as);
            while (ap < attrSv.size() && static_cast<unsigned char>(attrSv[ap]) <= 0x20u) ++ap;
            std::string aVal;
            if (ap < attrSv.size() && attrSv[ap] == '=') {
                ++ap;
                while (ap < attrSv.size() && static_cast<unsigned char>(attrSv[ap]) <= 0x20u) ++ap;
                if (ap < attrSv.size() && (attrSv[ap] == '"' || attrSv[ap] == '\'')) {
                    char q = attrSv[ap++];
                    size_t qe = attrSv.find(q, ap);
                    if (qe != std::string_view::npos) {
                        aVal = DecodeXmlUtf8(attrSv.substr(ap, qe - ap));
                        ap = qe + 1;
                    } else {
                        ap = attrSv.size();
                    }
                }
            }
            if (!aName.empty()) {
                std::string lowA = LowerAsciiStr(aName);
                elem.attrs.push_back({ lowA, LocalXmlName(lowA), std::move(aVal) });
            }
        }

        if (stack.size() >= 64) selfClose = true;
        stack.back()->children.push_back(std::move(elem));
        ++nodeCount;
        if (!selfClose) {
            stack.push_back(&stack.back()->children.back());
        }
    }

    return !outRoot.children.empty();
}

inline void CollectAllTextW(const XmlNode& n, std::wstring& out) {
    if (n.isText) {
        out += PathUtils::Utf8ToWide(n.text);
        return;
    }
    if (n.fullTag == "mc:fallback") return;
    for (const auto& ch : n.children) {
        CollectAllTextW(ch, out);
    }
}

inline std::wstring GetChildTextTrimmed(const XmlNode& parent, std::string_view localTag) {
    for (const auto& ch : parent.children) {
        if (!ch.isText && ch.localTag == localTag) {
            std::wstring w;
            CollectAllTextW(ch, w);
            return TrimWideWs(w);
        }
    }
    return {};
}

// Normalize OOXML archive paths (resolving '.', '..', leading '/', and backslashes)
inline std::string NormalizeZipPath(std::string_view baseDir, std::string_view target) {
    std::string combined;
    if (!target.empty() && (target.front() == '/' || target.front() == '\\')) {
        combined = std::string(target.substr(1));
    } else if (baseDir.empty()) {
        combined = std::string(target);
    } else {
        combined = std::string(baseDir) + "/" + std::string(target);
    }
    for (char& c : combined) {
        if (c == '\\') c = '/';
        else if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    std::vector<std::string_view> segs;
    size_t p = 0;
    while (p < combined.size()) {
        size_t sl = combined.find('/', p);
        if (sl == std::string::npos) sl = combined.size();
        std::string_view part(combined.data() + p, sl - p);
        p = sl + 1;
        if (part.empty() || part == ".") continue;
        if (part == "..") {
            if (!segs.empty()) segs.pop_back();
        } else {
            segs.push_back(part);
        }
    }
    std::string out;
    for (size_t i = 0; i < segs.size(); ++i) {
        if (i > 0) out.push_back('/');
        out.append(segs[i]);
    }
    return out;
}

inline std::string RelsPathForPart(const std::string& partPath) {
    size_t sl = partPath.rfind('/');
    if (sl == std::string::npos) return "_rels/" + partPath + ".rels";
    return partPath.substr(0, sl) + "/_rels/" + partPath.substr(sl + 1) + ".rels";
}

inline std::string DirOfPart(const std::string& partPath) {
    size_t sl = partPath.rfind('/');
    return (sl == std::string::npos) ? std::string() : partPath.substr(0, sl);
}

struct OoxmlRel {
    std::string id;
    std::string type;
    std::string target;
    bool external = false;
};

inline void ParseOoxmlRelsXml(std::string_view xmlUtf8, std::vector<OoxmlRel>& outRels) {
    outRels.clear();
    XmlNode doc;
    if (!ParseXmlTreePptx(xmlUtf8, doc)) return;
    const XmlNode* root = doc.FindFirstLocal("relationships");
    if (!root) return;
    for (const auto& ch : root->children) {
        if (ch.isText || ch.localTag != "relationship") continue;
        OoxmlRel r;
        r.id = std::string(ch.Attr("id"));
        r.type = LowerAsciiStr(ch.Attr("type"));
        r.target = std::string(ch.Attr("target"));
        r.external = (LowerAsciiStr(ch.Attr("targetmode")) == "external");
        if (!r.id.empty() && !r.target.empty()) {
            outRels.push_back(std::move(r));
        }
    }
}


} // namespace DetailPptxOdp
