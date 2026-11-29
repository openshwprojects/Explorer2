#pragma once
// SubViewerSub.h — SubViewer 1.0 / 2.0 Timestamped Text Subtitle (.sub) Reader

namespace Formats {
namespace DetailMediaAndScoreDoc {

inline std::string StripSubViewerStyleTags(std::string_view src) {
    std::string out;
    out.reserve(src.size());
    size_t i = 0;
    while (i < src.size()) {
        // SubViewer 2.0 [br] / [BR] line break tag
        if (i + 3 < src.size() && src[i] == '[' &&
            (src[i + 1] == 'b' || src[i + 1] == 'B') &&
            (src[i + 2] == 'r' || src[i + 2] == 'R') &&
            src[i + 3] == ']')
        {
            if (!out.empty() && out.back() != ' ') out.push_back(' ');
            i += 4;
            continue;
        }
        // SubViewer 2.0 / MicroDVD inline style tags: {y:i}, {Y:b}, {s:18}, {c:$FF00FF}, {f:Arial}
        if (src[i] == '{' && i + 3 < src.size() && src[i + 2] == ':') {
            size_t close = src.find('}', i + 3);
            if (close != std::string_view::npos && close - i <= 48) {
                i = close + 1;
                continue;
            }
        }
        out.push_back(src[i++]);
    }
    return out;
}

inline bool IsSubViewerTimePair(std::string_view ln, std::string_view& outStart, std::string_view& outEnd) {
    // Format: HH:MM:SS.cc,HH:MM:SS.cc (11 chars + ',' + 11 chars = 23 chars; also allow .mmm 3-digit ms)
    size_t comma = ln.find(',');
    if (comma < 10 || comma > 12 || comma + 11 > ln.size()) return false;
    std::string_view a = ReaderText::TrimSv(ln.substr(0, comma));
    std::string_view b = ReaderText::TrimSv(ln.substr(comma + 1));
    auto checkTc = [](std::string_view t) -> bool {
        if (t.size() < 10 || t.size() > 12) return false;
        if (t[2] != ':' || t[5] != ':' || (t[8] != '.' && t[8] != ':')) return false;
        for (size_t k : { size_t(0), size_t(1), size_t(3), size_t(4), size_t(6), size_t(7), size_t(9) }) {
            if (!std::isdigit(static_cast<unsigned char>(t[k]))) return false;
        }
        for (size_t k = 10; k < t.size(); ++k) {
            if (!std::isdigit(static_cast<unsigned char>(t[k]))) return false;
        }
        return true;
    };
    if (!checkTc(a) || !checkTc(b)) return false;
    outStart = a;
    outEnd   = b;
    return true;
}

inline bool ParseSubViewerSub(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    if (raw.empty()) return false;
    std::string_view sv(reinterpret_cast<const char*>(raw.data()), raw.size());
    if (sv.find('\0') != std::string_view::npos) return false;
    sv = ReaderText::StripUtf8Bom(sv);

    SpreadsheetSheet sh;
    sh.name = L"Subtitles";
    sh.rows.push_back({ L"#", L"Start", L"End", L"Dialogue Text" });

    std::vector<std::pair<std::wstring, std::wstring>> metaRows;
    size_t cueIdx = 0;
    std::wstring pendingStart, pendingEnd;
    std::string pendingText;

    auto flushCue = [&]() {
        if (!pendingStart.empty() && !pendingText.empty() && sh.rows.size() < 8192) {
            sh.rows.push_back({
                std::to_wstring(++cueIdx),
                pendingStart,
                pendingEnd,
                PathUtils::Utf8ToWide(pendingText)
            });
        }
        pendingStart.clear();
        pendingEnd.clear();
        pendingText.clear();
    };

    size_t ls = 0;
    while (ls < sv.size() && sh.rows.size() < 8192) {
        size_t le = sv.find('\n', ls);
        if (le == std::string_view::npos) le = sv.size();
        std::string_view ln = sv.substr(ls, le - ls);
        while (!ln.empty() && (ln.back() == '\r' || ln.back() == ' ' || ln.back() == '\t')) ln.remove_suffix(1);
        while (!ln.empty() && (ln.front() == ' ' || ln.front() == '\t')) ln.remove_prefix(1);
        ls = (le < sv.size()) ? (le + 1) : sv.size();

        if (ln.empty()) {
            flushCue();
            continue;
        }

        std::string_view tcStart, tcEnd;
        if (IsSubViewerTimePair(ln, tcStart, tcEnd)) {
            flushCue();
            pendingStart = PathUtils::Utf8ToWide(tcStart);
            pendingEnd   = PathUtils::Utf8ToWide(tcEnd);
            continue;
        }

        // SubViewer [INFORMATION] header directives before or outside cues: [TITLE]..., [AUTHOR]..., [FPS]..., [DELAY]...
        if (pendingStart.empty() && ln.front() == '[') {
            size_t rb = ln.find(']');
            if (rb != std::string_view::npos && rb > 1) {
                std::string tagUpper = ReaderText::ToUpperAscii(ln.substr(1, rb - 1));
                std::string_view rest = ReaderText::TrimSv(ln.substr(rb + 1));
                if (tagUpper != "INFORMATION" && tagUpper != "SUBTITLE" && tagUpper != "END INFORMATION" && !rest.empty() && metaRows.size() < 32) {
                    metaRows.emplace_back(PathUtils::Utf8ToWide(tagUpper), PathUtils::Utf8ToWide(rest));
                }
                continue;
            }
        }

        if (!pendingStart.empty()) {
            std::string cleaned = StripSubViewerStyleTags(ln);
            if (!cleaned.empty()) {
                if (!pendingText.empty()) pendingText.push_back(' ');
                pendingText += cleaned;
            }
        }
    }
    flushCue();

    if (cueIdx == 0) return false;
    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = L"SubViewer Subtitle (.sub)";
    FinalizeSheetCols(sh);
    out.sheets.push_back(std::move(sh));

    if (!metaRows.empty()) {
        SpreadsheetSheet infoSh;
        infoSh.name = L"SubViewer_Info";
        infoSh.rows.push_back({ L"Header Tag", L"Value" });
        for (auto& kv : metaRows) {
            infoSh.rows.push_back({ std::move(kv.first), std::move(kv.second) });
        }
        infoSh.rows.push_back({ L"Cue Count", std::to_wstring(cueIdx) });
        FinalizeSheetCols(infoSh);
        out.sheets.push_back(std::move(infoSh));
    }

    out.valid = true;
    return true;
}

} // namespace DetailMediaAndScoreDoc

inline bool ParseSubViewerSubDoc(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    return DetailMediaAndScoreDoc::ParseSubViewerSub(raw, out);
}

} // namespace Formats
