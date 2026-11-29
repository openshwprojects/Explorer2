#pragma once
// SiebMeyerDrillSie.h — Sieb & Meyer 1000 / 3000 CNC PCB Drill & Mill (.sie) Reader
// Parses Sieb & Meyer `%%1000` / `%%3000` CNC programs, `$` inline/tool comments (`$T1 0.80` or
// `T01C0.80`), metric/inch scaling (`M71`/`M72`/`METRIC`/`INCH`), modal `X<val>Y<val>` drill hits,
// `G00` rapid moves, `G01`/`G02`/`G03` + `M15`/`M16` routed board cutouts (`EdgeCuts`), and `G85` slots.
// NOTE: Included inside `namespace Explorer2`. Do NOT add `#include` directives here.

namespace Formats {

namespace DetailSiebMeyer {

inline bool ParseSieCoordVal(std::string_view tok, double unitToMm, bool isSie3000, float& outMm) {
    if (tok.empty()) return false;
    const bool hasDot = (tok.find('.') != std::string_view::npos);
    double v = 0.0;
    if (!ReaderText::ParseDoubleSv(tok, v) || !std::isfinite(v)) return false;
    if (!hasDot) {
        // Sieb & Meyer 1000/3000 integer coordinates without decimal point:
        // Metric 3.3 (0.001 mm) in %%3000 or 4.2 (0.01 mm) in %%1000; Inch 2.4 (0.0001 in)
        if (unitToMm > 10.0) v *= 1e-4;
        else                 v *= isSie3000 ? 1e-3 : 1e-2;
    }
    outMm = static_cast<float>(v * unitToMm);
    return std::isfinite(outMm);
}

inline bool ExtractSieXY(
    std::string_view s,
    double unitToMm,
    bool isSie3000,
    float& ioX,
    float& ioY,
    bool& outMoved)
{
    outMoved = false;
    size_t i = 0u;
    while (i < s.size()) {
        const char c = static_cast<char>(std::toupper(static_cast<unsigned char>(s[i])));
        if (c == 'X' || c == 'Y') {
            ++i;
            const size_t st = i;
            if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
            while (i < s.size() && (std::isdigit(static_cast<unsigned char>(s[i])) || s[i] == '.')) ++i;
            if (i == st) return false;
            float mm = 0.0f;
            if (!ParseSieCoordVal(s.substr(st, i - st), unitToMm, isSie3000, mm)) return false;
            if (c == 'X') ioX = mm;
            else          ioY = mm;
            outMoved = true;
        } else if (c == ' ' || c == '\t') {
            ++i;
        } else if (c == 'I' || c == 'J' || c == 'F' || c == 'S') {
            // Skip arc center offset / feed / spindle speed word on G01/G02/G03 lines
            ++i;
            if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
            while (i < s.size() && (std::isdigit(static_cast<unsigned char>(s[i])) || s[i] == '.')) ++i;
        } else {
            return false;
        }
    }
    return true;
}

} // namespace DetailSiebMeyer

inline bool ParseSiebMeyerDrillSie(
    const uint8_t* data,
    size_t size,
    ParsedEdaBoard& outBoard)
{
    using namespace DetailSiebMeyer;

    std::string_view sv;
    if (!FormatPrologue::PrepareUtf8TextNoNul(data, size, sv, 12u, (32u << 20))) return false;

    bool sawSieHeader = false;
    bool isSie3000 = true;
    double unitToMm = 1.0; // Sieb & Meyer is native European metric (mm) unless M72/INCH specified
    std::unordered_map<int, float> toolDiamMm;
    int activeTool = 1;
    bool routPlunged = false;
    int gMode = 5; // Drill mode default
    float curX = 0.0f, curY = 0.0f;
    bool sawEndM30 = false;

    outBoard = ParsedEdaBoard{};
    outBoard.kind = EdaDocKind::KiCadPcb;

    size_t pos = 0u;
    std::string_view rawLine;
    while (ReaderText::NextLineSv(sv, pos, rawLine)) {
        std::string_view trimmedRaw = ReaderText::TrimSv(rawLine);
        if (trimmedRaw.empty()) continue;

        // Parse Sieb & Meyer `$T<n> <diam>` tool comment definitions before stripping `$` comments!
        if (trimmedRaw.front() == '$') {
            std::string_view cmt = ReaderText::TrimSv(trimmedRaw.substr(1u));
            if (cmt.size() >= 3u && (cmt[0] == 'T' || cmt[0] == 't') &&
                std::isdigit(static_cast<unsigned char>(cmt[1])))
            {
                size_t p = 1u;
                while (p < cmt.size() && std::isdigit(static_cast<unsigned char>(cmt[p]))) ++p;
                int tn = 0;
                double d = 0.0;
                std::string_view rem = cmt.substr(p), dTok;
                if (ReaderText::ParseIntSv(cmt.substr(1u, p - 1u), tn) && tn >= 1 && tn <= 999 &&
                    ReaderText::NextTokenSv(rem, dTok))
                {
                    if (dTok.front() == 'C' || dTok.front() == 'c' || dTok.front() == '=') dTok.remove_prefix(1u);
                    if (ReaderText::ParseDoubleSv(dTok, d) && d > 0.0) {
                        toolDiamMm[tn] = std::clamp(static_cast<float>(d * unitToMm), 0.1f, 25.0f);
                    }
                }
            }
            continue;
        }

        // Strip trailing `$` or `;` comments
        const size_t dlr = trimmedRaw.find('$');
        if (dlr != std::string_view::npos) trimmedRaw = ReaderText::TrimSv(trimmedRaw.substr(0u, dlr));
        const size_t sc = trimmedRaw.find(';');
        if (sc != std::string_view::npos) trimmedRaw = ReaderText::TrimSv(trimmedRaw.substr(0u, sc));
        if (trimmedRaw.empty()) continue;

        const std::string up = ReaderText::ToUpperAscii(trimmedRaw);
        const std::string_view upSv(up);

        if (upSv.rfind("%%1000", 0) == 0) {
            sawSieHeader = true;
            isSie3000 = false;
            continue;
        }
        if (upSv.rfind("%%3000", 0) == 0) {
            sawSieHeader = true;
            isSie3000 = true;
            continue;
        }
        if (upSv == "%" || upSv == "M48" || upSv == "M95" || upSv == "G90") continue;
        if (upSv == "M71" || upSv.rfind("METRIC", 0) == 0) { unitToMm = 1.0;  continue; }
        if (upSv == "M72" || upSv.rfind("INCH", 0) == 0)   { unitToMm = 25.4; continue; }
        if (upSv == "M30" || upSv == "M00" || upSv == "M02") {
            sawEndM30 = true;
            break;
        }
        if (upSv == "M14" || upSv == "M15") { routPlunged = true;  continue; }
        if (upSv == "M16" || upSv == "M17") { routPlunged = false; continue; }
        if (upSv == "G05") { gMode = 5; routPlunged = false; continue; }

        // Tool select / definition: `T01`, `T1C0.9`, `T02C1.20F200S45`
        if (upSv.front() == 'T' && upSv.size() >= 2u && std::isdigit(static_cast<unsigned char>(upSv[1]))) {
            size_t p = 1u;
            while (p < upSv.size() && std::isdigit(static_cast<unsigned char>(upSv[p]))) ++p;
            int tn = 0;
            if (!ReaderText::ParseIntSv(upSv.substr(1u, p - 1u), tn) || tn < 0 || tn > 999) return false;
            activeTool = tn;
            const size_t cp = upSv.find('C', p);
            if (cp != std::string_view::npos) {
                size_t ce = cp + 1u;
                while (ce < upSv.size() && (std::isdigit(static_cast<unsigned char>(upSv[ce])) || upSv[ce] == '.')) ++ce;
                double dv = 0.0;
                if (!ReaderText::ParseDoubleSv(upSv.substr(cp + 1u, ce - cp - 1u), dv) || !(dv > 0.0)) return false;
                toolDiamMm[tn] = std::clamp(static_cast<float>(dv * unitToMm), 0.1f, 25.0f);
            } else if (toolDiamMm.find(tn) == toolDiamMm.end() && tn > 0) {
                toolDiamMm[tn] = 0.8f;
            }
            continue;
        }

        // Check `X...Y...G85X...Y...` slot
        const float diam = toolDiamMm.count(activeTool) ? toolDiamMm[activeTool] : 0.8f;
        const size_t g85 = upSv.find("G85");
        if (g85 != std::string_view::npos) {
            float x1 = curX, y1 = curY, x2 = curX, y2 = curY;
            bool m1 = false, m2 = false;
            if (!ExtractSieXY(upSv.substr(0u, g85), unitToMm, isSie3000, x1, y1, m1) ||
                !ExtractSieXY(upSv.substr(g85 + 3u), unitToMm, isSie3000, x2, y2, m2) || !m1 || !m2) {
                return false;
            }
            outBoard.traces.push_back({ x1, y1, x2, y2, diam, EdaLayerId::EdgeCuts, activeTool });
            curX = x2; curY = y2;
            continue;
        }

        std::string_view coordSv = upSv;
        if (upSv.rfind("G00", 0) == 0)      { gMode = 0; coordSv = upSv.substr(3u); }
        else if (upSv.rfind("G01", 0) == 0) { gMode = 1; coordSv = upSv.substr(3u); }
        else if (upSv.rfind("G02", 0) == 0) { gMode = 2; coordSv = upSv.substr(3u); }
        else if (upSv.rfind("G03", 0) == 0) { gMode = 3; coordSv = upSv.substr(3u); }

        // Trailing `M15` / `M16` on same block in Sieb & Meyer 3000 (`X10.0Y20.0M15`)
        bool plungeAfterMove = false;
        bool retractAfterMove = false;
        const size_t m15 = coordSv.find("M15");
        if (m15 != std::string_view::npos) {
            plungeAfterMove = true;
            coordSv = coordSv.substr(0u, m15);
        }
        const size_t m16 = coordSv.find("M16");
        if (m16 != std::string_view::npos) {
            retractAfterMove = true;
            coordSv = coordSv.substr(0u, m16);
        }

        coordSv = ReaderText::TrimSv(coordSv);
        if (!coordSv.empty()) {
            const float prevX = curX, prevY = curY;
            bool moved = false;
            if (!ExtractSieXY(coordSv, unitToMm, isSie3000, curX, curY, moved) || !moved) {
                return false;
            }
            if ((gMode == 1 || gMode == 2 || gMode == 3) || (routPlunged && gMode != 5)) {
                if (outBoard.traces.size() < 100000u) {
                    outBoard.traces.push_back({ prevX, prevY, curX, curY, diam, EdaLayerId::EdgeCuts, activeTool });
                }
            } else if (gMode == 5 && !plungeAfterMove) {
                if (outBoard.vias.size() < 100000u) {
                    EdaViaPrim v{};
                    v.x = curX;
                    v.y = curY;
                    v.drill = diam;
                    v.diameter = diam + 0.40f;
                    v.netId = activeTool;
                    outBoard.vias.push_back(v);
                    outBoard.circles.push_back({ curX, curY, diam * 0.5f, 0.12f, false, EdaLayerId::PadsThrough });
                }
            }
        }
        if (plungeAfterMove)  { routPlunged = true;  if (gMode == 5) gMode = 1; }
        if (retractAfterMove) { routPlunged = false; }
    }

    if (!sawSieHeader || (!sawEndM30 && outBoard.vias.size() + outBoard.traces.size() < 2u) ||
        (outBoard.vias.empty() && outBoard.traces.empty()))
    {
        outBoard = ParsedEdaBoard{};
        return false;
    }

    outBoard.netCount = std::max<size_t>(1u, toolDiamMm.size());
    wchar_t titleBuf[200] = {};
    swprintf_s(titleBuf, L"Sieb & Meyer %ls CNC Drill & Mill (.sie — %zu drills, %zu mill segs, %zu tools)",
               isSie3000 ? L"3000" : L"1000",
               outBoard.vias.size(), outBoard.traces.size(), toolDiamMm.size());
    outBoard.formatTitle = titleBuf;
    FinalizeBoardBounds(outBoard);
    outBoard.valid = true;
    return true;
}

} // namespace Formats
