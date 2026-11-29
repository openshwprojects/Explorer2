#pragma once
// KeysightAdsMdifRf.h — Keysight / Agilent ADS Measurement Data Interchange Format (.mdif) Reader
// Parses `VAR <name> = <val>` multi-dimensional parameter sweeps, `BEGIN ACDATA` / `BEGIN NDATA` /
// `BEGIN TIMEDATA` / `BEGIN GDATA` ... `END` blocks, `# [HZ|KHZ|MHZ|GHZ] [S|Y|Z] [RI|MA|DB] [R <z0>]`
// RF option lines, and `% <col1> <col2>(complex|real) ...` typed schema definitions, rendering dB RF
// S-parameter curves or transient/swept traces via `RenderSpiceWaveformsToBoard`.
// NOTE: Included inside `namespace Explorer2`. Do NOT add `#include` directives here.

namespace Formats {

namespace DetailAdsMdif {

struct MdifColSpec {
    std::string name;
    bool isComplex = false;
};

inline double PairToDb(double a, double b, int fmtMode) {
    // fmtMode: 0 = DB (dB / deg), 1 = MA (mag / deg), 2 = RI (real / imag)
    if (fmtMode == 0) return a;
    const double mag = (fmtMode == 2) ? std::hypot(a, b) : std::fabs(a);
    return 20.0 * std::log10(std::max(1e-15, mag));
}

inline bool ParseMdifFormatLine(std::string_view afterPct, std::vector<MdifColSpec>& outCols) {
    outCols.clear();
    size_t i = 0u;
    while (i < afterPct.size()) {
        while (i < afterPct.size() && static_cast<unsigned char>(afterPct[i]) <= 0x20u) ++i;
        if (i >= afterPct.size()) break;
        const size_t st = i;
        int parenDepth = 0;
        int brackDepth = 0;
        while (i < afterPct.size()) {
            const char c = afterPct[i];
            if (c == '(') ++parenDepth;
            else if (c == ')' && parenDepth > 0) --parenDepth;
            else if (c == '[') ++brackDepth;
            else if (c == ']' && brackDepth > 0) --brackDepth;
            else if (parenDepth == 0 && brackDepth == 0 && static_cast<unsigned char>(c) <= 0x20u) break;
            ++i;
        }
        std::string_view rawCol = afterPct.substr(st, i - st);
        if (rawCol.empty()) continue;

        MdifColSpec cs;
        const size_t lp = rawCol.rfind('(');
        if (lp != std::string_view::npos && rawCol.back() == ')' && lp > 0u) {
            std::string_view typeSpec = rawCol.substr(lp + 1u, rawCol.size() - lp - 2u);
            cs.name = std::string(rawCol.substr(0u, lp));
            cs.isComplex = ContainsTextCI(typeSpec, "complex") || typeSpec == "2" || typeSpec == "c";
        } else {
            cs.name = std::string(rawCol);
            // In ADS `ACDATA`, `S[i,j]` / `S11` / `Y[i,j]` / `Z[i,j]` columns without `(real)` default to complex pairs!
            const std::string up = ReaderText::ToUpperAscii(cs.name);
            cs.isComplex = (up.rfind("S[", 0) == 0 || up.rfind("Y[", 0) == 0 || up.rfind("Z[", 0) == 0 ||
                            (up.size() == 3u && (up[0] == 'S' || up[0] == 'Y' || up[0] == 'Z') &&
                             std::isdigit(static_cast<unsigned char>(up[1])) &&
                             std::isdigit(static_cast<unsigned char>(up[2]))));
        }
        outCols.push_back(std::move(cs));
    }
    return !outCols.empty();
}

} // namespace DetailAdsMdif

inline bool ParseKeysightAdsMdifRf(
    const uint8_t* data,
    size_t size,
    ParsedEdaBoard& outBoard)
{
    using namespace DetailAdsMdif;

    std::string_view sv;
    if (!FormatPrologue::PrepareUtf8TextNoNul(data, size, sv, 20u, (64u << 20))) return false;

    if (!ContainsTextCI(sv, "BEGIN")) return false;

    bool inDataBlock = false;
    bool isAcBlock = false;
    bool sawBeginEnd = false;
    std::string blockName;
    double freqScale = 1.0;
    int fmtMode = 2; // ADS MDIF complex default is RI unless `# ... MA|DB` specified
    size_t sweepBlockCount = 0u;
    std::string firstSweepTag;
    std::vector<std::pair<std::string, std::string>> curVars;

    std::vector<MdifColSpec> activeCols;
    SpiceWaveVar xVar;
    std::vector<SpiceWaveVar> yVars;
    bool capturedPrimarySweep = false;
    std::vector<double> pendingNums;

    size_t pos = 0u;
    std::string_view rawLine;
    while (ReaderText::NextLineSv(sv, pos, rawLine)) {
        const size_t bang = rawLine.find('!');
        if (bang != std::string_view::npos) rawLine = rawLine.substr(0u, bang);
        std::string_view line = ReaderText::TrimSv(rawLine);
        if (line.empty()) continue;
        if (ReaderText::StartsWithCI(line, "REM ") || ReaderText::AsciiEqCI(line, "REM")) continue;

        if (!inDataBlock) {
            if (ReaderText::StartsWithCI(line, "VAR ") || ReaderText::StartsWithCI(line, "VAR\t")) {
                std::string_view rest = ReaderText::TrimSv(line.substr(3u));
                const size_t eq = rest.find('=');
                if (eq == std::string_view::npos) return false;
                std::string_view lhs = ReaderText::TrimSv(rest.substr(0u, eq));
                const size_t lp = lhs.find('(');
                if (lp != std::string_view::npos) lhs = ReaderText::TrimSv(lhs.substr(0u, lp));
                std::string_view rhs = ReaderText::TrimSv(rest.substr(eq + 1u));
                if (!lhs.empty() && curVars.size() < 8u) {
                    curVars.emplace_back(std::string(lhs), std::string(rhs));
                }
                continue;
            }
            if (ReaderText::StartsWithCI(line, "BEGIN ") || ReaderText::StartsWithCI(line, "BEGIN\t")) {
                std::string_view bName = ReaderText::TrimSv(line.substr(5u));
                if (bName.empty()) return false;
                inDataBlock = true;
                blockName = std::string(bName);
                isAcBlock = ContainsTextCI(bName, "ACDATA") || ContainsTextCI(bName, "NDATA");
                if (ContainsTextCI(bName, "NDATA")) {
                    // Noise data block — skip unless it's the only block and no ACDATA was captured yet
                    if (capturedPrimarySweep) {
                        isAcBlock = false;
                    }
                }
                activeCols.clear();
                pendingNums.clear();
                freqScale = 1.0;
                fmtMode = 2;
                ++sweepBlockCount;
                if (firstSweepTag.empty() && !curVars.empty()) {
                    for (size_t vi = 0; vi < std::min<size_t>(curVars.size(), 2u); ++vi) {
                        if (!firstSweepTag.empty()) firstSweepTag += ", ";
                        firstSweepTag += curVars[vi].first + "=" + curVars[vi].second;
                    }
                }
                continue;
            }
            // Reject random non-MDIF prose
            return false;
        }

        // Inside `BEGIN <block> ... END`
        if (ReaderText::AsciiEqCI(line, "END") || ReaderText::StartsWithCI(line, "END ")) {
            if (!capturedPrimarySweep && !activeCols.empty() && !pendingNums.empty()) {
                size_t numsPerRow = 0u;
                for (size_t ci = 0; ci < activeCols.size(); ++ci) {
                    numsPerRow += (ci == 0u || !activeCols[ci].isComplex) ? 1u : 2u;
                }
                if (numsPerRow >= 2u && pendingNums.size() >= numsPerRow * 2u) {
                    xVar = SpiceWaveVar{};
                    xVar.name = activeCols[0].name;
                    xVar.unit = isAcBlock ? "Hz" : "";
                    yVars.clear();
                    for (size_t ci = 1u; ci < std::min<size_t>(activeCols.size(), 17u); ++ci) {
                        SpiceWaveVar yv;
                        yv.name = activeCols[ci].name;
                        yv.unit = activeCols[ci].isComplex ? "dB" : "";
                        yVars.push_back(std::move(yv));
                    }
                    const size_t nRows = pendingNums.size() / numsPerRow;
                    for (size_t r = 0u; r < nRows; ++r) {
                        const double* rowPtr = &pendingNums[r * numsPerRow];
                        xVar.values.push_back(rowPtr[0] * (isAcBlock ? freqScale : 1.0));
                        size_t off = 1u;
                        for (size_t ci = 1u; ci < activeCols.size(); ++ci) {
                            const bool isCplx = activeCols[ci].isComplex;
                            if (ci - 1u < yVars.size()) {
                                if (isCplx) {
                                    yVars[ci - 1u].values.push_back(PairToDb(rowPtr[off], rowPtr[off + 1u], fmtMode));
                                } else {
                                    yVars[ci - 1u].values.push_back(rowPtr[off]);
                                }
                            }
                            off += isCplx ? 2u : 1u;
                        }
                    }
                    capturedPrimarySweep = (xVar.values.size() >= 2u && !yVars.empty());
                }
            }
            inDataBlock = false;
            sawBeginEnd = true;
            curVars.clear();
            continue;
        }

        if (line.front() == '#') {
            isAcBlock = true;
            fmtMode = 1; // Touchstone `#` option line inside MDIF defaults to MA unless RI/DB specified
            freqScale = 1e9;
            std::string_view rem = line.substr(1u), tok;
            while (ReaderText::NextTokenSv(rem, tok)) {
                if (ReaderText::AsciiEqCI(tok, "HZ"))       freqScale = 1.0;
                else if (ReaderText::AsciiEqCI(tok, "KHZ")) freqScale = 1e3;
                else if (ReaderText::AsciiEqCI(tok, "MHZ")) freqScale = 1e6;
                else if (ReaderText::AsciiEqCI(tok, "GHZ")) freqScale = 1e9;
                else if (ReaderText::AsciiEqCI(tok, "DB"))  fmtMode = 0;
                else if (ReaderText::AsciiEqCI(tok, "MA"))  fmtMode = 1;
                else if (ReaderText::AsciiEqCI(tok, "RI"))  fmtMode = 2;
            }
            if (activeCols.empty()) {
                // Default 2-port `ACDATA` columns when `%` line is omitted after `#`
                activeCols = {
                    { "freq", false },
                    { "S[1,1]", true },
                    { "S[2,1]", true },
                    { "S[1,2]", true },
                    { "S[2,2]", true }
                };
            }
            continue;
        }

        if (line.front() == '%') {
            if (!ParseMdifFormatLine(line.substr(1u), activeCols)) return false;
            continue;
        }

        if (ReaderText::StartsWithCI(line, "ATTRIB")) continue;

        if (!capturedPrimarySweep) {
            std::string_view rem = line, tok;
            while (ReaderText::NextTokenSv(rem, tok)) {
                double v = 0.0;
                if (!ReaderText::ParseDoubleSv(tok, v) || !std::isfinite(v)) return false;
                if (pendingNums.size() < 2000000u) pendingNums.push_back(v);
            }
        }
    }

    if (inDataBlock || !sawBeginEnd || !capturedPrimarySweep || xVar.values.size() < 2u || yVars.empty()) {
        return false;
    }

    const bool useLogFreq = isAcBlock && xVar.values.front() > 0.0 && xVar.values.back() > xVar.values.front();
    wchar_t titleBuf[240] = {};
    swprintf_s(titleBuf, L"Keysight ADS MDIF (.mdif %.32hs — %zu traces, %zu pts, %zu sweep%ls%.48ls)",
               blockName.c_str(), yVars.size(), xVar.values.size(), sweepBlockCount,
               sweepBlockCount == 1u ? L"" : L"s",
               firstSweepTag.empty() ? L"" : (L" [" + PathUtils::Utf8ToWide(firstSweepTag) + L"]").c_str());

    outBoard = ParsedEdaBoard{};
    RenderSpiceWaveformsToBoard(titleBuf, useLogFreq, xVar, yVars, outBoard);
    if (outBoard.traces.empty()) return false;
    FinalizeBoardBounds(outBoard);
    outBoard.valid = true;
    return true;
}

} // namespace Formats
