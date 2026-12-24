#pragma once
// MediaDocTextCommon.h — Durations, HTML to paragraphs, transfer encodings, RFC 2047 headers and XML snippets
// Part of DocFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailMediaAndScoreDoc {

inline std::wstring FormatDurationSec(double sec) {
    if (!(sec >= 0.0) || sec > 3600000.0) return L"00:00";
    int totalMs = static_cast<int>(sec * 1000.0 + 0.5);
    int totalSec = totalMs / 1000;
    int ms = totalMs % 1000;
    int hrs = totalSec / 3600;
    int mins = (totalSec % 3600) / 60;
    int secs = totalSec % 60;
    wchar_t buf[64] = {};
    if (hrs > 0) {
        swprintf_s(buf, L"%d:%02d:%02d", hrs, mins, secs);
    } else if (totalSec == 0 && ms > 0) {
        swprintf_s(buf, L"00:00.%03d", ms);
    } else {
        swprintf_s(buf, L"%02d:%02d", mins, secs);
    }
    return buf;
}

inline std::wstring FormatPts90kHz(uint64_t pts90k) {
    uint64_t totalMs = pts90k / 90ULL;
    uint64_t ms = totalMs % 1000ULL;
    uint64_t totalSec = totalMs / 1000ULL;
    uint64_t s = totalSec % 60ULL;
    uint64_t m = (totalSec / 60ULL) % 60ULL;
    uint64_t h = totalSec / 3600ULL;
    wchar_t buf[64] = {};
    swprintf_s(buf, L"%02llu:%02llu:%02llu.%03llu",
        static_cast<unsigned long long>(h),
        static_cast<unsigned long long>(m),
        static_cast<unsigned long long>(s),
        static_cast<unsigned long long>(ms));
    return buf;
}


inline void ComputeDocCounts(ParsedOfficeDocument& out) { RecountDocText(out); }

inline std::vector<std::wstring> StripHtmlToParagraphs(std::wstring_view html, size_t maxParas = 600) {
    std::vector<std::wstring> paras;
    std::wstring cur;
    cur.reserve(256);

    auto flushCur = [&]() {
        std::wstring clean;
        clean.reserve(cur.size());
        bool prevSp = false;
        for (wchar_t ch : cur) {
            bool sp = (ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n');
            if (sp) {
                if (!prevSp && !clean.empty()) clean.push_back(L' ');
                prevSp = true;
            } else {
                clean.push_back(ch);
                prevSp = false;
            }
        }
        clean = PathUtils::Trim(::Explorer2::XmlTagScan::DecodeEntitiesWide(clean));
        if (!clean.empty() && paras.size() < maxParas) {
            paras.push_back(std::move(clean));
        }
        cur.clear();
    };

    bool skipBlock = false;
    std::wstring skipEndTag;
    for (size_t i = 0; i < html.size() && paras.size() < maxParas; ++i) {
        if (html[i] == L'<') {
            size_t close = html.find(L'>', i + 1);
            if (close == std::wstring_view::npos) break;
            std::wstring tagLower = PathUtils::ToLower(html.substr(i + 1, std::min<size_t>(close - i - 1, 32)));
            size_t sp = tagLower.find_first_of(L" \t\r\n/");
            std::wstring tagName = (sp != std::wstring::npos && sp > 0) ? tagLower.substr(0, sp) : tagLower;
            if (!tagLower.empty() && tagLower[0] == L'/') {
                size_t sp2 = tagLower.find_first_of(L" \t\r\n", 1);
                tagName = (sp2 != std::wstring::npos) ? tagLower.substr(0, sp2) : tagLower;
            }
            if (skipBlock) {
                if (tagName == skipEndTag) skipBlock = false;
                i = close;
                continue;
            }
            if (tagName == L"style" || tagName == L"script" || tagName == L"head") {
                if (tagLower.back() != L'/') {
                    skipBlock = true;
                    skipEndTag = L"/" + tagName;
                }
                i = close;
                continue;
            }
            if (tagName == L"p" || tagName == L"/p" || tagName == L"br" || tagName == L"div" || tagName == L"/div" ||
                tagName == L"li" || tagName == L"tr" || tagName == L"h1" || tagName == L"h2" || tagName == L"h3" ||
                tagName == L"h4" || tagName == L"/h1" || tagName == L"/h2" || tagName == L"/h3" || tagName == L"mbp:pagebreak")
            {
                flushCur();
            }
            i = close;
            continue;
        }
        if (!skipBlock) {
            if (html[i] == L'\n') {
                if (cur.size() > 160) flushCur();
                else cur.push_back(L' ');
            } else {
                cur.push_back(html[i]);
            }
        }
    }
    flushCur();
    return paras;
}

inline std::vector<uint8_t> DecodeBase64Media(std::string_view in) {
    std::vector<uint8_t> out;
    ::Explorer2::Base64::Decode(in, out);
    return out;
}

inline std::string DecodeQuotedPrintable(std::string_view in) { return ContentLines::DecodeQuotedPrintable(in); }

// Bytes in a named charset (MIME / RFC 2047) as text; unknown names are read as UTF-8 (with the ANSI fallback)
inline std::wstring DecodeCharsetText(std::string_view bytes, std::string_view charsetName) {
    std::string cs = PathUtils::ToLowerAscii(PathUtils::TrimAscii(charsetName));
    if (cs.size() >= 2 && (cs.front() == '"' || cs.front() == '\'')) cs = cs.substr(1, cs.size() - 2);
    const unsigned cp = ::Explorer2::XmlTagScan::CodePageForCharset(cs);
    if (cp == 0 || cp == 65001 || cp == 20127 || bytes.empty()) return PathUtils::Utf8ToWide(bytes);
    int wn = MultiByteToWideChar(cp, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    if (wn <= 0) return PathUtils::Utf8ToWide(bytes);
    std::wstring w(static_cast<size_t>(wn), L'\0');
    MultiByteToWideChar(cp, 0, bytes.data(), static_cast<int>(bytes.size()), w.data(), wn);
    return w;
}

inline std::wstring DecodeRfc2047Header(std::string_view rawHdr) {
    std::wstring result;
    size_t pos = 0;
    while (pos < rawHdr.size()) {
        size_t start = rawHdr.find("=?", pos);
        if (start == std::string_view::npos) {
            result += PathUtils::Utf8ToWide(rawHdr.substr(pos));
            break;
        }
        if (start > pos) {
            std::string_view pre = rawHdr.substr(pos, start - pos);
            bool onlyWs = true;
            for (char c : pre) if (c != ' ' && c != '\t' && c != '\r' && c != '\n') { onlyWs = false; break; }
            if (!onlyWs || result.empty()) result += PathUtils::Utf8ToWide(pre);
        }
        size_t q1 = rawHdr.find('?', start + 2);
        size_t q2 = (q1 != std::string_view::npos) ? rawHdr.find('?', q1 + 1) : std::string_view::npos;
        size_t end = (q2 != std::string_view::npos) ? rawHdr.find("?=", q2 + 1) : std::string_view::npos;
        if (end == std::string_view::npos) {
            result += PathUtils::Utf8ToWide(rawHdr.substr(start));
            break;
        }
        std::string charset = PathUtils::ToLowerAscii(rawHdr.substr(start + 2, q1 - (start + 2)));
        char enc = rawHdr[q1 + 1];
        std::string_view payload = rawHdr.substr(q2 + 1, end - (q2 + 1));
        std::string decodedBytes;
        if (enc == 'B' || enc == 'b') {
            auto b = DecodeBase64Media(payload);
            decodedBytes.assign(reinterpret_cast<const char*>(b.data()), b.size());
        } else if (enc == 'Q' || enc == 'q') {
            std::string tmp(payload);
            for (char& c : tmp) if (c == '_') c = ' ';
            decodedBytes = DecodeQuotedPrintable(tmp);
        } else {
            decodedBytes.assign(payload.data(), payload.size());
        }
        result += DecodeCharsetText(decodedBytes, charset);
        pos = end + 2;
    }
    return PathUtils::Trim(result);
}

// Lightweight XML helpers for .mscz, .als, .gp, .fcpxml
inline std::string ExtractXmlAttr(std::string_view tag, std::string_view attrName) {
    std::string_view v;
    return ::Explorer2::XmlTagScan::FindAttr(tag, attrName, v, false) ? std::string(v) : std::string();
}

inline std::wstring ExtractFirstXmlTagText(std::string_view xml, std::string_view tagName, size_t searchFrom = 0) {
    std::string open1 = "<" + std::string(tagName) + ">";
    std::string open2 = "<" + std::string(tagName) + " ";
    std::string closeTag = "</" + std::string(tagName) + ">";
    size_t p1 = xml.find(open1, searchFrom);
    size_t p2 = xml.find(open2, searchFrom);
    size_t p = std::min(p1, p2);
    if (p == std::string_view::npos) return {};
    size_t gt = xml.find('>', p);
    if (gt == std::string_view::npos || (gt > p && xml[gt - 1] == '/')) return {};
    size_t c = xml.find(closeTag, gt + 1);
    if (c == std::string_view::npos) return {};
    return ::Explorer2::XmlTagScan::DecodeEntitiesWide(PathUtils::Trim(PathUtils::Utf8ToWide(xml.substr(gt + 1, c - gt - 1))));
}

} // namespace DetailMediaAndScoreDoc
} // namespace Formats
