#pragma once
// DjVuDoc.h — what a DjVu document (.djvu / .djv) holds, as tables: its pages, outline and text. The pages
// themselves are painted by DjVuPage.h for the page view (PdfViewer).

namespace Formats {
namespace DetailMediaAndScoreDoc {

inline std::wstring DjVuLayers(const std::vector<DjVu::ChunkFacts>& chunks) {
    static constexpr struct { const char* id; const wchar_t* name; } kLayers[] = {
        { "Sjbz", L"text mask (JB2)" }, { "Smmr", L"text mask (fax)" }, { "FGbz", L"ink colours" }, { "FG44", L"ink (IW44)" },
        { "FGjp", L"ink (JPEG)" }, { "FG2k", L"ink (JPEG 2000)" }, { "BG44", L"paper (IW44)" }, { "BGjp", L"paper (JPEG)" }, { "BG2k", L"paper (JPEG 2000)" },
        { "PM44", L"picture (IW44)" }, { "BM44", L"grey picture (IW44)" }, { "TXTz", L"text" }, { "TXTa", L"text" },
        { "ANTz", L"notes" }, { "ANTa", L"notes" }, { "INCL", L"shared parts" } };
    std::wstring line;
    std::wstring last;
    for (const auto& layer : kLayers) {
        const bool has = std::any_of(chunks.begin(), chunks.end(), [&](const DjVu::ChunkFacts& c) { return c.id == layer.id; });
        if (!has || last == layer.name) continue;
        last = layer.name;
        line += (line.empty() ? L"" : L", ") + last;
    }
    return line;
}

inline bool ParseDjVuDocument(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    if (raw.size() < 16 || std::memcmp(raw.data(), "AT&TFORM", 8) != 0) return false;
    DjVu::Storage file;
    if (out.sourceFileSize <= raw.size() || !DjVu::OpenStorage(out.filePath, file)) file = DjVu::Storage::OfMemory(raw);
    else out.sourceReadFully = true;
    DjVu::Document doc;
    if (!doc.Open(std::move(file), DjVu::PartsBeside(out.filePath))) return false;

    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = L"DjVu Document (.djvu)";

    SpreadsheetSheet pages;
    pages.name = L"Pages";
    pages.rows.push_back({ L"#", L"Name", L"Size (px)", L"Resolution", L"Size (mm)", L"Layers", L"Text (characters)" });
    SpreadsheetSheet texts;
    texts.name = L"Text";
    texts.rows.push_back({ L"Page", L"Text" });
    size_t textRoom = 4u * 1024 * 1024;
    size_t pagesWithText = 0;
    const size_t shown = std::min<size_t>(doc.PageCount(), 5000);
    for (size_t i = 0; i < shown; ++i) {
        DjVu::PageInfo info;
        std::vector<DjVu::ChunkFacts> chunks;
        const bool known = doc.Facts(i, info, chunks);
        std::wstring size = L"-", dpi = L"-", mm = L"-";
        if (known) {
            const int w = info.Sideways() ? info.height : info.width;
            const int h = info.Sideways() ? info.width : info.height;
            size = std::to_wstring(w) + L" x " + std::to_wstring(h);
            dpi = std::to_wstring(info.dpi) + L" DPI";
            mm = std::to_wstring(std::lround(w * 25.4 / info.dpi)) + L" x " + std::to_wstring(std::lround(h * 25.4 / info.dpi));
        }
        std::wstring text;
        if (textRoom > 0) {
            text = PathUtils::Utf8ToWide(doc.Text(i));
            textRoom -= std::min(textRoom, text.size());
        }
        if (!text.empty()) {
            ++pagesWithText;
            texts.rows.push_back({ std::to_wstring(i + 1), text });
        }
        const DjVu::Document::Part& part = doc.PageOf(i);
        pages.rows.push_back({ std::to_wstring(i + 1), PathUtils::Utf8ToWide(part.title.empty() ? part.id : part.title),
                               size, dpi, mm, known ? DjVuLayers(chunks) : L"(not found)", std::to_wstring(text.size()) });
    }

    SpreadsheetSheet sum;
    sum.name = L"DjVu_Overview";
    sum.rows.push_back({ L"Property", L"Value" });
    sum.rows.push_back({ L"Kind", doc.Type() == "DJVM" ? (doc.InManyFiles() ? L"Book, each page in a file of its own" : L"Book in one file")
                                : doc.Type() == "DJVU" ? L"Single page" : doc.Type() == "DJVI" ? L"Parts shared by the pages of a book"
                                : doc.Type() == "THUM" ? L"Thumbnails of a book" : L"Single picture (IW44)" });
    sum.rows.push_back({ L"Pages", std::to_wstring(doc.PageCount()) });
    if (shown > 0) sum.rows.push_back({ L"Pages With Text", std::to_wstring(pagesWithText) });
    if (!doc.Outline().empty()) sum.rows.push_back({ L"Outline Entries", std::to_wstring(doc.Outline().size()) });
    sum.rows.push_back({ L"File Size", PathUtils::FormatByteSize(std::max<uint64_t>(out.sourceFileSize, raw.size())) });
    for (const auto& [key, value] : doc.ReadNotes().entries) {
        sum.rows.push_back({ PathUtils::Utf8ToWide(key), PathUtils::Utf8ToWide(value) });
    }
    FinalizeSheetCols(sum);
    out.sheets.push_back(std::move(sum));
    if (shown > 0) {
        FinalizeSheetCols(pages);
        out.sheets.push_back(std::move(pages));
    }
    if (!doc.Outline().empty()) {
        SpreadsheetSheet outline;
        outline.name = L"Outline";
        outline.rows.push_back({ L"Title", L"Leads To" });
        for (const DjVu::OutlineEntry& e : doc.Outline()) {
            outline.rows.push_back({ std::wstring(static_cast<size_t>(e.level) * 4, L' ') + PathUtils::Utf8ToWide(e.title), PathUtils::Utf8ToWide(e.target) });
        }
        FinalizeSheetCols(outline);
        out.sheets.push_back(std::move(outline));
    }
    if (texts.rows.size() > 1) {
        FinalizeSheetCols(texts);
        out.sheets.push_back(std::move(texts));
    }
    out.valid = true;
    return true;
}

} // namespace DetailMediaAndScoreDoc

inline bool ParseDjVuDoc(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) { return DetailMediaAndScoreDoc::ParseDjVuDocument(raw, out); }

} // namespace Formats
