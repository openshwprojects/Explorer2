#pragma once
// Touchstone2NetworkTs2.h — IBIS / EIA Touchstone 2.0 Network Parameter (.ts2) Reader
// Strictly parses Touchstone 2.0 (`[Version] 2.0`, `[Number of Ports]`, `[Number of Frequencies]`,
// `[Two-Port Data Order]`, `[Matrix Format] Full|Lower|Upper`, `[Mixed-Mode Order]`, `[Reference]`,
// `# [HZ|KHZ|MHZ|GHZ] [S|Y|Z|G|H] [MA|DB|RI]`, `[Network Data]`, `[Noise Data]`, `[End]`) and plots
// insertion/return-loss and mixed-mode differential dB frequency-response traces via `RenderSpiceWaveformsToBoard`.
// NOTE: Included inside `namespace Explorer2`. Do NOT add `#include` directives here.

namespace Formats {

namespace DetailTouchstone2 {

struct Ts2Complex {
    double re = 0.0;
    double im = 0.0;
};

inline Ts2Complex DecodeTs2Pair(double a, double b, int fmtMode) {
    // 0 = DB, 1 = MA, 2 = RI
    if (fmtMode == 2) return { a, b };
    const double mag = (fmtMode == 0) ? std::pow(10.0, a / 20.0) : a;
    const double rad = b * (3.14159265358979323846 / 180.0);
    return { mag * std::cos(rad), mag * std::sin(rad) };
}

inline double Ts2ToDb(Ts2Complex c) {
    return 20.0 * std::log10(std::max(1e-15, std::hypot(c.re, c.im)));
}

} // namespace DetailTouchstone2

inline bool ParseTouchstone2NetworkTs2(
    const uint8_t* data,
    size_t size,
    ParsedEdaBoard& outBoard)
{
    using namespace DetailTouchstone2;

    std::string_view sv;
    if (!FormatPrologue::PrepareUtf8TextNoNul(data, size, sv, 32u, (64u << 20))) return false;

    bool sawVersion2 = false;
    bool sawOptionLine = false;
    bool sawNetworkData = false;
    int nPorts = 0;
    int nFreqDeclared = 0;
    double freqScale = 1e9; // Touchstone default = GHZ
    char paramKind = 'S';
    int fmtMode = 1;        // 0=DB, 1=MA, 2=RI
    bool twoPortOrder21_12 = true;
    int matrixFormat = 0;   // 0=Full, 1=Lower, 2=Upper
    std::vector<std::string> mixedModeTokens;

    enum class SecState : uint8_t { Header = 0, Reference, MixedMode, NetworkData, NoiseOrOther };
    SecState state = SecState::Header;

    std::vector<double> netNums;
    netNums.reserve(4096);

    size_t pos = 0u;
    std::string_view rawLine;
    while (ReaderText::NextLineSv(sv, pos, rawLine)) {
        const size_t bang = rawLine.find('!');
        if (bang != std::string_view::npos) rawLine = rawLine.substr(0u, bang);
        std::string_view line = ReaderText::TrimSv(rawLine);
        if (line.empty()) continue;

        if (line.front() == '#') {
            sawOptionLine = true;
            std::string_view rem = line.substr(1u), tok;
            while (ReaderText::NextTokenSv(rem, tok)) {
                if (ReaderText::AsciiEqCI(tok, "HZ"))       freqScale = 1.0;
                else if (ReaderText::AsciiEqCI(tok, "KHZ")) freqScale = 1e3;
                else if (ReaderText::AsciiEqCI(tok, "MHZ")) freqScale = 1e6;
                else if (ReaderText::AsciiEqCI(tok, "GHZ")) freqScale = 1e9;
                else if (ReaderText::AsciiEqCI(tok, "DB"))  fmtMode = 0;
                else if (ReaderText::AsciiEqCI(tok, "MA"))  fmtMode = 1;
                else if (ReaderText::AsciiEqCI(tok, "RI"))  fmtMode = 2;
                else if (tok.size() == 1u) {
                    const char up = static_cast<char>(std::toupper(static_cast<unsigned char>(tok[0])));
                    if (up == 'S' || up == 'Y' || up == 'Z' || up == 'G' || up == 'H') paramKind = up;
                }
            }
            continue;
        }

        if (line.front() == '[') {
            const size_t rb = line.find(']');
            if (rb == std::string_view::npos) return false;
            std::string_view kw = ReaderText::TrimSv(line.substr(1u, rb - 1u));
            std::string_view rest = ReaderText::TrimSv(line.substr(rb + 1u));

            if (ReaderText::AsciiEqCI(kw, "End")) {
                break;
            } else if (ReaderText::AsciiEqCI(kw, "Version")) {
                double ver = 0.0;
                if (!ReaderText::ParseDoubleSv(rest, ver) || ver < 2.0 || ver >= 3.0) return false;
                sawVersion2 = true;
                state = SecState::Header;
            } else if (ReaderText::AsciiEqCI(kw, "Number of Ports")) {
                if (!ReaderText::ParseIntSv(rest, nPorts) || nPorts < 1 || nPorts > 64) return false;
                state = SecState::Header;
            } else if (ReaderText::AsciiEqCI(kw, "Number of Frequencies")) {
                if (!ReaderText::ParseIntSv(rest, nFreqDeclared) || nFreqDeclared < 1 || nFreqDeclared > 1000000) return false;
                state = SecState::Header;
            } else if (ReaderText::AsciiEqCI(kw, "Two-Port Data Order")) {
                if (ContainsTextCI(rest, "12_21"))      twoPortOrder21_12 = false;
                else if (ContainsTextCI(rest, "21_12")) twoPortOrder21_12 = true;
                else return false;
                state = SecState::Header;
            } else if (ReaderText::AsciiEqCI(kw, "Matrix Format")) {
                if (ReaderText::AsciiEqCI(rest, "Full"))       matrixFormat = 0;
                else if (ReaderText::AsciiEqCI(rest, "Lower")) matrixFormat = 1;
                else if (ReaderText::AsciiEqCI(rest, "Upper")) matrixFormat = 2;
                else return false;
                state = SecState::Header;
            } else if (ReaderText::AsciiEqCI(kw, "Mixed-Mode Order")) {
                state = SecState::MixedMode;
                std::string_view rem = rest, tk;
                while (ReaderText::NextTokenSv(rem, tk)) mixedModeTokens.emplace_back(tk);
            } else if (ReaderText::AsciiEqCI(kw, "Reference")) {
                state = rest.empty() ? SecState::Reference : SecState::Header;
            } else if (ReaderText::AsciiEqCI(kw, "Network Data")) {
                sawNetworkData = true;
                state = SecState::NetworkData;
            } else if (ReaderText::AsciiEqCI(kw, "Noise Data") ||
                       ReaderText::AsciiEqCI(kw, "Begin Information") ||
                       ReaderText::AsciiEqCI(kw, "Number of Noise Frequencies")) {
                state = SecState::NoiseOrOther;
            } else if (ReaderText::AsciiEqCI(kw, "End Information")) {
                state = SecState::Header;
            }
            continue;
        }

        if (state == SecState::MixedMode) {
            std::string_view rem = line, tk;
            while (ReaderText::NextTokenSv(rem, tk)) mixedModeTokens.emplace_back(tk);
            continue;
        }
        if (state == SecState::Reference || state == SecState::NoiseOrOther) continue;
        if (state != SecState::NetworkData) return false; // Unexpected bare text outside `[Network Data]`!

        std::string_view rem = line, tok;
        while (ReaderText::NextTokenSv(rem, tok)) {
            double v = 0.0;
            if (!ReaderText::ParseDoubleSv(tok, v) || !std::isfinite(v)) return false;
            if (netNums.size() < 4000000u) netNums.push_back(v);
        }
    }

    // Touchstone 2.0 `.ts2` requires `[Version] 2.x`, `[Number of Ports]`, `#` option line, and `[Network Data]`
    if (!sawVersion2 || !sawOptionLine || !sawNetworkData || nPorts < 1) return false;
    if (!mixedModeTokens.empty() && static_cast<int>(mixedModeTokens.size()) != nPorts) return false;

    const size_t pairsPerFreq = (matrixFormat == 0)
        ? (static_cast<size_t>(nPorts) * static_cast<size_t>(nPorts))
        : (static_cast<size_t>(nPorts) * static_cast<size_t>(nPorts + 1) / 2u);
    const size_t stride = 1u + 2u * pairsPerFreq;
    if (netNums.size() < stride * 2u || (netNums.size() % stride) != 0u) return false;

    const size_t nRows = netNums.size() / stride;
    if (nFreqDeclared > 0 && static_cast<size_t>(nFreqDeclared) != nRows) return false;

    SpiceWaveVar freqVar;
    freqVar.name = "frequency";
    freqVar.unit = "Hz";
    freqVar.values.reserve(nRows);

    // Select up to 8 representative N-port matrix entries (`S11`, `S21`, `S12`, `S22`, or diagonal + thru terms)
    std::vector<std::pair<int, int>> plottedEntries;
    if (nPorts == 1) {
        plottedEntries.push_back({ 0, 0 });
    } else if (nPorts == 2) {
        plottedEntries = { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 1 } };
    } else {
        for (int p = 0; p < std::min(nPorts, 4); ++p) plottedEntries.push_back({ p, p });
        for (int p = 1; p < std::min(nPorts, 5); ++p) plottedEntries.push_back({ p, 0 });
    }

    std::vector<SpiceWaveVar> yVars(plottedEntries.size());
    for (size_t k = 0; k < plottedEntries.size(); ++k) {
        const int r = plottedEntries[k].first;
        const int c = plottedEntries[k].second;
        if (!mixedModeTokens.empty()) {
            yVars[k].name = std::string(1u, paramKind) + "(" + mixedModeTokens[static_cast<size_t>(r)] + "," +
                            mixedModeTokens[static_cast<size_t>(c)] + ")";
        } else {
            yVars[k].name = std::string(1u, paramKind) + std::to_string(r + 1) + std::to_string(c + 1);
        }
        yVars[k].unit = "dB";
        yVars[k].values.reserve(nRows);
    }

    std::vector<Ts2Complex> fullMat(static_cast<size_t>(nPorts) * static_cast<size_t>(nPorts));
    for (size_t ri = 0; ri < nRows; ++ri) {
        const double* p = &netNums[ri * stride];
        const double fHz = p[0] * freqScale;
        if (!(fHz >= 0.0) || (!freqVar.values.empty() && fHz <= freqVar.values.back())) return false;
        freqVar.values.push_back(fHz);

        const double* pairs = p + 1;
        if (nPorts == 2 && matrixFormat == 0 && mixedModeTokens.empty()) {
            // In Touchstone 2.0, `[Two-Port Data Order]` explicitly selects `21_12` vs `12_21`; default when omitted in TS 2.0 is `12_21` unless specified,
            // wait: TS 2.0 spec says `[Two-Port Data Order]` is required for 2-port or defaults to 12_21 / 21_12 as parsed above!
            fullMat[0] = DecodeTs2Pair(pairs[0], pairs[1], fmtMode);
            if (twoPortOrder21_12) {
                fullMat[2] = DecodeTs2Pair(pairs[2], pairs[3], fmtMode);
                fullMat[1] = DecodeTs2Pair(pairs[4], pairs[5], fmtMode);
            } else {
                fullMat[1] = DecodeTs2Pair(pairs[2], pairs[3], fmtMode);
                fullMat[2] = DecodeTs2Pair(pairs[4], pairs[5], fmtMode);
            }
            fullMat[3] = DecodeTs2Pair(pairs[6], pairs[7], fmtMode);
        } else if (matrixFormat == 0) {
            for (int r = 0; r < nPorts; ++r) {
                for (int c = 0; c < nPorts; ++c) {
                    const size_t idx = static_cast<size_t>(r * nPorts + c);
                    fullMat[idx] = DecodeTs2Pair(pairs[idx * 2u], pairs[idx * 2u + 1u], fmtMode);
                }
            }
        } else if (matrixFormat == 1) {
            size_t idx = 0u;
            for (int r = 0; r < nPorts; ++r) {
                for (int c = 0; c <= r; ++c, ++idx) {
                    const Ts2Complex v = DecodeTs2Pair(pairs[idx * 2u], pairs[idx * 2u + 1u], fmtMode);
                    fullMat[static_cast<size_t>(r * nPorts + c)] = v;
                    fullMat[static_cast<size_t>(c * nPorts + r)] = v;
                }
            }
        } else {
            size_t idx = 0u;
            for (int r = 0; r < nPorts; ++r) {
                for (int c = r; c < nPorts; ++c, ++idx) {
                    const Ts2Complex v = DecodeTs2Pair(pairs[idx * 2u], pairs[idx * 2u + 1u], fmtMode);
                    fullMat[static_cast<size_t>(r * nPorts + c)] = v;
                    fullMat[static_cast<size_t>(c * nPorts + r)] = v;
                }
            }
        }

        for (size_t k = 0; k < plottedEntries.size(); ++k) {
            const int r = plottedEntries[k].first;
            const int c = plottedEntries[k].second;
            yVars[k].values.push_back(Ts2ToDb(fullMat[static_cast<size_t>(r * nPorts + c)]));
        }
    }

    const bool useLog = (freqVar.values.front() > 0.0 && freqVar.values.back() > freqVar.values.front());
    wchar_t titleBuf[240] = {};
    swprintf_s(titleBuf, L"IBIS Touchstone 2.0 Network (.ts2 — %d-port %hc-params%ls, %zu freqs)",
               nPorts, paramKind,
               mixedModeTokens.empty() ? L"" : L" Mixed-Mode",
               nRows);

    outBoard = ParsedEdaBoard{};
    RenderSpiceWaveformsToBoard(titleBuf, useLog, freqVar, yVars, outBoard);
    if (outBoard.traces.empty()) return false;
    FinalizeBoardBounds(outBoard);
    outBoard.valid = true;
    return true;
}

} // namespace Formats
