#pragma once
// SpreadsheetXmlCommon.h — XML scanning, OOXML parts, Excel number formats and ODF cell text shared by XLSX and ODS
// Part of DocFormatCommon.h, which includes it in order; not included on its own.

namespace DetailExcelOds {

using ::Explorer2::ReaderText::AsciiEqCI;
using ::Explorer2::ReaderText::EndsWithWideCI;
inline std::string_view TrimAsciiSV(std::string_view s) { return ::Explorer2::ReaderText::TrimSv(s); }
inline int HexValChar(wchar_t c) { return ::Explorer2::ReaderText::HexValWide(c); }

// Single-pass XML entity + ECMA-376 ST_Xstring control escape decoder
inline std::wstring DecodeSpreadsheetXml(std::string_view utf8Raw, bool decodeOoxmlXstr = false) {
    if (utf8Raw.empty()) return {};
    const std::wstring w = ::Explorer2::XmlTagScan::DecodeEntitiesWide(PathUtils::Utf8ToWide(utf8Raw));
    std::wstring unent;
    unent.reserve(w.size());

    size_t i = 0;
    while (i < w.size()) {
        // OOXML ST_Xstring: _xHHHH_ stands for a character XML text cannot carry (tab, CR, LF)
        if (decodeOoxmlXstr && w[i] == L'_' && i + 6 < w.size() && (w[i + 1] == L'x' || w[i + 1] == L'X') && w[i + 6] == L'_') {
            int h0 = HexValChar(w[i + 2]), h1 = HexValChar(w[i + 3]), h2 = HexValChar(w[i + 4]), h3 = HexValChar(w[i + 5]);
            if (h0 >= 0 && h1 >= 0 && h2 >= 0 && h3 >= 0) {
                uint32_t cp = static_cast<uint32_t>((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
                if (cp == 0x0009u || cp == 0x000Au || cp == 0x000Du) {
                    unent.push_back(static_cast<wchar_t>(cp));
                    i += 7;
                    continue;
                }
            }
        }
        unent.push_back(w[i++]);
    }

    // Normalize CR/LF and lone CR to LF
    std::wstring norm;
    norm.reserve(unent.size());
    for (size_t k = 0; k < unent.size(); ++k) {
        if (unent[k] == L'\r') {
            norm.push_back(L'\n');
            if (k + 1 < unent.size() && unent[k + 1] == L'\n') ++k;
        } else {
            norm.push_back(unent[k]);
        }
    }
    return norm;
}

inline bool IsTagNameStop(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '>' || c == '/';
}

inline std::string_view StripXmlNsPrefix(std::string_view tagName) {
    size_t colon = tagName.find(':');
    return (colon != std::string_view::npos) ? tagName.substr(colon + 1) : tagName;
}

// Quote-aware scan for closing '>' of an XML tag
inline size_t FindTagCloseGt(std::string_view xml, size_t tagStart) {
    char quote = 0;
    for (size_t i = tagStart + 1; i < xml.size(); ++i) {
        char c = xml[i];
        if (quote != 0) {
            if (c == quote) quote = 0;
        } else {
            if (c == '"' || c == '\'') quote = c;
            else if (c == '>') return i;
        }
    }
    return std::string_view::npos;
}

// Finds next opening tag whose local name (ignoring optional namespace prefix) equals `localName`
inline bool FindXmlElemOpen(
    std::string_view xml,
    std::string_view localName,
    size_t searchFrom,
    size_t& outTagStart,
    size_t& outTagGt,
    bool& outSelfClosing)
{
    size_t pos = searchFrom;
    while (pos < xml.size()) {
        size_t lt = xml.find('<', pos);
        if (lt == std::string_view::npos || lt + 1 >= xml.size()) return false;
        char next = xml[lt + 1];
        if (next == '!') {
            if (lt + 3 < xml.size() && xml[lt + 2] == '-' && xml[lt + 3] == '-') {
                size_t endCmt = xml.find("-->", lt + 4);
                if (endCmt == std::string_view::npos) return false;
                pos = endCmt + 3;
                continue;
            }
            if (lt + 8 < xml.size() && xml.substr(lt + 2, 7) == "[CDATA[") {
                size_t endCd = xml.find("]]>", lt + 9);
                if (endCd == std::string_view::npos) return false;
                pos = endCd + 3;
                continue;
            }
            size_t gt = xml.find('>', lt + 2);
            if (gt == std::string_view::npos) return false;
            pos = gt + 1;
            continue;
        }
        if (next == '?' || next == '/') {
            size_t gt = xml.find('>', lt + 2);
            if (gt == std::string_view::npos) return false;
            pos = gt + 1;
            continue;
        }

        size_t nameEnd = lt + 1;
        while (nameEnd < xml.size() && !IsTagNameStop(xml[nameEnd])) ++nameEnd;
        std::string_view fullName = xml.substr(lt + 1, nameEnd - (lt + 1));
        size_t gt = FindTagCloseGt(xml, lt);
        if (gt == std::string_view::npos) return false;

        if (StripXmlNsPrefix(fullName) == localName) {
            outTagStart = lt;
            outTagGt = gt;
            size_t prev = gt;
            while (prev > lt + 1 && (xml[prev - 1] == ' ' || xml[prev - 1] == '\t' || xml[prev - 1] == '\r' || xml[prev - 1] == '\n')) {
                --prev;
            }
            outSelfClosing = (prev > lt + 1 && xml[prev - 1] == '/');
            return true;
        }
        pos = gt + 1;
    }
    return false;
}

// Depth-aware close tag finder matching `</localName>` or `</prefix:localName>`
inline bool FindXmlElemClose(
    std::string_view xml,
    std::string_view localName,
    size_t afterOpenGt,
    size_t& outBodyEnd,
    size_t& outAfterCloseGt)
{
    int depth = 1;
    size_t pos = afterOpenGt;
    while (pos < xml.size()) {
        size_t lt = xml.find('<', pos);
        if (lt == std::string_view::npos || lt + 1 >= xml.size()) return false;
        char next = xml[lt + 1];
        if (next == '!') {
            if (lt + 3 < xml.size() && xml[lt + 2] == '-' && xml[lt + 3] == '-') {
                size_t endCmt = xml.find("-->", lt + 4);
                if (endCmt == std::string_view::npos) return false;
                pos = endCmt + 3;
                continue;
            }
            if (lt + 8 < xml.size() && xml.substr(lt + 2, 7) == "[CDATA[") {
                size_t endCd = xml.find("]]>", lt + 9);
                if (endCd == std::string_view::npos) return false;
                pos = endCd + 3;
                continue;
            }
            size_t gt = xml.find('>', lt + 2);
            if (gt == std::string_view::npos) return false;
            pos = gt + 1;
            continue;
        }
        if (next == '?') {
            size_t gt = xml.find('>', lt + 2);
            if (gt == std::string_view::npos) return false;
            pos = gt + 1;
            continue;
        }
        if (next == '/') {
            size_t nameEnd = lt + 2;
            while (nameEnd < xml.size() && !IsTagNameStop(xml[nameEnd])) ++nameEnd;
            std::string_view fullName = xml.substr(lt + 2, nameEnd - (lt + 2));
            size_t gt = xml.find('>', nameEnd);
            if (gt == std::string_view::npos) return false;
            if (StripXmlNsPrefix(fullName) == localName) {
                --depth;
                if (depth == 0) {
                    outBodyEnd = lt;
                    outAfterCloseGt = gt + 1;
                    return true;
                }
            }
            pos = gt + 1;
            continue;
        }

        size_t nameEnd = lt + 1;
        while (nameEnd < xml.size() && !IsTagNameStop(xml[nameEnd])) ++nameEnd;
        std::string_view fullName = xml.substr(lt + 1, nameEnd - (lt + 1));
        size_t gt = FindTagCloseGt(xml, lt);
        if (gt == std::string_view::npos) return false;
        if (StripXmlNsPrefix(fullName) == localName) {
            size_t prev = gt;
            while (prev > lt + 1 && (xml[prev - 1] == ' ' || xml[prev - 1] == '\t' || xml[prev - 1] == '\r' || xml[prev - 1] == '\n')) {
                --prev;
            }
            bool selfClose = (prev > lt + 1 && xml[prev - 1] == '/');
            if (!selfClose) ++depth;
        }
        pos = gt + 1;
    }
    return false;
}

// Tokenized XML attribute lookup (never matches substrings of other attributes!)
inline bool GetXmlAttr(std::string_view openTag, std::string_view attrName, std::string_view& outVal, bool allowAnyNsForLocal = false) {
    return ::Explorer2::XmlTagScan::FindAttr(openTag, attrName, outVal, allowAnyNsForLocal);
}

inline int64_t ParseIntSV(std::string_view s, int64_t defVal = 0) {
    s = TrimAsciiSV(s);
    if (s.empty()) return defVal;
    bool neg = false;
    size_t i = 0;
    if (s[0] == '-' || s[0] == '+') {
        neg = (s[0] == '-');
        i = 1;
    }
    if (i >= s.size() || s[i] < '0' || s[i] > '9') return defVal;
    int64_t val = 0;
    for (; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i) {
        if (val <= 900000000000000000LL) {
            val = val * 10 + static_cast<int64_t>(s[i] - '0');
        }
    }
    return neg ? -val : val;
}

inline std::wstring NormalizeOoxmlTarget(std::string_view rawTarget, std::string_view baseDir = "xl") {
    std::string norm;
    norm.reserve(rawTarget.size() + baseDir.size() + 2);
    for (char c : rawTarget) norm.push_back(c == '\\' ? '/' : c);
    while (!norm.empty() && norm.front() == ' ') norm.erase(norm.begin());

    std::string combined;
    if (!norm.empty() && norm.front() == '/') {
        combined = norm.substr(1);
    } else if (norm.rfind("xl/", 0) == 0 || baseDir.empty()) {
        combined = norm;
    } else {
        combined = std::string(baseDir) + "/" + norm;
    }

    // Collapse '.' and '..' path segments
    std::vector<std::string_view> segs;
    size_t p = 0;
    while (p <= combined.size()) {
        size_t sl = combined.find('/', p);
        if (sl == std::string::npos) sl = combined.size();
        std::string_view seg(combined.data() + p, sl - p);
        if (!seg.empty() && seg != ".") {
            if (seg == "..") {
                if (!segs.empty()) segs.pop_back();
            } else {
                segs.push_back(seg);
            }
        }
        p = sl + 1;
    }

    std::string clean;
    for (size_t i = 0; i < segs.size(); ++i) {
        if (i > 0) clean.push_back('/');
        clean.append(segs[i].data(), segs[i].size());
    }
    return PathUtils::Utf8ToWide(clean);
}

inline bool ExtractZipEntryFlex(
    const std::wstring& fullPath,
    const std::vector<ZipDeflate::ArchiveItemMeta>& zipEntries,
    const std::wstring& entryPath,
    std::vector<uint8_t>& outBytes)
{
    outBytes.clear();
    if (ZipDeflate::ExtractZipFileByName(fullPath, entryPath, outBytes) && !outBytes.empty()) {
        return true;
    }
    auto getMetaPath = [](const auto& item) -> std::wstring {
        using Item = std::decay_t<decltype(item)>;
        if constexpr (MemberDetect::HasRelativePath<Item>::value) {
            if constexpr (std::is_constructible_v<std::wstring_view, decltype((item.relativePath))>) return std::wstring(std::wstring_view(item.relativePath));
            else return PathUtils::Utf8ToWide(item.relativePath);
        } else if constexpr (MemberDetect::HasName<Item>::value) {
            if constexpr (std::is_constructible_v<std::wstring_view, decltype((item.name))>) return std::wstring(std::wstring_view(item.name));
            else return PathUtils::Utf8ToWide(item.name);
        } else if constexpr (MemberDetect::HasPath<Item>::value) {
            if constexpr (std::is_constructible_v<std::wstring_view, decltype((item.path))>) return std::wstring(std::wstring_view(item.path));
            else return PathUtils::Utf8ToWide(item.path);
        } else {
            return {};
        }
    };
    auto normPathCI = [](std::wstring_view sv) {
        std::wstring r;
        r.reserve(sv.size());
        for (wchar_t ch : sv) {
            if (ch == L'\\') ch = L'/';
            if (r.empty() && ch == L'/') continue;
            if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch + (L'a' - L'A'));
            r.push_back(ch);
        }
        return r;
    };
    const std::wstring want = normPathCI(entryPath);
    for (const auto& ze : zipEntries) {
        std::wstring cand = getMetaPath(ze);
        if (!cand.empty() && normPathCI(cand) == want) {
            if (ZipDeflate::ExtractZipFileByName(fullPath, cand, outBytes) && !outBytes.empty()) {
                return true;
            }
        }
    }
    return false;
}

// Extracts concatenated <t> text runs inside <si> or <is>, strictly skipping <rPh>...</rPh> phonetic furigana blocks!
inline std::wstring ExtractOoxmlStringItemText(std::string_view blk) {
    std::wstring combined;
    size_t pos = 0;
    while (pos < blk.size()) {
        size_t lt = blk.find('<', pos);
        if (lt == std::string_view::npos || lt + 1 >= blk.size()) break;
        char next = blk[lt + 1];
        if (next == '!' || next == '?' || next == '/') {
            if (next == '!' && lt + 8 < blk.size() && blk.substr(lt + 2, 7) == "[CDATA[") {
                size_t endCd = blk.find("]]>", lt + 9);
                if (endCd == std::string_view::npos) break;
                pos = endCd + 3;
                continue;
            }
            size_t gt = blk.find('>', lt + 1);
            if (gt == std::string_view::npos) break;
            pos = gt + 1;
            continue;
        }

        size_t nameEnd = lt + 1;
        while (nameEnd < blk.size() && !IsTagNameStop(blk[nameEnd])) ++nameEnd;
        std::string_view local = StripXmlNsPrefix(blk.substr(lt + 1, nameEnd - (lt + 1)));
        size_t gt = FindTagCloseGt(blk, lt);
        if (gt == std::string_view::npos) break;

        size_t prev = gt;
        while (prev > lt + 1 && (blk[prev - 1] == ' ' || blk[prev - 1] == '\t' || blk[prev - 1] == '\r' || blk[prev - 1] == '\n')) --prev;
        bool selfClose = (prev > lt + 1 && blk[prev - 1] == '/');

        if (local == "rPh") {
            if (selfClose) {
                pos = gt + 1;
            } else {
                size_t bodyEnd = 0, afterClose = 0;
                if (!FindXmlElemClose(blk, "rPh", gt + 1, bodyEnd, afterClose)) break;
                pos = afterClose;
            }
            continue;
        }
        if (local == "t") {
            if (selfClose) {
                pos = gt + 1;
            } else {
                size_t bodyEnd = 0, afterClose = 0;
                if (!FindXmlElemClose(blk, "t", gt + 1, bodyEnd, afterClose)) break;
                combined += DecodeSpreadsheetXml(blk.substr(gt + 1, bodyEnd - (gt + 1)), true);
                pos = afterClose;
            }
            continue;
        }
        pos = gt + 1;
    }
    return combined;
}

enum class ExcelNumFmtKind {
    General,
    Date,
    Time,
    DateTime,
    Percent
};

struct ExcelStyleFmt {
    ExcelNumFmtKind kind = ExcelNumFmtKind::General;
    int percentDecimals = 2;
};

inline ExcelStyleFmt ClassifyExcelNumberFormat(uint32_t numFmtId, std::string_view rawFormatCode, bool hasCustomCode) {
    if (hasCustomCode && !rawFormatCode.empty()) {
        std::wstring decW = DecodeSpreadsheetXml(rawFormatCode, false);
        std::string code;
        code.reserve(decW.size());
        for (wchar_t ch : decW) {
            code.push_back((ch >= 0 && ch <= 127) ? static_cast<char>(ch) : ' ');
        }

        // Inspect first format section (positive numbers) up to unquoted ';'
        bool hasDateTok = false;
        bool hasTimeTok = false;
        bool hasMonthOrMin = false;
        bool hasPercent = false;
        bool hasNumPlaceholder = false;
        bool seenDecimalPt = false;
        int pctDecs = 0;

        for (size_t i = 0; i < code.size(); ++i) {
            char c = code[i];
            if (c == ';') break;
            if (c == '"') {
                ++i;
                while (i < code.size() && code[i] != '"') ++i;
                continue;
            }
            if (c == '\\' || c == '_' || c == '*') {
                if (i + 1 < code.size()) ++i;
                continue;
            }
            if (c == '[') {
                size_t closeB = code.find(']', i + 1);
                if (closeB == std::string::npos) break;
                std::string_view brk(code.data() + i + 1, closeB - (i + 1));
                brk = TrimAsciiSV(brk);
                if (!brk.empty()) {
                    bool allElapsedTime = true;
                    char firstLower = static_cast<char>(brk[0] | 0x20);
                    if (firstLower != 'h' && firstLower != 'm' && firstLower != 's') allElapsedTime = false;
                    for (char bc : brk) {
                        if ((bc | 0x20) != firstLower) { allElapsedTime = false; break; }
                    }
                    if (allElapsedTime) hasTimeTok = true;
                }
                i = closeB;
                continue;
            }

            char lc = (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
            if (lc == 'y' || lc == 'd') {
                hasDateTok = true;
            } else if (lc == 'h') {
                hasTimeTok = true;
            } else if (lc == 's') {
                hasTimeTok = true;
                // Skip optional fractional-second ".000" immediately after 's' so it isn't mistaken for numeric placeholder
                size_t k = i + 1;
                while (k < code.size() && (code[k] == 's' || code[k] == 'S')) ++k;
                if (k < code.size() && code[k] == '.') {
                    ++k;
                    while (k < code.size() && code[k] == '0') ++k;
                    i = k - 1;
                }
            } else if (lc == 'm') {
                hasMonthOrMin = true;
            } else if (c == '%') {
                hasPercent = true;
            } else if (c == '.') {
                seenDecimalPt = true;
            } else if (c == '#' || c == '0' || c == '?') {
                hasNumPlaceholder = true;
                if (seenDecimalPt) ++pctDecs;
            }
        }

        if (!hasNumPlaceholder && (hasDateTok || hasTimeTok || hasMonthOrMin)) {
            if (hasDateTok && hasTimeTok) return { ExcelNumFmtKind::DateTime, 0 };
            if (hasTimeTok) return { ExcelNumFmtKind::Time, 0 };
            return { ExcelNumFmtKind::Date, 0 };
        }
        if (hasPercent) {
            int decs = seenDecimalPt ? (pctDecs > 6 ? 6 : pctDecs) : 0;
            return { ExcelNumFmtKind::Percent, decs };
        }
    }

    if (numFmtId == 9u) return { ExcelNumFmtKind::Percent, 0 };
    if (numFmtId == 10u) return { ExcelNumFmtKind::Percent, 2 };
    if ((numFmtId >= 14u && numFmtId <= 17u) ||
        (numFmtId >= 27u && numFmtId <= 36u) ||
        (numFmtId >= 50u && numFmtId <= 58u))
    {
        return { ExcelNumFmtKind::Date, 0 };
    }
    if ((numFmtId >= 18u && numFmtId <= 21u) ||
        (numFmtId >= 45u && numFmtId <= 47u))
    {
        return { ExcelNumFmtKind::Time, 0 };
    }
    if (numFmtId == 22u) return { ExcelNumFmtKind::DateTime, 0 };
    return { ExcelNumFmtKind::General, 0 };
}

using ::Explorer2::ReaderText::CivilFromDays1970;

// A number as its format shows it: a percentage, a date, a time (shared by .xlsx, .xlsb and .xls). False for a
// general number, and for a date outside the calendar: the caller writes those its own way.
inline bool FormatExcelStyledNumber(double val, const ExcelStyleFmt& fmt, bool is1904DateSystem, std::wstring& out) {
    if (fmt.kind == ExcelNumFmtKind::Percent) {
        double pct = val * 100.0;
        wchar_t buf[64] = {};
        swprintf_s(buf, L"%.*f%%", fmt.percentDecimals, pct);
        out = buf;
        return true;
    }

    if (fmt.kind == ExcelNumFmtKind::Date ||
        fmt.kind == ExcelNumFmtKind::Time ||
        fmt.kind == ExcelNumFmtKind::DateTime)
    {
        if (val > -700000.0 && val < 3000000.0) {
            int64_t wholeDays = static_cast<int64_t>(val);
            if (val < 0.0 && static_cast<double>(wholeDays) != val) {
                --wholeDays;
            }
            double frac = val - static_cast<double>(wholeDays);
            if (frac < 0.0) frac = 0.0;
            int64_t secOfDay = static_cast<int64_t>(frac * 86400.0 + 0.5);
            if (secOfDay >= 86400LL) {
                secOfDay -= 86400LL;
                ++wholeDays;
            }
            int hh = static_cast<int>(secOfDay / 3600LL);
            int mm = static_cast<int>((secOfDay % 3600LL) / 60LL);
            int ss = static_cast<int>(secOfDay % 60LL);

            if (fmt.kind == ExcelNumFmtKind::Time) {
                wchar_t tbuf[32] = {};
                swprintf_s(tbuf, L"%02d:%02d:%02d", hh, mm, ss);
                out = tbuf;
                return true;
            }

            int yr = 1900, mo = 1, dy = 1;
            if (!is1904DateSystem) {
                if (wholeDays == 60LL) {
                    // Lotus 1-2-3 non-existent 1900-02-29 compatibility date
                    yr = 1900; mo = 2; dy = 29;
                } else {
                    int64_t daysFrom1970 = (wholeDays > 60LL) ? (wholeDays - 25569LL) : (wholeDays - 25568LL);
                    CivilFromDays1970(daysFrom1970, yr, mo, dy);
                }
            } else {
                // 1904 Date System: serial 0 == 1904-01-01 (24107 days before 1970-01-01)
                CivilFromDays1970(wholeDays - 24107LL, yr, mo, dy);
            }

            wchar_t dbuf[64] = {};
            if (fmt.kind == ExcelNumFmtKind::Date && secOfDay == 0LL) {
                swprintf_s(dbuf, L"%04d-%02d-%02d", yr, mo, dy);
            } else if (ss == 0) {
                swprintf_s(dbuf, L"%04d-%02d-%02d %02d:%02d", yr, mo, dy, hh, mm);
            } else {
                swprintf_s(dbuf, L"%04d-%02d-%02d %02d:%02d:%02d", yr, mo, dy, hh, mm, ss);
            }
            out = dbuf;
            return true;
        }
    }
    return false;
}

inline std::wstring FormatExcelNumericCell(
    std::string_view rawV,
    const ExcelStyleFmt& fmt,
    bool is1904DateSystem)
{
    std::string_view trimmed = TrimAsciiSV(rawV);
    if (trimmed.empty()) return {};

    std::string numStr(trimmed);
    char* endPtr = nullptr;
    double val = std::strtod(numStr.c_str(), &endPtr);
    if (endPtr == numStr.c_str()) {
        return DecodeSpreadsheetXml(trimmed, false);
    }

    std::wstring styled;
    if (FormatExcelStyledNumber(val, fmt, is1904DateSystem, styled)) return styled;

    // General numeric: clean IEEE-754 representation artifacts like 12.300000000000001 while preserving exact integers
    bool hasDotOrExp = (trimmed.find('.') != std::string_view::npos ||
                        trimmed.find('e') != std::string_view::npos ||
                        trimmed.find('E') != std::string_view::npos);
    if (hasDotOrExp && trimmed.size() >= 15) {
        wchar_t gbuf[64] = {};
        swprintf_s(gbuf, L"%.14g", val);
        return gbuf;
    }
    return DecodeSpreadsheetXml(trimmed, false);
}

// Extracts rich text inside an ODF <table:table-cell>, preserving <text:s text:c="N"/>, <text:tab/>, <text:line-break/>,
// joining multiple <text:p> / <text:h> elements with '\n', and skipping <office:annotation> comments.
inline void AppendOdfParagraphInline(std::string_view inner, std::wstring& outParagraph) {
    size_t pos = 0;
    while (pos < inner.size()) {
        size_t lt = inner.find('<', pos);
        if (lt == std::string_view::npos) {
            outParagraph += DecodeSpreadsheetXml(inner.substr(pos), false);
            break;
        }
        if (lt > pos) {
            outParagraph += DecodeSpreadsheetXml(inner.substr(pos, lt - pos), false);
        }
        if (lt + 1 >= inner.size()) break;

        char next = inner[lt + 1];
        if (next == '!') {
            if (lt + 3 < inner.size() && inner[lt + 2] == '-' && inner[lt + 3] == '-') {
                size_t endCmt = inner.find("-->", lt + 4);
                if (endCmt == std::string_view::npos) break;
                pos = endCmt + 3;
                continue;
            }
            if (lt + 8 < inner.size() && inner.substr(lt + 2, 7) == "[CDATA[") {
                size_t endCd = inner.find("]]>", lt + 9);
                if (endCd == std::string_view::npos) break;
                outParagraph += PathUtils::Utf8ToWide(inner.substr(lt + 9, endCd - (lt + 9)));
                pos = endCd + 3;
                continue;
            }
        }
        size_t gt = FindTagCloseGt(inner, lt);
        if (gt == std::string_view::npos) break;

        if (next != '/' && next != '?' && next != '!') {
            size_t nameEnd = lt + 1;
            while (nameEnd < gt && !IsTagNameStop(inner[nameEnd])) ++nameEnd;
            std::string_view local = StripXmlNsPrefix(inner.substr(lt + 1, nameEnd - (lt + 1)));
            std::string_view openTag = inner.substr(lt, gt - lt + 1);

            if (local == "s") {
                std::string_view cntSv;
                int64_t count = 1;
                if (GetXmlAttr(openTag, "text:c", cntSv, true)) {
                    count = ParseIntSV(cntSv, 1);
                    if (count < 1) count = 1;
                    if (count > 256) count = 256;
                }
                outParagraph.append(static_cast<size_t>(count), L' ');
            } else if (local == "tab") {
                outParagraph.push_back(L'\t');
            } else if (local == "line-break") {
                outParagraph.push_back(L'\n');
            } else if (local == "annotation") {
                size_t prev = gt;
                while (prev > lt + 1 && (inner[prev - 1] == ' ' || inner[prev - 1] == '\t' || inner[prev - 1] == '\r' || inner[prev - 1] == '\n')) --prev;
                bool selfClose = (prev > lt + 1 && inner[prev - 1] == '/');
                if (!selfClose) {
                    size_t annEnd = 0, annAfter = 0;
                    if (FindXmlElemClose(inner, "annotation", gt + 1, annEnd, annAfter)) {
                        pos = annAfter;
                        continue;
                    }
                }
            }
        }
        pos = gt + 1;
    }
}

inline std::wstring ExtractOdfCellText(std::string_view cTag, std::string_view cBody) {
    std::wstring cellText;
    bool hasParagraph = false;

    size_t pos = 0;
    while (pos < cBody.size()) {
        size_t lt = cBody.find('<', pos);
        if (lt == std::string_view::npos || lt + 1 >= cBody.size()) break;
        char next = cBody[lt + 1];
        if (next == '!' || next == '?' || next == '/') {
            if (next == '!' && lt + 3 < cBody.size() && cBody[lt + 2] == '-' && cBody[lt + 3] == '-') {
                size_t endCmt = cBody.find("-->", lt + 4);
                if (endCmt == std::string_view::npos) break;
                pos = endCmt + 3;
                continue;
            }
            size_t gt = cBody.find('>', lt + 1);
            if (gt == std::string_view::npos) break;
            pos = gt + 1;
            continue;
        }

        size_t nameEnd = lt + 1;
        while (nameEnd < cBody.size() && !IsTagNameStop(cBody[nameEnd])) ++nameEnd;
        std::string_view local = StripXmlNsPrefix(cBody.substr(lt + 1, nameEnd - (lt + 1)));
        size_t gt = FindTagCloseGt(cBody, lt);
        if (gt == std::string_view::npos) break;

        size_t prev = gt;
        while (prev > lt + 1 && (cBody[prev - 1] == ' ' || cBody[prev - 1] == '\t' || cBody[prev - 1] == '\r' || cBody[prev - 1] == '\n')) --prev;
        bool selfClose = (prev > lt + 1 && cBody[prev - 1] == '/');

        if (local == "annotation") {
            if (selfClose) {
                pos = gt + 1;
            } else {
                size_t bodyEnd = 0, afterClose = 0;
                if (!FindXmlElemClose(cBody, "annotation", gt + 1, bodyEnd, afterClose)) break;
                pos = afterClose;
            }
            continue;
        }

        if (local == "p" || local == "h") {
            std::wstring para;
            if (selfClose) {
                pos = gt + 1;
            } else {
                size_t bodyEnd = 0, afterClose = 0;
                if (!FindXmlElemClose(cBody, local, gt + 1, bodyEnd, afterClose)) break;
                AppendOdfParagraphInline(cBody.substr(gt + 1, bodyEnd - (gt + 1)), para);
                pos = afterClose;
            }
            if (hasParagraph) {
                cellText.push_back(L'\n');
            }
            cellText += para;
            hasParagraph = true;
            continue;
        }
        pos = gt + 1;
    }

    if (!cellText.empty()) {
        return cellText;
    }

    // Attribute fallbacks when <text:p> / <text:h> is absent or empty
    std::string_view attrSv;
    if (GetXmlAttr(cTag, "office:string-value", attrSv, true) && !attrSv.empty()) {
        return DecodeSpreadsheetXml(attrSv, false);
    }
    if (GetXmlAttr(cTag, "office:date-value", attrSv, true) && !attrSv.empty()) {
        return DecodeSpreadsheetXml(attrSv, false);
    }
    if (GetXmlAttr(cTag, "office:boolean-value", attrSv, true) && !attrSv.empty()) {
        std::string_view b = TrimAsciiSV(attrSv);
        if (AsciiEqCI(b, "true") || b == "1") return L"TRUE";
        if (AsciiEqCI(b, "false") || b == "0") return L"FALSE";
        return DecodeSpreadsheetXml(b, false);
    }
    if (GetXmlAttr(cTag, "office:value", attrSv, true) && !attrSv.empty()) {
        std::string_view vtSv;
        if (GetXmlAttr(cTag, "office:value-type", vtSv, true) && AsciiEqCI(TrimAsciiSV(vtSv), "percentage")) {
            return FormatExcelNumericCell(attrSv, { ExcelNumFmtKind::Percent, 2 }, false);
        }
        return FormatExcelNumericCell(attrSv, { ExcelNumFmtKind::General, 0 }, false);
    }
    return {};
}

} // namespace DetailExcelOds
