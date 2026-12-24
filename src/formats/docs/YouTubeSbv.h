#pragma once
#include "../common/SubtitleText.h"
// YouTubeSbv.h — YouTube / SubViewer captions (.sbv): cues of a line "h:mm:ss.mmm,h:mm:ss.mmm" followed by
// one or more lines of text and an empty line.

namespace Formats {

inline bool ParseYouTubeSbv(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    namespace ST = SubtitleText;
    if (raw.empty()) return false;
    const std::vector<std::wstring> lines = ST::SplitLines(ST::DecodeFile(raw));

    auto parseTiming = [](const std::wstring& line, int64_t& startMs, int64_t& endMs) {
        const size_t comma = line.find(L',');
        if (comma == std::wstring::npos || line.find(L':') == std::wstring::npos) return false;
        return ST::ParseTimestampMs(std::wstring_view(line).substr(0, comma), startMs) &&
               ST::ParseTimestampMs(std::wstring_view(line).substr(comma + 1), endMs) && endMs >= startMs;
    };

    ST::CueTable table(L"Subtitles_SBV");
    size_t styled = 0;
    size_t i = 0;
    while (i < lines.size()) {
        int64_t startMs = 0, endMs = 0;
        if (!parseTiming(lines[i], startMs, endMs)) {
            // a line that looks like a timing but is not one counts as a cue that could not be read
            if (lines[i].find(L',') != std::wstring::npos && lines[i].find(L':') != std::wstring::npos &&
                lines[i].find_first_not_of(L"0123456789:., ") == std::wstring::npos) {
                ++table.skipped;
            }
            ++i;
            continue;
        }
        std::vector<std::wstring> text;
        size_t j = i + 1;
        int64_t s2 = 0, e2 = 0;
        while (j < lines.size() && !lines[j].empty() && !parseTiming(lines[j], s2, e2)) {
            std::wstring plain = ST::StripMarkup(lines[j], false);
            if (plain != lines[j]) ++styled;
            text.push_back(std::move(plain));
            ++j;
        }
        table.Add(startMs, endMs, ST::JoinCueLines(text));
        i = j;
    }

    std::vector<std::vector<std::wstring>> extra;
    if (styled) extra.push_back({ L"Lines with styling tags (removed)", std::to_wstring(styled) });
    return table.Finish(out, L"YouTube Captions (.sbv)", L"SBV_Summary", extra);
}

} // namespace Formats
