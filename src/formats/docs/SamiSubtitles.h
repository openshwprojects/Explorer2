#pragma once
#include "../common/SubtitleText.h"
// SamiSubtitles.h — Microsoft SAMI captions (.smi, .sami): <SYNC Start=ms> blocks holding one <P Class=...>
// per language. A cue runs until the next SYNC of its language; a block that holds only &nbsp; clears the
// caption and so ends the cue before it.

namespace Formats {

inline bool ParseSamiSubtitles(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    namespace ST = SubtitleText;
    if (raw.size() < 12) return false;
    const std::wstring text = ST::DecodeFile(raw);
    const std::wstring_view doc(text);

    struct Cue { int64_t startMs; std::wstring cls; std::wstring text; };
    std::vector<Cue> cues;          // text empty: the caption of that class is cleared at startMs
    std::wstring title;
    bool sawSami = false;
    size_t badSync = 0;

    int64_t syncMs = -1;
    std::wstring curClass;
    size_t textStart = std::wstring_view::npos;
    auto closeBlock = [&](size_t textEnd) {
        if (syncMs < 0 || textStart == std::wstring_view::npos || textEnd < textStart) return;
        if (cues.size() < 200000) {
            cues.push_back({ syncMs, curClass, ST::JoinCueLines(ST::MarkupToLines(doc.substr(textStart, textEnd - textStart))) });
        }
        textStart = std::wstring_view::npos;
    };

    size_t pos = 0;
    while (pos < doc.size()) {
        const size_t lt = doc.find(L'<', pos);
        if (lt == std::wstring_view::npos) break;
        if (doc.substr(lt, 4) == L"<!--") {
            const size_t endComment = doc.find(L"-->", lt + 4);
            if (endComment == std::wstring_view::npos) break;
            pos = endComment + 3;
            continue;
        }
        const size_t gt = doc.find(L'>', lt + 1);
        if (gt == std::wstring_view::npos) break;
        const std::wstring_view tag = doc.substr(lt + 1, gt - lt - 1);
        pos = gt + 1;
        bool closing = false;
        const std::wstring name = ST::TagLocalName(tag, closing);

        if (name == L"sami") { sawSami = true; continue; }
        if (!sawSami) continue;
        if (name == L"title" && !closing && title.empty()) {
            const size_t endTitle = doc.find(L"</", pos);
            if (endTitle != std::wstring_view::npos) title = ST::JoinCueLines(ST::MarkupToLines(doc.substr(pos, endTitle - pos)));
        } else if (name == L"sync" && !closing) {
            closeBlock(lt);
            const std::wstring start = ST::TagAttr(tag, L"start");
            syncMs = -1;
            if (!start.empty() && start.find_first_not_of(L"0123456789") == std::wstring::npos && start.size() <= 12) {
                syncMs = 0;
                for (wchar_t c : start) syncMs = syncMs * 10 + (c - L'0');
            } else {
                ++badSync;
            }
            curClass.clear();
            textStart = pos;
        } else if (name == L"p" && !closing && syncMs >= 0) {
            closeBlock(lt); // a second <P> of the same SYNC: another language
            curClass = ST::TagAttr(tag, L"class");
            textStart = pos;
        } else if ((name == L"body" || name == L"sami") && closing) {
            closeBlock(lt);
            syncMs = -1;
        }
    }
    closeBlock(doc.size());
    if (!sawSami) return false;

    std::stable_sort(cues.begin(), cues.end(), [](const Cue& a, const Cue& b) { return a.startMs < b.startMs; });

    SpreadsheetSheet sheet;
    sheet.name = L"Subtitles_SAMI";
    sheet.rows.push_back({ L"#", L"Start Time", L"End Time", L"Duration (s)", L"Language Class", L"Dialogue Text" });
    std::vector<std::wstring> classes;
    size_t shown = 0;
    int64_t maxEnd = 0;
    for (size_t i = 0; i < cues.size(); ++i) {
        if (cues[i].text.empty()) continue;
        // ends where the next block of the same class starts
        int64_t endMs = cues[i].startMs;
        for (size_t j = i + 1; j < cues.size(); ++j) {
            if (cues[j].cls == cues[i].cls && cues[j].startMs > cues[i].startMs) { endMs = cues[j].startMs; break; }
        }
        ++shown;
        maxEnd = std::max(maxEnd, endMs);
        if (!cues[i].cls.empty() && std::find(classes.begin(), classes.end(), cues[i].cls) == classes.end() && classes.size() < 32) {
            classes.push_back(cues[i].cls);
        }
        if (sheet.rows.size() <= 20000) {
            sheet.rows.push_back({ std::to_wstring(shown), ST::FormatMs(cues[i].startMs), ST::FormatMs(endMs),
                                   ST::FormatSeconds(endMs - cues[i].startMs), cues[i].cls, cues[i].text });
        }
    }
    if (shown == 0) return false;
    sheet.maxCols = 6;

    SpreadsheetSheet summary;
    summary.name = L"SAMI_Summary";
    summary.rows.push_back({ L"Property", L"Value" });
    if (!title.empty()) summary.rows.push_back({ L"Title", title });
    summary.rows.push_back({ L"Cues", std::to_wstring(shown) });
    summary.rows.push_back({ L"Running time", ST::FormatMs(maxEnd) });
    if (!classes.empty()) {
        std::wstring joined;
        for (const auto& c : classes) joined += (joined.empty() ? L"" : L", ") + c;
        summary.rows.push_back({ L"Language classes", joined });
    }
    if (badSync) summary.rows.push_back({ L"SYNC tags without a readable Start (skipped)", std::to_wstring(badSync) });
    summary.maxCols = 2;

    out.kind = OfficeFileKind::CsvTable;
    out.isSpreadsheet = true;
    out.formatTitle = L"SAMI Captions (.smi)";
    out.sheets.push_back(std::move(sheet));
    out.sheets.push_back(std::move(summary));
    out.valid = true;
    return true;
}

} // namespace Formats
