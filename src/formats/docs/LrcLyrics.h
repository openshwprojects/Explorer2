#pragma once
#include "../common/SubtitleText.h"
// LrcLyrics.h — LRC synchronized lyrics (.lrc): lines "[mm:ss.xx]text", several time tags on one line for a
// repeated line, ID tags such as [ar:Artist] and [ti:Title], and the word times <mm:ss.xx> of enhanced LRC.
// The lines are listed in the order they are sung.

namespace Formats {
namespace DetailLrc {

// "mm:ss", "mm:ss.xx", "mm:ss.xxx" or "mm:ss:xx"; minutes may pass 59
inline bool ParseLrcTime(std::wstring_view s, int64_t& outMs) {
    size_t i = 0;
    int64_t minutes = 0;
    size_t digits = 0;
    while (i < s.size() && s[i] >= L'0' && s[i] <= L'9' && digits < 5) { minutes = minutes * 10 + (s[i++] - L'0'); ++digits; }
    if (digits == 0 || i >= s.size() || s[i] != L':') return false;
    ++i;
    int64_t seconds = 0;
    digits = 0;
    while (i < s.size() && s[i] >= L'0' && s[i] <= L'9' && digits < 2) { seconds = seconds * 10 + (s[i++] - L'0'); ++digits; }
    if (digits == 0 || seconds > 59) return false;
    int64_t frac = 0;
    if (i < s.size() && (s[i] == L'.' || s[i] == L':')) {
        ++i;
        digits = 0;
        while (i < s.size() && s[i] >= L'0' && s[i] <= L'9') {
            if (digits < 3) { frac = frac * 10 + (s[i] - L'0'); ++digits; }
            ++i;
        }
        if (digits == 0) return false;
        while (digits < 3) { frac *= 10; ++digits; }
    }
    if (i != s.size()) return false;
    outMs = (minutes * 60 + seconds) * 1000 + frac;
    return true;
}

inline const wchar_t* IdTagLabel(const std::wstring& keyLower) {
    if (keyLower == L"ti") return L"Title";
    if (keyLower == L"ar") return L"Artist";
    if (keyLower == L"al") return L"Album";
    if (keyLower == L"au") return L"Author";
    if (keyLower == L"lr") return L"Lyricist";
    if (keyLower == L"by") return L"LRC file made by";
    if (keyLower == L"length") return L"Length";
    if (keyLower == L"offset") return L"Offset (ms)";
    if (keyLower == L"re") return L"Made with";
    if (keyLower == L"ve") return L"Version";
    if (keyLower == L"la") return L"Language";
    return nullptr;
}

} // namespace DetailLrc

inline bool ParseLrcLyrics(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    namespace ST = SubtitleText;
    if (raw.empty()) return false;
    const std::vector<std::wstring> lines = ST::SplitLines(ST::DecodeFile(raw));

    struct TimedLine { int64_t ms; size_t order; std::wstring text; };
    std::vector<TimedLine> timed;
    std::vector<std::vector<std::wstring>> tagRows;
    size_t repeated = 0, wordTimed = 0;

    for (const std::wstring& line : lines) {
        std::wstring_view rest(line);
        std::vector<int64_t> times;
        while (!rest.empty() && rest.front() == L'[') {
            const size_t close = rest.find(L']');
            if (close == std::wstring_view::npos) break;
            const std::wstring_view inside = rest.substr(1, close - 1);
            int64_t ms = 0;
            if (DetailLrc::ParseLrcTime(inside, ms)) {
                times.push_back(ms);
            } else if (times.empty()) {
                const size_t colon = inside.find(L':');
                if (colon == std::wstring_view::npos || colon == 0) break;
                std::wstring key;
                for (wchar_t c : inside.substr(0, colon)) key.push_back(ST::LowerAscii(c));
                const std::wstring value = PathUtils::Trim(inside.substr(colon + 1));
                const wchar_t* label = DetailLrc::IdTagLabel(key);
                if (!value.empty() && tagRows.size() < 64) {
                    tagRows.push_back({ label ? std::wstring(label) : (L"[" + key + L"]"), value });
                }
            } else {
                break; // "[" that belongs to the text
            }
            rest.remove_prefix(close + 1);
        }
        if (times.empty()) continue;
        const std::wstring plain = PathUtils::Trim(ST::StripMarkup(rest, false));
        if (plain.size() != PathUtils::Trim(rest).size()) ++wordTimed;
        if (times.size() > 1) ++repeated;
        for (int64_t ms : times) {
            if (timed.size() < 100000) timed.push_back({ ms, timed.size(), plain });
        }
    }
    if (timed.empty()) return false;

    std::stable_sort(timed.begin(), timed.end(), [](const TimedLine& a, const TimedLine& b) { return a.ms < b.ms; });

    SpreadsheetSheet sheet;
    sheet.name = L"Lyrics_LRC";
    sheet.rows.push_back({ L"#", L"Time", L"Lyrics" });
    size_t sung = 0;
    for (const TimedLine& t : timed) {
        if (!t.text.empty()) ++sung;
        if (sheet.rows.size() <= 20000) sheet.rows.push_back({ std::to_wstring(sheet.rows.size()), ST::FormatMs(t.ms), t.text });
    }
    sheet.maxCols = 3;

    SpreadsheetSheet summary;
    summary.name = L"LRC_Summary";
    summary.rows.push_back({ L"Property", L"Value" });
    for (auto& r : tagRows) summary.rows.push_back(std::move(r));
    summary.rows.push_back({ L"Timed lines", std::to_wstring(timed.size()) });
    summary.rows.push_back({ L"Lines with text", std::to_wstring(sung) });
    summary.rows.push_back({ L"Last time tag", ST::FormatMs(timed.back().ms) });
    if (repeated) summary.rows.push_back({ L"Lines sung at several times", std::to_wstring(repeated) });
    if (wordTimed) summary.rows.push_back({ L"Lines with word times (removed)", std::to_wstring(wordTimed) });
    summary.maxCols = 2;

    out.kind = OfficeFileKind::CsvTable;
    out.isSpreadsheet = true;
    out.formatTitle = L"LRC Synchronized Lyrics (.lrc)";
    out.sheets.push_back(std::move(sheet));
    out.sheets.push_back(std::move(summary));
    out.valid = true;
    return true;
}

} // namespace Formats
