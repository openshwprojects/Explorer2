#pragma once
// CmxEdl.h — CMX 3600 Edit Decision List (.edl) Reader

namespace Formats {
namespace DetailMediaAndScoreDoc {

inline bool ParseCmxEdl(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    if (raw.empty()) return false;
    std::string_view sv(reinterpret_cast<const char*>(raw.data()), raw.size());
    if (sv.find('\0') != std::string_view::npos) return false;
    sv = ReaderText::StripUtf8Bom(sv);

    std::wstring edlTitle, fcmMode;

    struct EdlEvent {
        std::wstring num, reel, chan, trans, srcIn, srcOut, recIn, recOut, clipName, notes;
    };
    std::vector<EdlEvent> events;

    auto isTimecode = [](std::string_view t) {
        if (t.size() != 11) return false;
        if ((t[2] != ':' && t[2] != ';') || (t[5] != ':' && t[5] != ';') || (t[8] != ':' && t[8] != ';')) return false;
        for (size_t k : { size_t(0), size_t(1), size_t(3), size_t(4), size_t(6), size_t(7), size_t(9), size_t(10) }) {
            if (!std::isdigit(static_cast<unsigned char>(t[k]))) return false;
        }
        return true;
    };

    size_t ls = 0;
    while (ls < sv.size() && events.size() < 8192) {
        size_t le = sv.find('\n', ls);
        if (le == std::string_view::npos) le = sv.size();
        std::string_view ln = ReaderText::TrimSv(sv.substr(ls, le - ls));
        ls = (le < sv.size()) ? (le + 1) : sv.size();
        if (ln.empty()) continue;

        if (ln.size() >= 6 && ReaderText::AsciiEqCI(ln.substr(0, 6), "title:")) {
            edlTitle = PathUtils::Trim(PathUtils::Utf8ToWide(ln.substr(6)));
            continue;
        }
        if (ln.size() >= 4 && ReaderText::AsciiEqCI(ln.substr(0, 4), "fcm:")) {
            fcmMode = PathUtils::Trim(PathUtils::Utf8ToWide(ln.substr(4)));
            continue;
        }
        if (ln[0] == '*' && !events.empty()) {
            std::string low = PathUtils::ToLowerAscii(ln);
            size_t fromCn = low.find("from clip name:");
            size_t toCn   = low.find("to clip name:");
            size_t anyCn  = low.find("clip name:");
            if (fromCn != std::string::npos) {
                events.back().clipName = PathUtils::Trim(PathUtils::Utf8ToWide(ln.substr(fromCn + 15)));
            } else if (toCn != std::string::npos) {
                std::wstring tcName = PathUtils::Trim(PathUtils::Utf8ToWide(ln.substr(toCn + 13)));
                if (events.back().clipName.empty()) events.back().clipName = L"-> " + tcName;
                else events.back().clipName += L" -> " + tcName;
            } else if (anyCn != std::string::npos) {
                events.back().clipName = PathUtils::Trim(PathUtils::Utf8ToWide(ln.substr(anyCn + 10)));
            } else {
                std::string_view cmt = ReaderText::TrimSv(ln.substr(1));
                if (cmt.size() >= 8 && ReaderText::AsciiEqCI(cmt.substr(0, 8), "comment:")) {
                    cmt = ReaderText::TrimSv(cmt.substr(8));
                }
                if (!cmt.empty()) {
                    if (!events.back().notes.empty()) events.back().notes += L"; ";
                    events.back().notes += PathUtils::Utf8ToWide(cmt);
                }
            }
            continue;
        }

        // CMX 3600 M2 motion-effect line: "M2   AX       050.0                00:01:00:00"
        if (ln.size() >= 3 && (ln[0] == 'M' || ln[0] == 'm') && ln[1] == '2' &&
            (ln[2] == ' ' || ln[2] == '\t') && !events.empty())
        {
            std::string_view mrem = ln.substr(2), mReel, mSpeed;
            if (ReaderText::NextTokenSv(mrem, mReel) && ReaderText::NextTokenSv(mrem, mSpeed)) {
                if (!events.back().notes.empty()) events.back().notes += L"; ";
                events.back().notes += L"M2 speed=" + PathUtils::Utf8ToWide(mSpeed) + L" fps";
            }
            continue;
        }

        // Tokenize potential CMX 3600 event row
        std::vector<std::string_view> toks;
        {
            std::string_view rem = ln, tok;
            while (ReaderText::NextTokenSv(rem, tok) && toks.size() < 16) toks.push_back(tok);
        }
        if (toks.size() >= 8 && std::isdigit(static_cast<unsigned char>(toks[0][0]))) {
            size_t tcIdx = toks.size() - 4;
            if (isTimecode(toks[tcIdx]) && isTimecode(toks[tcIdx + 1]) &&
                isTimecode(toks[tcIdx + 2]) && isTimecode(toks[tcIdx + 3]))
            {
                EdlEvent ev;
                ev.num    = PathUtils::Utf8ToWide(toks[0]);
                ev.reel   = PathUtils::Utf8ToWide(toks[1]);
                ev.chan   = PathUtils::Utf8ToWide(toks[2]);
                ev.trans  = PathUtils::Utf8ToWide(toks[3]);
                if (tcIdx > 4) {
                    ev.trans += L" " + PathUtils::Utf8ToWide(toks[4]); // dissolve/wipe frame duration
                }
                ev.srcIn  = PathUtils::Utf8ToWide(toks[tcIdx]);
                ev.srcOut = PathUtils::Utf8ToWide(toks[tcIdx + 1]);
                ev.recIn  = PathUtils::Utf8ToWide(toks[tcIdx + 2]);
                ev.recOut = PathUtils::Utf8ToWide(toks[tcIdx + 3]);
                events.push_back(std::move(ev));
            }
        }
    }

    // Require at least one valid CMX 3600 edit event (reject plain prose starting with "Title: ...")
    if (events.empty()) return false;

    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = L"CMX 3600 Edit Decision List (.edl)";

    SpreadsheetSheet sh;
    sh.name = L"EDL_Events";
    sh.rows.push_back({ L"Event #", L"Reel", L"Channel", L"Trans", L"Src In", L"Src Out", L"Rec In", L"Rec Out", L"Clip Name", L"Notes / Motion" });
    if (!edlTitle.empty() || !fcmMode.empty()) {
        sh.rows.push_back({ L"TITLE", edlTitle, fcmMode, L"", L"", L"", L"", L"", L"", L"" });
    }
    for (const auto& ev : events) {
        sh.rows.push_back({ ev.num, ev.reel, ev.chan, ev.trans, ev.srcIn, ev.srcOut, ev.recIn, ev.recOut, ev.clipName, ev.notes });
    }
    FinalizeSheetCols(sh);
    out.sheets.push_back(std::move(sh));
    out.valid = true;
    return true;
}

} // namespace DetailMediaAndScoreDoc

inline bool ParseCmxEdlDoc(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) { return DetailMediaAndScoreDoc::ParseCmxEdl(raw, out); }

} // namespace Formats
