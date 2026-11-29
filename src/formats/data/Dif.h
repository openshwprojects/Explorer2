#pragma once
// Dif.h — Data Interchange Format (.dif): a header of three-line items (topic / "vector,value" / "string")
// starting with TABLE and ending with DATA, then two-line data values: "-1,0" + BOT / EOD (tuple start, end of
// data), "0,<number>" + V / TRUE / FALSE / NA / ERROR, "1,0" + a quoted string (embedded quotes doubled).
// Every tuple is one row, empty tuples included, so rows keep their positions.

static bool ParseDifSpreadsheet(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    if (raw.empty()) return false;
    std::string_view sv(reinterpret_cast<const char*>(raw.data()), raw.size());
    if (sv.find('\0') != std::string_view::npos) return false;
    sv = ReaderText::StripUtf8Bom(sv);

    size_t pos = 0;
    auto nextLine = [&](std::string_view& ln) {
        if (pos >= sv.size()) return false;
        size_t eol = sv.find('\n', pos);
        if (eol == std::string_view::npos) eol = sv.size();
        ln = sv.substr(pos, eol - pos);
        if (!ln.empty() && ln.back() == '\r') ln.remove_suffix(1);
        pos = (eol < sv.size()) ? (eol + 1) : sv.size();
        return true;
    };
    auto unquote = [](std::string_view s) {
        s = PathUtils::TrimAscii(s);
        std::string v;
        if (s.size() >= 2 && s.front() == '"' && s.back() == '"') {
            s = s.substr(1, s.size() - 2);
            for (size_t i = 0; i < s.size(); ++i) {
                v.push_back(s[i]);
                if (s[i] == '"' && i + 1 < s.size() && s[i + 1] == '"') ++i;
            }
        } else {
            v.assign(s.begin(), s.end());
        }
        return v;
    };

    constexpr size_t kMaxRows = 50000, kMaxCols = 512;

    // Header: TABLE first, items until DATA
    std::string_view topic, nums, str;
    if (!nextLine(topic) || PathUtils::TrimAscii(topic) != "TABLE") return false;
    if (!nextLine(nums) || !nextLine(str)) return false;
    std::string tableTitle = unquote(str);

    std::vector<std::wstring> colLabels;
    bool hasAnyColLabel = false;
    bool sawData = false;
    for (int item = 0; item < 512 && !sawData; ++item) {
        if (!nextLine(topic) || !nextLine(nums) || !nextLine(str)) return false;
        std::string_view tp = PathUtils::TrimAscii(topic);
        if (tp == "DATA") {
            sawData = true;
        } else if (tp == "LABEL") {
            std::string_view nm = PathUtils::TrimAscii(nums);
            size_t comma = nm.find(',');
            int colIdx = 0;
            if (comma != std::string_view::npos && ReaderText::ParseIntSv(nm.substr(0, comma), colIdx) &&
                colIdx >= 1 && static_cast<size_t>(colIdx) <= kMaxCols)
            {
                std::string lbl = unquote(str);
                if (!lbl.empty()) {
                    if (colLabels.size() < static_cast<size_t>(colIdx)) {
                        colLabels.resize(static_cast<size_t>(colIdx));
                    }
                    colLabels[static_cast<size_t>(colIdx) - 1] = PathUtils::Utf8ToWide(lbl);
                    hasAnyColLabel = true;
                }
            }
        }
    }
    if (!sawData) return false;

    SpreadsheetSheet sheet;
    sheet.name = tableTitle.empty() ? L"DIF" : PathUtils::Utf8ToWide(tableTitle);
    if (hasAnyColLabel) {
        sheet.rows.push_back(std::move(colLabels));
    }

    bool inTuple = false, ended = false;
    std::vector<std::wstring> row;
    size_t values = 0;
    size_t dataRows = 0;
    while (!ended && sheet.rows.size() < kMaxRows) {
        std::string_view head, body;
        if (!nextLine(head) || !nextLine(body)) break;
        head = PathUtils::TrimAscii(head);
        size_t comma = head.find(',');
        if (comma == std::string_view::npos) break; // damaged: keep the rows before it
        std::string_view type = head.substr(0, comma), number = PathUtils::TrimAscii(head.substr(comma + 1));
        std::string_view indicator = PathUtils::TrimAscii(body);
        if (type == "-1") {
            if (indicator == "BOT") {
                if (inTuple) {
                    sheet.rows.push_back(std::move(row));
                    ++dataRows;
                }
                row.clear();
                inTuple = true;
            } else if (indicator == "EOD") {
                ended = true;
            }
            continue;
        }
        std::string cell;
        if (type == "0") {
            if (indicator == "V") cell.assign(number.begin(), number.end());
            else if (indicator == "TRUE" || indicator == "FALSE") cell.assign(indicator.begin(), indicator.end());
            else if (indicator == "NA") cell = "#N/A";
            else if (indicator == "ERROR") cell = "#ERROR";
            else cell.assign(number.begin(), number.end());
        } else if (type == "1") {
            cell = unquote(body);
        } else {
            break;
        }
        if (inTuple && row.size() < kMaxCols) row.push_back(PathUtils::Utf8ToWide(cell));
        ++values;
    }
    if (inTuple) {
        sheet.rows.push_back(std::move(row));
        ++dataRows;
    }
    while (!sheet.rows.empty() && sheet.rows.back().empty() && dataRows > 0) {
        sheet.rows.pop_back();
        --dataRows;
    }
    if (values == 0 || dataRows == 0 || sheet.rows.empty()) return false;
    for (const auto& r : sheet.rows) sheet.maxCols = std::max(sheet.maxCols, r.size());

    out.kind = OfficeFileKind::DifSylkTable;
    out.isSpreadsheet = true;
    out.formatTitle = L"DIF Data Interchange Spreadsheet (.dif)";
    out.sheets.push_back(std::move(sheet));
    out.valid = true;
    return true;
}
