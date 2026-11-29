#pragma once
// MicroDvdSub.h — MicroDVD Frame-Based Text Subtitle (.sub) Reader

namespace Formats {
namespace DetailMediaAndScoreDoc {

inline std::wstring FormatMicroDvdSeconds(int64_t frame, double fps) {
    if (fps <= 0.0 || frame < 0) return {};
    const double totalSec = static_cast<double>(frame) / fps;
    const int64_t msTotal = static_cast<int64_t>(std::llround(totalSec * 1000.0));
    const int64_t hh = msTotal / 3600000LL;
    const int64_t mm = (msTotal / 60000LL) % 60LL;
    const int64_t ss = (msTotal / 1000LL) % 60LL;
    const int64_t ms = msTotal % 1000LL;
    wchar_t buf[40] = {};
    swprintf_s(buf, L"%02lld:%02lld:%02lld.%03lld",
               static_cast<long long>(hh), static_cast<long long>(mm),
               static_cast<long long>(ss), static_cast<long long>(ms));
    return buf;
}

inline std::string StripMicroDvdTags(std::string_view src) {
    std::string out;
    out.reserve(src.size());
    size_t i = 0;
    while (i < src.size()) {
        // Strip MicroDVD control tags like {y:i}, {Y:b}, {c:$00FFFF}, {s:24}, {f:Tahoma}, {P:1}, {o:10,20}
        if (src[i] == '{' && i + 3 < src.size() && src[i + 2] == ':') {
            size_t close = src.find('}', i + 3);
            if (close != std::string_view::npos && close - i <= 48) {
                i = close + 1;
                continue;
            }
        }
        if (src[i] == '|') {
            out.push_back(' ');
            ++i;
            continue;
        }
        out.push_back(src[i++]);
    }
    // Trim leading/trailing spaces
    while (!out.empty() && out.back() == ' ') out.pop_back();
    size_t lead = 0;
    while (lead < out.size() && out[lead] == ' ') ++lead;
    if (lead > 0) out.erase(0, lead);
    return out;
}

inline bool ParseMicroDvdSub(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    if (raw.empty()) return false;
    std::string_view sv(reinterpret_cast<const char*>(raw.data()), raw.size());
    if (sv.find('\0') != std::string_view::npos) return false;
    sv = ReaderText::StripUtf8Bom(sv);

    struct RawCue {
        int64_t fStart = 0;
        int64_t fEnd = 0;
        std::string text;
    };
    std::vector<RawCue> cues;
    double detectedFps = 0.0;

    size_t ls = 0;
    while (ls < sv.size() && cues.size() < 8192) {
        size_t le = sv.find('\n', ls);
        if (le == std::string_view::npos) le = sv.size();
        std::string_view ln = sv.substr(ls, le - ls);
        while (!ln.empty() && (ln.back() == '\r' || ln.back() == ' ' || ln.back() == '\t')) ln.remove_suffix(1);
        while (!ln.empty() && (ln.front() == ' ' || ln.front() == '\t')) ln.remove_prefix(1);
        ls = (le < sv.size()) ? (le + 1) : sv.size();
        if (ln.empty()) continue;

        if (ln[0] == '{') {
            size_t b1 = ln.find('}', 1);
            if (b1 != std::string_view::npos && b1 + 1 < ln.size() && ln[b1 + 1] == '{') {
                size_t b2 = ln.find('}', b1 + 2);
                if (b2 != std::string_view::npos) {
                    int64_t f0 = -1, f1 = -1;
                    if (ReaderText::ParseInt64Sv(ln.substr(1, b1 - 1), f0) &&
                        ReaderText::ParseInt64Sv(ln.substr(b1 + 2, b2 - b1 - 2), f1) &&
                        f0 >= 0 && f1 >= f0)
                    {
                        std::string_view body = ReaderText::TrimSv(ln.substr(b2 + 1));
                        // Standard MicroDVD FPS declaration on first cue: {1}{1}23.976 or {0}{0}25.000
                        if (cues.empty() && detectedFps <= 0.0 && f0 <= 1 && f1 <= 1 && !body.empty()) {
                            double fpsCand = 0.0;
                            if (ReaderText::ParseDoubleSv(body, fpsCand) && fpsCand >= 10.0 && fpsCand <= 120.0) {
                                detectedFps = fpsCand;
                                continue;
                            }
                        }
                        std::string cleaned = StripMicroDvdTags(body);
                        cues.push_back({ f0, f1, std::move(cleaned) });
                    }
                }
            }
        }
    }

    if (cues.empty()) return false;

    SpreadsheetSheet sh;
    sh.name = L"Subtitles";
    if (detectedFps > 0.0) {
        sh.rows.push_back({ L"#", L"Start", L"End", L"Dialogue Text", L"Start Time", L"End Time" });
    } else {
        sh.rows.push_back({ L"#", L"Start", L"End", L"Dialogue Text" });
    }

    for (size_t i = 0; i < cues.size(); ++i) {
        const auto& c = cues[i];
        if (detectedFps > 0.0) {
            sh.rows.push_back({
                std::to_wstring(i + 1),
                std::to_wstring(c.fStart),
                std::to_wstring(c.fEnd),
                PathUtils::Utf8ToWide(c.text),
                FormatMicroDvdSeconds(c.fStart, detectedFps),
                FormatMicroDvdSeconds(c.fEnd, detectedFps)
            });
        } else {
            sh.rows.push_back({
                std::to_wstring(i + 1),
                std::to_wstring(c.fStart),
                std::to_wstring(c.fEnd),
                PathUtils::Utf8ToWide(c.text)
            });
        }
    }

    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    if (detectedFps > 0.0) {
        wchar_t fpsBuf[32] = {};
        swprintf_s(fpsBuf, L"%.3f fps", detectedFps);
        out.formatTitle = std::wstring(L"MicroDVD Subtitle (.sub, ") + fpsBuf + L")";
    } else {
        out.formatTitle = L"MicroDVD Subtitle (.sub)";
    }
    FinalizeSheetCols(sh);
    out.sheets.push_back(std::move(sh));
    out.valid = true;
    return true;
}

} // namespace DetailMediaAndScoreDoc

inline bool ParseMicroDvdSubDoc(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    return DetailMediaAndScoreDoc::ParseMicroDvdSub(raw, out);
}

} // namespace Formats
