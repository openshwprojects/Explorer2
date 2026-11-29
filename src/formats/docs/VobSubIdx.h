#pragma once
// VobSubIdx.h — DVD VobSub Subtitle Index (.idx) Reader

namespace Formats {
namespace DetailMediaAndScoreDoc {

inline bool ParseVobSubIdx(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    if (raw.empty()) return false;
    std::string_view sv(reinterpret_cast<const char*>(raw.data()), raw.size());
    if (sv.find('\0') != std::string_view::npos) return false;
    sv = ReaderText::StripUtf8Bom(sv);

    if (sv.find("VobSub index file") == std::string_view::npos &&
        (sv.find("timestamp:") == std::string_view::npos || sv.find("id:") == std::string_view::npos))
    {
        return false;
    }

    std::wstring resSize, orgCoords, langIdx, palette, globalDelay;
    std::wstring curLang = L"und";
    std::wstring curTrackIdx = L"0";
    struct IdxTrack { std::wstring lang, indexStr; size_t cueCount = 0; };
    struct IdxCue   { std::wstring trackIdx, lang, ts, filepos; };
    std::vector<IdxTrack> tracks;
    std::vector<IdxCue> cues;

    size_t ls = 0;
    while (ls < sv.size()) {
        size_t le = sv.find('\n', ls);
        if (le == std::string_view::npos) le = sv.size();
        std::string_view ln = ReaderText::TrimSv(sv.substr(ls, le - ls));
        ls = (le < sv.size()) ? (le + 1) : sv.size();
        if (ln.empty() || ln[0] == '#') continue;

        std::string low = PathUtils::ToLowerAscii(ln);
        if (low.rfind("size:", 0) == 0) {
            resSize = PathUtils::Trim(PathUtils::Utf8ToWide(ln.substr(5)));
        } else if (low.rfind("org:", 0) == 0) {
            orgCoords = PathUtils::Trim(PathUtils::Utf8ToWide(ln.substr(4)));
        } else if (low.rfind("langidx:", 0) == 0) {
            langIdx = PathUtils::Trim(PathUtils::Utf8ToWide(ln.substr(8)));
        } else if (low.rfind("palette:", 0) == 0) {
            palette = PathUtils::Trim(PathUtils::Utf8ToWide(ln.substr(8)));
        } else if (low.rfind("delay:", 0) == 0) {
            globalDelay = PathUtils::Trim(PathUtils::Utf8ToWide(ln.substr(6)));
        } else if (low.rfind("id:", 0) == 0) {
            // e.g. "id: en, index: 0"
            std::string_view rest = ReaderText::TrimSv(ln.substr(3));
            size_t idxPos = low.find("index:");
            if (idxPos != std::string::npos && idxPos > 3) {
                std::string_view langPart = ReaderText::TrimSv(ln.substr(3, idxPos - 3));
                while (!langPart.empty() && langPart.back() == ',') langPart.remove_suffix(1);
                curLang = PathUtils::Trim(PathUtils::Utf8ToWide(langPart));
                curTrackIdx = PathUtils::Trim(PathUtils::Utf8ToWide(ReaderText::TrimSv(ln.substr(idxPos + 6))));
            } else {
                curLang = PathUtils::Trim(PathUtils::Utf8ToWide(rest));
                curTrackIdx = std::to_wstring(tracks.size());
            }
            if (tracks.size() < 64) {
                tracks.push_back({ curLang, curTrackIdx, 0 });
            }
        } else if (low.rfind("timestamp:", 0) == 0 && cues.size() < 8192) {
            size_t fp = low.find("filepos:");
            std::string_view tsPart = (fp != std::string::npos) ? ln.substr(10, fp - 10) : ln.substr(10);
            while (!tsPart.empty() && (tsPart.back() == ',' || tsPart.back() == ' ' || tsPart.back() == '\t')) tsPart.remove_suffix(1);
            std::string_view fpPart = (fp != std::string::npos) ? ReaderText::TrimSv(ln.substr(fp + 8)) : std::string_view{};
            if (!tsPart.empty()) {
                cues.push_back({ curTrackIdx, curLang, PathUtils::Trim(PathUtils::Utf8ToWide(tsPart)), PathUtils::Trim(PathUtils::Utf8ToWide(fpPart)) });
                if (!tracks.empty()) ++tracks.back().cueCount;
            }
        }
    }

    // Reject false-positive comment-only files with neither cues nor valid VobSub directives
    if (cues.empty() && resSize.empty() && palette.empty() && tracks.empty()) {
        return false;
    }

    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = L"DVD VobSub Subtitle Index (.idx)";

    SpreadsheetSheet hdr;
    hdr.name = L"VobSub_Info";
    hdr.rows.push_back({ L"Directive", L"Value" });
    if (!resSize.empty())     hdr.rows.push_back({ L"Video Size", resSize });
    if (!orgCoords.empty())   hdr.rows.push_back({ L"Origin", orgCoords });
    if (!langIdx.empty())     hdr.rows.push_back({ L"Default Language Index", langIdx });
    if (!globalDelay.empty()) hdr.rows.push_back({ L"Global Delay", globalDelay });
    if (!palette.empty())     hdr.rows.push_back({ L"Palette", palette });
    if (!tracks.empty()) {
        std::wstring trkSummary;
        for (size_t i = 0; i < tracks.size(); ++i) {
            if (i > 0) trkSummary += L", ";
            trkSummary += L"#" + tracks[i].indexStr + L":" + tracks[i].lang + L" (" + std::to_wstring(tracks[i].cueCount) + L")";
        }
        hdr.rows.push_back({ L"Language Streams", trkSummary });
    }
    hdr.rows.push_back({ L"Subtitle Cues", std::to_wstring(cues.size()) });
    FinalizeSheetCols(hdr);
    out.sheets.push_back(std::move(hdr));

    if (!cues.empty()) {
        SpreadsheetSheet csh;
        csh.name = L"Timestamps";
        csh.rows.push_back({ L"#", L"Stream ID", L"Timestamp", L"File Offset (Hex)" });
        for (size_t i = 0; i < cues.size(); ++i) {
            std::wstring streamLabel = cues[i].lang + (cues[i].trackIdx.empty() ? L"" : (L" [#" + cues[i].trackIdx + L"]"));
            std::wstring hexOff = cues[i].filepos.empty() ? L"" :
                ((cues[i].filepos.rfind(L"0x", 0) == 0 || cues[i].filepos.rfind(L"0X", 0) == 0) ? cues[i].filepos : (L"0x" + cues[i].filepos));
            csh.rows.push_back({ std::to_wstring(i + 1), std::move(streamLabel), cues[i].ts, std::move(hexOff) });
        }
        FinalizeSheetCols(csh);
        out.sheets.push_back(std::move(csh));
    }
    out.valid = true;
    return true;
}

} // namespace DetailMediaAndScoreDoc

inline bool ParseVobSubIdxDoc(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    return DetailMediaAndScoreDoc::ParseVobSubIdx(raw, out);
}

} // namespace Formats
