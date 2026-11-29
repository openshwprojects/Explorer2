#pragma once
// JedecPldJed.h — JEDEC JESD3-C PLD/CPLD/GAL Fuse Map (.jed) Reader
// NOTE: Included inside `namespace Explorer2` in src/EdaReaders.cpp. Do NOT add `#include` directives here.

namespace Formats {

inline bool ParseJedecPldJedBoard(const uint8_t* data, size_t size, const std::wstring& ext, ParsedEdaBoard& out) {
    if (ext != L".jed" || !data || size < 6u) return false;
    std::string_view sv(reinterpret_cast<const char*>(data), size);
    // JEDEC files may have ASCII STX (0x02) / ETX (0x03) framing, so reject NUL (0x00) specifically
    if (sv.find('\0') != std::string_view::npos) return false;
    sv = ReaderText::StripUtf8Bom(sv);

    // Optional STX (0x02) start delimiter: JEDEC commands begin after the first '*' (or at start of file if headerless)
    size_t stxPos = sv.find('\x02');
    if (stxPos != std::string_view::npos && stxPos + 1 < sv.size()) {
        sv.remove_prefix(stxPos + 1);
    }
    size_t etxPos = sv.find('\x03');
    if (etxPos != std::string_view::npos) {
        sv = sv.substr(0, etxPos);
    }

    int qfFuses = 0;
    int qpPins = 0;
    char defaultFuse = '1';
    bool securityFuse = false;
    std::string useresSig;
    std::string fuseChecksum;
    std::vector<std::pair<int, std::string>> lRecords;

    // Split JEDEC '*' command records cleanly
    size_t pos = 0;
    while (pos < sv.size() && lRecords.size() < 256) {
        size_t star = sv.find('*', pos);
        if (star == std::string_view::npos) break;
        std::string_view cmd = ReaderText::TrimSv(sv.substr(pos, star - pos));
        pos = star + 1;
        if (cmd.empty()) continue;

        if (cmd.size() >= 3 && (cmd[0] == 'Q' || cmd[0] == 'q') && (cmd[1] == 'F' || cmd[1] == 'f')) {
            ReaderText::ParseIntSv(ReaderText::TrimSv(cmd.substr(2)), qfFuses);
        } else if (cmd.size() >= 3 && (cmd[0] == 'Q' || cmd[0] == 'q') && (cmd[1] == 'P' || cmd[1] == 'p')) {
            ReaderText::ParseIntSv(ReaderText::TrimSv(cmd.substr(2)), qpPins);
        } else if (cmd.size() == 2 && (cmd[0] == 'F' || cmd[0] == 'f') && (cmd[1] == '0' || cmd[1] == '1')) {
            defaultFuse = cmd[1];
        } else if (cmd.size() == 2 && (cmd[0] == 'G' || cmd[0] == 'g') && cmd[1] == '1') {
            securityFuse = true;
        } else if (cmd.size() >= 2 && (cmd[0] == 'U' || cmd[0] == 'u')) {
            // UES electronic signature (UH<hex> or UA<ascii>)
            std::string_view uBody = ReaderText::TrimSv(cmd.substr((cmd[1] == 'H' || cmd[1] == 'h' || cmd[1] == 'A' || cmd[1] == 'a') ? 2 : 1));
            if (!uBody.empty()) useresSig.assign(uBody.data(), std::min<size_t>(uBody.size(), 32u));
        } else if (cmd.size() >= 2 && (cmd[0] == 'C' || cmd[0] == 'c')) {
            std::string_view cHex = ReaderText::TrimSv(cmd.substr(1));
            bool okHex = (cHex.size() == 4);
            for (char ch : cHex) {
                if (!std::isxdigit(static_cast<unsigned char>(ch))) okHex = false;
            }
            if (okHex) fuseChecksum.assign(cHex.data(), cHex.size());
        } else if ((cmd[0] == 'L' || cmd[0] == 'l') && cmd.size() >= 3 && std::isdigit(static_cast<unsigned char>(cmd[1]))) {
            size_t dEnd = 1;
            while (dEnd < cmd.size() && std::isdigit(static_cast<unsigned char>(cmd[dEnd]))) ++dEnd;
            int addr = 0;
            if (!ReaderText::ParseIntSv(cmd.substr(1, dEnd - 1), addr) || addr < 0) continue;
            // Require whitespace between L<addr> and fuse bit stream per JESD3-C
            if (dEnd >= cmd.size() || static_cast<unsigned char>(cmd[dEnd]) > 0x20u) continue;
            std::string bits;
            for (size_t k = dEnd; k < cmd.size() && bits.size() < 128u; ++k) {
                if (cmd[k] == '0' || cmd[k] == '1') bits.push_back(cmd[k]);
            }
            if (!bits.empty()) {
                lRecords.emplace_back(addr, std::move(bits));
            }
        }
    }

    if (lRecords.empty() && qfFuses <= 0) return false;

    std::vector<std::string> fuseRows;
    if (!lRecords.empty()) {
        for (auto& kv : lRecords) {
            // Split long L-records (>64 bits) into 32-bit rows for clean matrix layout
            const std::string& b = kv.second;
            if (b.size() <= 64u) {
                fuseRows.push_back(b);
            } else {
                for (size_t off = 0; off < b.size() && fuseRows.size() < 128u; off += 32u) {
                    fuseRows.push_back(b.substr(off, std::min<size_t>(32u, b.size() - off)));
                }
            }
            if (fuseRows.size() >= 128u) break;
        }
    } else {
        // Default-only JEDEC fuse map (QF<n>* + F0*/F1* without explicit L records)
        const int total = std::clamp(qfFuses, 8, 2048);
        const int rowW  = std::min(32, total);
        for (int off = 0; off < total && fuseRows.size() < 64u; off += rowW) {
            fuseRows.emplace_back(static_cast<size_t>(std::min(rowW, total - off)), defaultFuse);
        }
    }

    if (fuseRows.empty()) return false;

    int cols = 0;
    for (const auto& r : fuseRows) cols = std::max(cols, static_cast<int>(r.size()));
    if (cols <= 0) return false;
    const int rows = static_cast<int>(fuseRows.size());

    out.kind = EdaDocKind::KiCadSch;
    out.formatTitle = L"JEDEC JESD3-C PLD Programmable Fuse Matrix (.jed)";

    const float pitch = 1.4f;
    const float w = cols * pitch;
    const float h = rows * pitch;
    DetailSiliconAndBusEda::AddRectOutline(out, 0.0f, 0.0f, w + 6.0f, h + 6.0f, EdaLayerId::EdgeCuts, 0.35f);

    size_t programmedCount = 0;
    for (int r = 0; r < rows; ++r) {
        const float y = ((rows - 1) * 0.5f - r) * pitch;
        out.traces.push_back({ -w * 0.5f, y, w * 0.5f, y, 0.10f, EdaLayerId::BottomCopper, 1 });
        for (int c = 0; c < static_cast<int>(fuseRows[r].size()); ++c) {
            const float x = (c - (cols - 1) * 0.5f) * pitch;
            if (r == 0) out.traces.push_back({ x, -h * 0.5f, x, h * 0.5f, 0.10f, EdaLayerId::InnerCopper, 1 });
            if (fuseRows[r][c] == '0') {
                out.circles.push_back({ x, y, 0.36f, 0.18f, true, EdaLayerId::TopCopper });
                ++programmedCount;
            }
        }
    }

    std::wstring summary = L"JEDEC";
    if (qfFuses > 0) summary += L" QF=" + std::to_wstring(qfFuses);
    if (qpPins > 0)  summary += L" QP=" + std::to_wstring(qpPins);
    if (!fuseChecksum.empty()) summary += L" C=" + PathUtils::Utf8ToWide(fuseChecksum);
    if (!useresSig.empty())    summary += L" UES=" + PathUtils::Utf8ToWide(useresSig);
    if (securityFuse)          summary += L" [SEC]";
    summary += L" (intact=" + std::to_wstring(programmedCount) + L")";
    out.labels.push_back({ -w * 0.5f, h * 0.5f + 1.8f, 0.95f, EdaLayerId::SchLabel, std::move(summary) });

    FinalizeBoardBounds(out);
    out.valid = true;
    return true;
}

} // namespace Formats
