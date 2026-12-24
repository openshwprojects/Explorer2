#pragma once
#include "../common/SubtitleText.h"
// TimedTextTtml.h — W3C Timed Text (TTML, also DFXP and the profiles built on it: .ttml, .dfxp): the <p>
// elements of the document with their begin / end / dur times. Clock times ("00:01:02.500", "00:01:02:12"
// with frames) and offset times ("12.5s", "1500ms", "90f", "30000t") are read with the frame rate and tick
// rate the document states.

namespace Formats {
namespace DetailTtml {

struct Timing {
    double frameRate = 30.0;
    double tickRate = 0.0;
};

// A TTML time expression in milliseconds
inline bool ParseTimeExpr(std::wstring_view s, const Timing& tm, int64_t& outMs) {
    while (!s.empty() && (s.front() == L' ' || s.front() == L'\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == L' ' || s.back() == L'\t')) s.remove_suffix(1);
    if (s.empty()) return false;

    auto readNumber = [](std::wstring_view t, size_t& i, double& value) {
        const size_t start = i;
        double v = 0.0;
        while (i < t.size() && t[i] >= L'0' && t[i] <= L'9' && i - start < 12) v = v * 10.0 + (t[i++] - L'0');
        if (i == start) return false;
        if (i < t.size() && t[i] == L'.') {
            ++i;
            double scale = 0.1;
            const size_t fracStart = i;
            while (i < t.size() && t[i] >= L'0' && t[i] <= L'9') {
                if (i - fracStart < 9) { v += (t[i] - L'0') * scale; scale *= 0.1; }
                ++i;
            }
        }
        value = v;
        return true;
    };

    if (s.find(L':') != std::wstring_view::npos) {
        // hh:mm:ss, hh:mm:ss.fraction or hh:mm:ss:frames
        double parts[4] = {};
        int count = 0;
        size_t i = 0;
        while (count < 4) {
            if (!readNumber(s, i, parts[count])) return false;
            ++count;
            if (i < s.size() && s[i] == L':') { ++i; continue; }
            break;
        }
        if (i != s.size() || count < 3) return false;
        if (parts[1] >= 60.0 || parts[2] >= 61.0) return false;
        double seconds = parts[0] * 3600.0 + parts[1] * 60.0 + parts[2];
        if (count == 4) seconds += (tm.frameRate > 0.0) ? parts[3] / tm.frameRate : 0.0;
        outMs = static_cast<int64_t>(seconds * 1000.0 + 0.5);
        return true;
    }

    size_t i = 0;
    double value = 0.0;
    if (!readNumber(s, i, value)) return false;
    const std::wstring_view metric = s.substr(i);
    double seconds = 0.0;
    if (metric == L"h") seconds = value * 3600.0;
    else if (metric == L"m") seconds = value * 60.0;
    else if (metric == L"s") seconds = value;
    else if (metric == L"ms") seconds = value / 1000.0;
    else if (metric == L"f") { if (tm.frameRate <= 0.0) return false; seconds = value / tm.frameRate; }
    else if (metric == L"t") { if (tm.tickRate <= 0.0) return false; seconds = value / tm.tickRate; }
    else return false;
    if (seconds > 1.0e7) return false;
    outMs = static_cast<int64_t>(seconds * 1000.0 + 0.5);
    return true;
}

inline double ParsePositiveNumber(const std::wstring& s) {
    double v = 0.0;
    size_t i = 0;
    while (i < s.size() && s[i] >= L'0' && s[i] <= L'9' && i < 12) v = v * 10.0 + (s[i++] - L'0');
    if (i < s.size() && s[i] == L'.') {
        ++i;
        double scale = 0.1;
        while (i < s.size() && s[i] >= L'0' && s[i] <= L'9') { v += (s[i++] - L'0') * scale; scale *= 0.1; }
    }
    return v;
}

} // namespace DetailTtml

inline bool ParseTimedTextTtml(const std::vector<uint8_t>& raw, const std::wstring& extLower, ParsedOfficeDocument& out) {
    namespace ST = SubtitleText;
    if (raw.size() < 8) return false;
    const std::wstring text = ST::DecodeFile(raw);
    const std::wstring_view doc(text);

    DetailTtml::Timing timing;
    std::wstring language, title;
    bool sawRoot = false;
    size_t untimed = 0, multiLine = 0;
    ST::CueTable table(L"Subtitles_TTML");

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
        if (tag.empty() || tag.front() == L'?' || tag.front() == L'!') continue;
        bool closing = false;
        const std::wstring name = ST::TagLocalName(tag, closing);
        if (closing) continue;

        if (!sawRoot) {
            if (name != L"tt") return false; // the root element of every TTML document
            sawRoot = true;
            language = ST::TagAttr(tag, L"lang");
            const std::wstring rate = ST::TagAttr(tag, L"framerate");
            if (!rate.empty()) {
                const double fr = DetailTtml::ParsePositiveNumber(rate);
                if (fr > 0.0 && fr <= 1000.0) timing.frameRate = fr;
            }
            // "1000 1001" turns 30 into 29.97
            const std::wstring mult = ST::TagAttr(tag, L"frameratemultiplier");
            const size_t sp = mult.find(L' ');
            if (sp != std::wstring::npos) {
                const double num = DetailTtml::ParsePositiveNumber(mult.substr(0, sp));
                const double den = DetailTtml::ParsePositiveNumber(mult.substr(sp + 1));
                if (num > 0.0 && den > 0.0) timing.frameRate = timing.frameRate * num / den;
            }
            const std::wstring ticks = ST::TagAttr(tag, L"tickrate");
            if (!ticks.empty()) timing.tickRate = DetailTtml::ParsePositiveNumber(ticks);
            continue;
        }

        const bool selfClosing = !tag.empty() && tag.back() == L'/';
        if (name == L"title" && title.empty() && !selfClosing) {
            const size_t endTitle = doc.find(L"</", pos);
            if (endTitle != std::wstring_view::npos) {
                title = ST::JoinCueLines(ST::MarkupToLines(doc.substr(pos, endTitle - pos)));
            }
            continue;
        }
        if (name != L"p" || selfClosing) continue;

        // The text of the paragraph runs to its closing tag
        size_t scan = pos, endP = std::wstring_view::npos, afterP = doc.size();
        while (scan < doc.size()) {
            const size_t l2 = doc.find(L'<', scan);
            if (l2 == std::wstring_view::npos) break;
            const size_t g2 = doc.find(L'>', l2 + 1);
            if (g2 == std::wstring_view::npos) break;
            bool closing2 = false;
            if (ST::TagLocalName(doc.substr(l2 + 1, g2 - l2 - 1), closing2) == L"p") {
                endP = l2;
                afterP = closing2 ? g2 + 1 : l2; // a <p> that is not closed ends where the next one starts
                break;
            }
            scan = g2 + 1;
        }
        if (endP == std::wstring_view::npos) endP = doc.size();
        const std::vector<std::wstring> cueLines = ST::MarkupToLines(doc.substr(pos, endP - pos));
        pos = afterP;

        const std::wstring begin = ST::TagAttr(tag, L"begin");
        const std::wstring end = ST::TagAttr(tag, L"end");
        const std::wstring dur = ST::TagAttr(tag, L"dur");
        if (begin.empty()) { ++untimed; continue; }
        int64_t startMs = 0, endMs = 0, durMs = 0;
        bool ok = DetailTtml::ParseTimeExpr(begin, timing, startMs);
        if (ok && !end.empty()) ok = DetailTtml::ParseTimeExpr(end, timing, endMs);
        else if (ok && !dur.empty()) { ok = DetailTtml::ParseTimeExpr(dur, timing, durMs); endMs = startMs + durMs; }
        else if (ok) endMs = startMs;
        if (!ok || endMs < startMs) { ++table.skipped; continue; }
        if (cueLines.size() > 1) ++multiLine;
        table.Add(startMs, endMs, ST::JoinCueLines(cueLines));
    }
    if (!sawRoot) return false;

    std::vector<std::vector<std::wstring>> extra;
    if (!title.empty()) extra.push_back({ L"Title", title });
    if (!language.empty()) extra.push_back({ L"Language", language });
    wchar_t rateBuf[32];
    swprintf_s(rateBuf, L"%.3f", timing.frameRate);
    extra.push_back({ L"Frame rate for frame times", rateBuf });
    if (timing.tickRate > 0.0) extra.push_back({ L"Tick rate", std::to_wstring(static_cast<uint64_t>(timing.tickRate)) });
    if (multiLine) extra.push_back({ L"Cues of several lines", std::to_wstring(multiLine) });
    if (untimed) extra.push_back({ L"Paragraphs without a begin time (left out)", std::to_wstring(untimed) });
    return table.Finish(out, extLower == L".dfxp" ? L"DFXP Timed Text Subtitles (.dfxp)" : L"TTML Timed Text Subtitles (.ttml)",
                        L"TTML_Summary", extra);
}

} // namespace Formats
