#pragma once
// WordDocx.h — Microsoft Word OOXML Document (.docx / .docm / .dotx) Reader

namespace DetailWordOdt {

// ---- WordprocessingML (.docx): word/document.xml, with word/styles.xml for heading levels and lists ----

struct WordStyle {
    int outline = -1;        // w:outlineLvl of the style (0 = Heading 1 .. 8, 9 = body text), -1 = not set
    int builtinHeading = -1; // outline implied by the built-in style name ("heading 1", "Title", "Subtitle")
    int numbered = -1;       // w:numPr/w:numId of the style: 1 = numbered, 0 = numbering turned off, -1 = not set
    std::string basedOn;
};
using WordStyleMap = std::map<std::string, WordStyle, std::less<>>;

// Outline level implied by a built-in style name or id: "heading 1".."heading 9" ("Heading1"), "Title", "Subtitle"
inline int BuiltinHeadingOutline(std::string_view name) {
    std::string low;
    for (char c : name) {
        if (c != ' ') low.push_back(static_cast<char>((c >= 'A' && c <= 'Z') ? c + 32 : c));
    }
    if (low == "title") return 0;
    if (low == "subtitle") return 1;
    if (low.size() == 8 && low.compare(0, 7, "heading") == 0 && low[7] >= '1' && low[7] <= '9') return low[7] - '1';
    return -1;
}

inline int ParseOutlineLevel(std::string_view val) {
    return (val.size() == 1 && val[0] >= '0' && val[0] <= '9') ? val[0] - '0' : -1;
}

inline WordStyleMap ParseWordStyles(std::string_view xml) {
    namespace X = ::Explorer2::XmlTagScan;
    WordStyleMap styles;
    X::ForEachElement(xml, "style", [&](const X::Element& e) {
        if (X::GetAttr(e.attrs, "type") != "paragraph") return true;
        std::string id(X::GetAttr(e.attrs, "styleId"));
        if (id.empty() || styles.size() >= 4096) return true;
        WordStyle st;
        X::Element child, pPr, numPr;
        if (X::FindChild(e.body, "name", child)) st.builtinHeading = BuiltinHeadingOutline(X::GetAttr(child.attrs, "val"));
        if (X::FindChild(e.body, "basedOn", child)) st.basedOn = std::string(X::GetAttr(child.attrs, "val"));
        if (X::FindChild(e.body, "pPr", pPr)) {
            if (X::FindChild(pPr.body, "outlineLvl", child)) st.outline = ParseOutlineLevel(X::GetAttr(child.attrs, "val"));
            if (X::FindChild(pPr.body, "numPr", numPr) && X::FindChild(numPr.body, "numId", child)) {
                st.numbered = (X::GetAttr(child.attrs, "val") == "0") ? 0 : 1;
            }
        }
        styles.emplace(std::move(id), std::move(st));
        return true;
    });
    return styles;
}

// Outline level (0-8) a paragraph style gives through its basedOn chain, -1 for none. Without a styles part
// (or for an id it does not define) the built-in ids ("Heading1", "Title", ...) still count.
inline int StyleOutline(const WordStyleMap& styles, std::string_view styleId) {
    std::string_view id = styleId;
    for (int hop = 0; hop < 16 && !id.empty(); ++hop) {
        auto it = styles.find(id);
        if (it == styles.end()) return (hop == 0) ? BuiltinHeadingOutline(id) : -1;
        const WordStyle& st = it->second;
        if (st.outline >= 0) return (st.outline <= 8) ? st.outline : -1;
        if (st.builtinHeading >= 0) return st.builtinHeading;
        id = st.basedOn;
    }
    return -1;
}

inline bool StyleNumbered(const WordStyleMap& styles, std::string_view styleId) {
    std::string_view id = styleId;
    for (int hop = 0; hop < 16 && !id.empty(); ++hop) {
        auto it = styles.find(id);
        if (it == styles.end()) return false;
        if (it->second.numbered >= 0) return it->second.numbered == 1;
        id = it->second.basedOn;
    }
    return false;
}

// Walks WordprocessingML (the body of a document, a footnote, a header, a comment) element by element and adds
// its paragraphs to `out`. Paragraphs may nest (a text box's paragraphs sit inside the paragraph that anchors it);
// table rows become one "cell | cell" paragraph each; deleted or moved-away text, the fallback copy of alternate
// content and ruby guide text are not part of what Word shows, so they are skipped.
inline void WalkWordContent(std::string_view sv, const WordStyleMap& styles, ParsedOfficeDocument& out) {
    namespace X = ::Explorer2::XmlTagScan;
    struct OpenPara {
        DocParagraph para;
        std::string styleId;
        int outline = -1;  // the paragraph's own w:outlineLvl
        int numbered = -1; // the paragraph's own w:numPr/w:numId (0 = numbering turned off)
    };
    std::vector<OpenPara> paras;
    int skipDepth = 0, pPrDepth = 0, tableDepth = 0, deepParas = 0; // deepParas: nested past the 64 kept open
    bool inCell = false;
    std::vector<std::wstring> rowCells;
    std::wstring cellText;

    auto isSkipped = [](std::string_view n) {
        return n == "del" || n == "moveFrom" || n == "Fallback" || n == "pPrChange" || n == "rPrChange" || n == "rt";
    };
    auto finishParagraph = [&](OpenPara&& op) {
        int outline = op.outline;
        if (outline < 0 && !op.styleId.empty()) outline = StyleOutline(styles, op.styleId);
        if (outline >= 0 && outline <= 8) op.para.headingLevel = std::min(outline + 1, 3);
        bool numbered = (op.numbered >= 0) ? (op.numbered == 1) : (!op.styleId.empty() && StyleNumbered(styles, op.styleId));
        op.para.isBullet = numbered && op.para.headingLevel == 0;
        if (tableDepth > 0 && inCell) {
            if (!op.para.text.empty()) {
                if (!cellText.empty()) cellText.push_back(L' ');
                cellText += op.para.text;
            }
        } else {
            EmitDocParagraph(out, std::move(op.para));
        }
    };

    size_t pos = 0;
    X::XmlTag t;
    while (X::NextTag(sv, pos, t)) {
        const std::string_view n = t.localName;
        if (isSkipped(n)) {
            if (t.isClosing) { if (skipDepth > 0) --skipDepth; }
            else if (!t.isSelfClosing) ++skipDepth;
            continue;
        }
        if (skipDepth > 0) continue;

        if (n == "p") {
            if (t.isClosing) {
                if (deepParas > 0) {
                    --deepParas; // its text went to the paragraph enclosing it
                } else if (!paras.empty()) {
                    OpenPara op = std::move(paras.back());
                    paras.pop_back();
                    pPrDepth = 0;
                    finishParagraph(std::move(op));
                }
            } else if (!t.isSelfClosing) {
                if (paras.size() < 64) paras.emplace_back();
                else ++deepParas;
                pPrDepth = 0;
            }
            continue;
        }
        if (n == "pPr") {
            if (t.isClosing) { if (pPrDepth > 0) --pPrDepth; }
            else if (!t.isSelfClosing && !paras.empty()) ++pPrDepth;
            continue;
        }
        if (pPrDepth > 0) { // paragraph properties: style, outline level, numbering (tab stops here are not text)
            if (t.isClosing || paras.empty()) continue;
            OpenPara& op = paras.back();
            if (n == "pStyle") op.styleId = std::string(X::GetAttr(t.attrs, "val"));
            else if (n == "outlineLvl") op.outline = ParseOutlineLevel(X::GetAttr(t.attrs, "val"));
            else if (n == "numId") op.numbered = (X::GetAttr(t.attrs, "val") == "0") ? 0 : 1;
            continue;
        }

        if (n == "tbl") {
            if (t.isClosing) {
                if (tableDepth > 0 && --tableDepth == 0) inCell = false;
            } else if (!t.isSelfClosing) {
                ++tableDepth;
            }
            continue;
        }
        if (tableDepth == 1 && n == "tr") {
            if (t.isClosing) {
                while (!rowCells.empty() && rowCells.back().empty()) rowCells.pop_back();
                if (!rowCells.empty()) {
                    DocParagraph row;
                    for (size_t i = 0; i < rowCells.size(); ++i) {
                        if (i > 0) row.text += L" | ";
                        row.text += rowCells[i];
                    }
                    row.isTableRow = true;
                    EmitDocParagraph(out, std::move(row));
                }
            }
            rowCells.clear();
            inCell = false;
            continue;
        }
        if (tableDepth == 1 && n == "tc") {
            if (t.isClosing) {
                rowCells.push_back(std::move(cellText));
                inCell = false;
            } else if (t.isSelfClosing) {
                rowCells.emplace_back();
            } else {
                inCell = true;
            }
            cellText.clear();
            continue;
        }

        if (t.isClosing || paras.empty()) continue;
        std::wstring& text = paras.back().para.text;
        if (n == "t") {
            if (t.isSelfClosing) continue;
            std::string_view body;
            size_t after = 0;
            if (!X::FindElementBody(sv, t.afterTag, "t", body, after)) break;
            pos = after;
            std::string decoded = X::DecodeText(body);
            std::string_view run = decoded;
            if (X::GetAttr(t.attrs, "space") != "preserve") run = X::TrimWs(run); // Word drops it without xml:space
            text += PathUtils::Utf8ToWide(run);
        } else if (n == "tab" || n == "ptab") {
            text.push_back(L'\t');
        } else if (n == "br" || n == "cr") {
            text.push_back(L'\n');
        } else if (n == "noBreakHyphen") {
            text.push_back(L'-');
        }
    }
    while (!paras.empty()) { // a document cut short: keep what its open paragraphs hold
        OpenPara op = std::move(paras.back());
        paras.pop_back();
        finishParagraph(std::move(op));
    }
}

// The main part of a document: <w:document><w:body>
inline bool ParseOoxmlWordXml(std::string_view sv, const WordStyleMap& styles, ParsedOfficeDocument& out) {
    namespace X = ::Explorer2::XmlTagScan;
    {
        size_t probe = 0;
        X::XmlTag t;
        bool sawRoot = false, sawBody = false;
        while (!sawBody && X::NextTag(sv, probe, t)) {
            if (t.isClosing) continue;
            if (!sawRoot) {
                if (t.localName != "document") return false;
                sawRoot = true;
            } else if (t.localName == "body") {
                sawBody = true;
            }
        }
        if (!sawBody) return false;
    }

    out.kind = OfficeFileKind::WordDocx;
    out.isSpreadsheet = false;
    out.formatTitle = L"Microsoft Word Document (.docx)";
    WalkWordContent(sv, styles, out);
    out.valid = true;
    return true;
}

// Resolves OPC relationships: the targets of the relationships whose type ends with `typeSuffix` in the .rels
// part belonging to `partName` ("" = the package itself), as part names relative to the package root
inline std::vector<std::wstring> FindRelatedParts(const std::wstring& zipPath, const std::string& partName,
                                                  std::string_view typeSuffix) {
    namespace X = ::Explorer2::XmlTagScan;
    std::vector<std::wstring> found;
    size_t slash = partName.rfind('/');
    std::string folder = (slash == std::string::npos) ? std::string() : partName.substr(0, slash + 1);
    std::string fileName = (slash == std::string::npos) ? partName : partName.substr(slash + 1);
    std::string relsName = folder + "_rels/" + fileName + ".rels";
    std::vector<uint8_t> rels;
    if (!ZipDeflate::ExtractZipFileByName(zipPath, PathUtils::Utf8ToWide(relsName), rels) || rels.empty()) return found;
    std::string xml = X::DocumentToUtf8(rels.data(), rels.size());
    X::ForEachElement(xml, "Relationship", [&](const X::Element& e) {
        std::string_view type = X::GetAttr(e.attrs, "Type");
        if (type.size() < typeSuffix.size() || type.substr(type.size() - typeSuffix.size()) != typeSuffix) return true;
        if (X::GetAttr(e.attrs, "TargetMode") == "External") return true;
        const std::string target = X::AttrText(e.attrs, "Target");
        if (target.empty()) return true;
        std::string resolved = (target.front() == '/') ? std::string() : folder;
        size_t i = (target.front() == '/') ? 1 : 0;
        while (i < target.size()) {
            size_t next = target.find('/', i);
            std::string seg = target.substr(i, (next == std::string::npos ? target.size() : next) - i);
            i = (next == std::string::npos) ? target.size() : next + 1;
            if (seg.empty() || seg == ".") continue;
            if (seg == "..") {
                if (!resolved.empty()) resolved.pop_back(); // the trailing '/'
                size_t cut = resolved.rfind('/');
                resolved = (cut == std::string::npos) ? std::string() : resolved.substr(0, cut + 1);
                continue;
            }
            resolved += seg;
            if (next != std::string::npos) resolved.push_back('/');
        }
        found.push_back(PathUtils::Utf8ToWide(resolved));
        return found.size() < 64;
    });
    return found;
}

// The first of them, empty when there is none
inline std::wstring FindRelatedPart(const std::wstring& zipPath, const std::string& partName, std::string_view typeSuffix) {
    const std::vector<std::wstring> all = FindRelatedParts(zipPath, partName, typeSuffix);
    return all.empty() ? std::wstring() : all.front();
}

// What a document holds beside its body: headers and footers, footnotes and endnotes, comments. Each kind is
// added under a heading of its own, after the body.
inline void AppendWordSideParts(const std::wstring& fullPath, const std::string& mainPart, const WordStyleMap& styles,
                                ParsedOfficeDocument& out) {
    namespace X = ::Explorer2::XmlTagScan;
    const auto readPart = [&](const std::wstring& part, std::string& xml) {
        std::vector<uint8_t> bytes;
        if (!ZipDeflate::ExtractZipFileByName(fullPath, part, bytes) || bytes.empty()) return false;
        xml = X::DocumentToUtf8(bytes.data(), bytes.size());
        return true;
    };
    const auto addSection = [&](const wchar_t* heading, ParsedOfficeDocument& section) {
        if (section.paragraphs.empty()) return;
        EmitDocParagraph(out, { heading, 2, false, false });
        for (DocParagraph& p : section.paragraphs) EmitDocParagraph(out, std::move(p));
    };

    // Headers and footers: a document has up to three of each per section (first page, odd, even), often with
    // the same text; a text is shown once
    const struct { const char* type; const wchar_t* heading; } kPageParts[] = { { "/header", L"Header" }, { "/footer", L"Footer" } };
    for (const auto& kind : kPageParts) {
        ParsedOfficeDocument section;
        std::vector<std::wstring> seen;
        for (const std::wstring& part : FindRelatedParts(fullPath, mainPart, kind.type)) {
            std::string xml;
            ParsedOfficeDocument one;
            if (!readPart(part, xml)) continue;
            WalkWordContent(xml, styles, one);
            std::wstring joined;
            for (const DocParagraph& p : one.paragraphs) joined += p.text + L"\n";
            if (joined.empty() || std::find(seen.begin(), seen.end(), joined) != seen.end()) continue;
            seen.push_back(std::move(joined));
            for (DocParagraph& p : one.paragraphs) section.paragraphs.push_back(std::move(p));
        }
        addSection(kind.heading, section);
    }

    // Footnotes and endnotes: one element per note; the separator lines Word keeps among them are not notes
    const struct { const char* type; const char* element; const wchar_t* heading; } kNotes[] = {
        { "/footnotes", "footnote", L"Footnotes" }, { "/endnotes", "endnote", L"Endnotes" } };
    for (const auto& kind : kNotes) {
        std::string xml;
        const std::wstring part = FindRelatedPart(fullPath, mainPart, kind.type);
        if (part.empty() || !readPart(part, xml)) continue;
        ParsedOfficeDocument section;
        X::ForEachElement(xml, kind.element, [&](const X::Element& e) {
            const std::string_view type = X::GetAttr(e.attrs, "type");
            if (type.empty() || type == "normal") WalkWordContent(e.body, styles, section);
            return true;
        });
        addSection(kind.heading, section);
    }

    // Comments, each led by who wrote it
    std::string xml;
    const std::wstring commentsPart = FindRelatedPart(fullPath, mainPart, "/comments");
    if (!commentsPart.empty() && readPart(commentsPart, xml)) {
        ParsedOfficeDocument section;
        X::ForEachElement(xml, "comment", [&](const X::Element& e) {
            const size_t first = section.paragraphs.size();
            WalkWordContent(e.body, styles, section);
            const std::wstring author = PathUtils::Utf8ToWide(X::AttrText(e.attrs, "author"));
            if (section.paragraphs.size() > first && !author.empty()) {
                section.paragraphs[first].text = author + L": " + section.paragraphs[first].text;
            }
            return true;
        });
        addSection(L"Comments", section);
    }

    // Title and author, as the package records them
    const std::wstring corePart = FindRelatedPart(fullPath, std::string(), "/core-properties");
    if (!corePart.empty() && readPart(corePart, xml)) {
        ParsedOfficeDocument section;
        const std::wstring title = PathUtils::Utf8ToWide(X::ChildText(xml, "title", false));
        const std::wstring author = PathUtils::Utf8ToWide(X::ChildText(xml, "creator", false));
        if (!title.empty()) section.paragraphs.push_back({ L"Title: " + title, 0, false, false });
        if (!author.empty()) section.paragraphs.push_back({ L"Author: " + author, 0, false, false });
        addSection(L"Document properties", section);
    }
}

inline bool ParseWordprocessingPackage(const std::wstring& fullPath, ParsedOfficeDocument& out) {
    std::wstring mainPart = FindRelatedPart(fullPath, std::string(), "/officeDocument");
    if (mainPart.empty()) mainPart = L"word/document.xml";
    std::vector<uint8_t> docBytes;
    if (!ZipDeflate::ExtractZipFileByName(fullPath, mainPart, docBytes) || docBytes.empty()) return false;
    std::string docXml = ::Explorer2::XmlTagScan::DocumentToUtf8(docBytes.data(), docBytes.size());
    docBytes.clear();
    docBytes.shrink_to_fit();

    WordStyleMap styles;
    const std::string mainPartUtf8 = PathUtils::WideToUtf8(mainPart);
    std::wstring stylesPart = FindRelatedPart(fullPath, mainPartUtf8, "/styles");
    if (stylesPart.empty()) stylesPart = L"word/styles.xml";
    std::vector<uint8_t> stylesBytes;
    if (ZipDeflate::ExtractZipFileByName(fullPath, stylesPart, stylesBytes) && !stylesBytes.empty()) {
        styles = ParseWordStyles(::Explorer2::XmlTagScan::DocumentToUtf8(stylesBytes.data(), stylesBytes.size()));
    }
    if (!ParseOoxmlWordXml(docXml, styles, out)) return false;
    AppendWordSideParts(fullPath, mainPartUtf8, styles, out);

    const std::wstring ext = PathUtils::GetExtension(fullPath);
    if (ext == L".docm") out.formatTitle = L"Microsoft Word Macro-Enabled Document (.docm)";
    else if (ext == L".dotx") out.formatTitle = L"Microsoft Word Template (.dotx)";
    else if (ext == L".dotm") out.formatTitle = L"Microsoft Word Macro-Enabled Template (.dotm)";

    if (out.paragraphs.empty()) {
        out.paragraphs.push_back({ L"(Pusty dokument Word .docx / Empty Word document)", 0, false, false });
    }
    return true;
}

} // namespace DetailWordOdt

namespace Formats {

inline bool ParseWordDocx(const std::wstring& fullPath, ParsedOfficeDocument& out) {
    return DetailWordOdt::ParseWordprocessingPackage(fullPath, out);
}

} // namespace Formats
