#pragma once
// DelimitedTextCommon.h — Delimited text (CSV, TSV, PSV): decoding, separator detection and rows
// Part of DocFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailCsvTsv {

inline void DecodeDelimitedTextAndSepHint(
    const std::vector<uint8_t>& raw,
    wchar_t defaultDelim,
    std::wstring& text,
    wchar_t& delim,
    bool& delimFromHint)
{
    text.clear();
    if (raw.size() >= 2 && raw[0] == 0xFF && raw[1] == 0xFE) {
        size_t wlen = (raw.size() - 2) / 2;
        text.resize(wlen);
        std::memcpy(text.data(), raw.data() + 2, wlen * 2);
    } else if (raw.size() >= 2 && raw[0] == 0xFE && raw[1] == 0xFF) {
        size_t wlen = (raw.size() - 2) / 2;
        text.resize(wlen);
        for (size_t i = 0; i < wlen; ++i) text[i] = static_cast<wchar_t>((raw[2 + 2 * i] << 8) | raw[3 + 2 * i]);
    } else {
        size_t start = (raw.size() >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF) ? 3 : 0;
        text = PathUtils::Utf8ToWide(std::string_view(reinterpret_cast<const char*>(raw.data() + start), raw.size() - start));
    }

    // Excel writes a "sep=;" first line to name the delimiter
    delim = defaultDelim;
    delimFromHint = false;
    if (text.size() >= 5 && (text.compare(0, 4, L"sep=") == 0 || text.compare(0, 4, L"SEP=") == 0) &&
        text[4] != L'\r' && text[4] != L'\n' &&
        (text.size() == 5 || text[5] == L'\r' || text[5] == L'\n')) {
        delim = text[4];
        delimFromHint = true;
        size_t eol = text.find(L'\n');
        text.erase(0, eol == std::wstring::npos ? text.size() : eol + 1);
    }
}

inline std::wstring FormatDelimitedTitle(wchar_t delim) {
    return (delim == L'\t') ? L"TSV Table (Tab-Separated)"
         : (delim == L';')  ? L"CSV Table (Semicolon ;)"
         : (delim == L',')  ? L"CSV Table (Comma ,)"
         : (delim == L'|')  ? L"CSV Table (Pipe |)"
         : L"CSV Table (Delimiter " + std::wstring(1, delim) + L")";
}

inline bool ParseDelimitedRowsToSheet(
    const std::wstring& text,
    wchar_t delim,
    const wchar_t* sheetName,
    ParsedOfficeDocument& out)
{
    SpreadsheetSheet sheet;
    sheet.name = sheetName;
    std::vector<std::wstring> curRow;
    std::wstring curCell;
    bool inQuotes = false;

    for (size_t i = 0; i < text.size(); ++i) {
        wchar_t c = text[i];
        if (inQuotes) {
            if (c == L'"') {
                if (i + 1 < text.size() && text[i + 1] == L'"') {
                    curCell.push_back(L'"');
                    ++i;
                } else {
                    inQuotes = false;
                }
            } else {
                curCell.push_back(c);
            }
        } else {
            if (c == L'"' && curCell.empty()) {
                inQuotes = true;
            } else if (c == delim) {
                curRow.push_back(std::move(curCell));
                curCell.clear();
            } else if (c == L'\r' || c == L'\n') {
                if (c == L'\r' && i + 1 < text.size() && text[i + 1] == L'\n') ++i;
                curRow.push_back(std::move(curCell));
                curCell.clear();
                if (!curRow.empty() && !(curRow.size() == 1 && curRow[0].empty())) {
                    sheet.maxCols = std::max(sheet.maxCols, curRow.size());
                    sheet.rows.push_back(std::move(curRow));
                }
                curRow.clear();
                if (sheet.rows.size() >= 10000) break;
            } else {
                curCell.push_back(c);
            }
        }
    }
    if (!curCell.empty() || !curRow.empty()) {
        curRow.push_back(std::move(curCell));
        sheet.maxCols = std::max(sheet.maxCols, curRow.size());
        sheet.rows.push_back(std::move(curRow));
    }

    if (sheet.rows.empty()) {
        sheet.rows.push_back({ L"" });
        sheet.maxCols = 1;
    }
    out.sheets.push_back(std::move(sheet));
    out.valid = true;
    return true;
}

} // namespace DetailCsvTsv

} // namespace Formats
