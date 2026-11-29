#pragma once
// AlteraVectorWaveformVwf.h — Intel / Altera Quartus Simulator Vector Waveform (.vwf) Reader
// Parses `HEADER`, `SIGNAL("<name>") { VALUE_TYPE; SIGNAL_TYPE; WIDTH; DIRECTION; PARENT; }`,
// and `TRANSITION_LIST("<name>") { NODE { REPEAT = <N>; LEVEL <0|1|X|Z|U|W|L|H|val> FOR <ns>; } }`
// (including nested `NODE { REPEAT = <k>; ... }` clock/counter burst blocks), reconstructing both
// single-bit logic channels and multi-bit parent buses via `DetailHwBin::RenderWaveSignalsToBoard`.
// NOTE: Included inside `namespace Explorer2`. Do NOT add `#include` directives here.

namespace Formats {

namespace DetailAlteraVwf {

struct VwfSignalDecl {
    std::string name;
    int width = 1;
    std::string direction;
    std::string parent;
    bool isBus = false;
};

struct VwfSegment {
    std::string state;
    uint64_t durationPs = 0ULL;
};

inline bool FindMatchingBrace(std::string_view sv, size_t openPos, size_t& outClose) {
    if (openPos >= sv.size() || sv[openPos] != '{') return false;
    int depth = 0;
    bool inQuote = false;
    for (size_t i = openPos; i < sv.size(); ++i) {
        const char c = sv[i];
        if (c == '"' && (i == 0u || sv[i - 1u] != '\\')) {
            inQuote = !inQuote;
        } else if (!inQuote) {
            if (c == '{') ++depth;
            else if (c == '}') {
                --depth;
                if (depth == 0) {
                    outClose = i;
                    return true;
                }
            }
        }
    }
    return false;
}

inline std::string ExtractQuotedArg(std::string_view sv) {
    const size_t q1 = sv.find('"');
    if (q1 == std::string_view::npos) return {};
    const size_t q2 = sv.find('"', q1 + 1u);
    if (q2 == std::string_view::npos) return {};
    return std::string(sv.substr(q1 + 1u, q2 - q1 - 1u));
}

// Converts Quartus `FOR <num> [ps|ns|us|ms|s]` (default in VWF `TRANSITION_LIST` is nanoseconds -> picoseconds)
inline bool ParseDurationToPs(std::string_view raw, uint64_t& outPs) {
    raw = ReaderText::TrimSv(raw);
    if (!raw.empty() && raw.back() == ';') raw.remove_suffix(1u);
    raw = ReaderText::TrimSv(raw);
    if (raw.empty()) return false;

    size_t numEnd = 0u;
    while (numEnd < raw.size() &&
           (std::isdigit(static_cast<unsigned char>(raw[numEnd])) || raw[numEnd] == '.' ||
            raw[numEnd] == 'e' || raw[numEnd] == 'E' || raw[numEnd] == '+' || raw[numEnd] == '-'))
    {
        ++numEnd;
    }
    double val = 0.0;
    if (numEnd == 0u || !ReaderText::ParseDoubleSv(raw.substr(0u, numEnd), val) || !std::isfinite(val) || val < 0.0) {
        return false;
    }
    std::string unit = ReaderText::ToLowerAscii(ReaderText::TrimSv(raw.substr(numEnd)));
    double scalePs = 1000.0; // Quartus VWF default unit in `FOR <val>;` is 1.0 ns = 1000 ps
    if (unit == "ps")      scalePs = 1.0;
    else if (unit == "ns") scalePs = 1e3;
    else if (unit == "us") scalePs = 1e6;
    else if (unit == "ms") scalePs = 1e9;
    else if (unit == "s")  scalePs = 1e12;
    else if (!unit.empty()) return false;

    const double ps = val * scalePs;
    if (!std::isfinite(ps) || ps < 0.0 || ps > 1e16) return false;
    outPs = static_cast<uint64_t>(std::llround(ps));
    return true;
}

inline std::string NormalizeVwfLevel(std::string_view raw, int bitWidth) {
    raw = ReaderText::TrimSv(raw);
    if (!raw.empty() && raw.front() == '"' && raw.back() == '"' && raw.size() >= 2u) {
        raw = raw.substr(1u, raw.size() - 2u);
    }
    if (raw.empty()) return "0";
    if (bitWidth <= 1) {
        const char c = static_cast<char>(std::toupper(static_cast<unsigned char>(raw.front())));
        if (c == '1' || c == 'H') return "1";
        if (c == '0' || c == 'L') return "0";
        if (c == 'Z') return "z";
        return "x";
    }
    // Multi-bit integer or binary literal in VWF
    bool allBits = true;
    for (char ch : raw) {
        if (ch != '0' && ch != '1' && ch != 'X' && ch != 'x' && ch != 'Z' && ch != 'z') {
            allBits = false;
            break;
        }
    }
    if (allBits && static_cast<int>(raw.size()) == bitWidth) {
        return std::string(raw);
    }
    uint64_t v = 0ULL;
    if (ReaderText::ParseUint64Sv(raw, v, 10)) {
        const int w = std::clamp(bitWidth, 1, 32);
        std::string bits(static_cast<size_t>(w), '0');
        for (int b = 0; b < w; ++b) {
            bits[static_cast<size_t>(w - 1 - b)] = ((v >> b) & 1ULL) ? '1' : '0';
        }
        return bits;
    }
    return std::string(static_cast<size_t>(std::clamp(bitWidth, 1, 16)), 'x');
}

inline bool ParseTransitionBody(
    std::string_view body,
    int bitWidth,
    int depth,
    std::vector<VwfSegment>& outSegs)
{
    if (depth > 16) return false;
    size_t p = 0u;
    while (p < body.size() && outSegs.size() < 8192u) {
        while (p < body.size() && static_cast<unsigned char>(body[p]) <= 0x20u) ++p;
        if (p >= body.size()) break;

        // Skip `/* ... */` or `//` comments if present
        if (p + 1u < body.size() && body[p] == '/' && body[p + 1u] == '*') {
            const size_t ce = body.find("*/", p + 2u);
            if (ce == std::string_view::npos) return false;
            p = ce + 2u;
            continue;
        }
        if (p + 1u < body.size() && body[p] == '/' && body[p + 1u] == '/') {
            const size_t le = body.find('\n', p + 2u);
            p = (le == std::string_view::npos) ? body.size() : (le + 1u);
            continue;
        }

        // Read keyword up to whitespace, `{`, `=`, or `;`
        const size_t kwSt = p;
        while (p < body.size() && static_cast<unsigned char>(body[p]) > 0x20u &&
               body[p] != '{' && body[p] != '=' && body[p] != ';')
        {
            ++p;
        }
        std::string_view kw = body.substr(kwSt, p - kwSt);
        if (kw.empty()) { ++p; continue; }

        if (ReaderText::AsciiEqCI(kw, "NODE")) {
            const size_t ob = body.find('{', p);
            size_t cb = 0u;
            if (ob == std::string_view::npos || !FindMatchingBrace(body, ob, cb)) return false;
            std::vector<VwfSegment> inner;
            if (!ParseTransitionBody(body.substr(ob + 1u, cb - ob - 1u), bitWidth, depth + 1, inner)) {
                return false;
            }
            for (const auto& sg : inner) {
                if (outSegs.size() >= 8192u) break;
                outSegs.push_back(sg);
            }
            p = cb + 1u;
            continue;
        }

        if (ReaderText::AsciiEqCI(kw, "REPEAT")) {
            const size_t eq = body.find('=', p);
            const size_t sc = body.find(';', p);
            if (eq == std::string_view::npos || sc == std::string_view::npos || eq > sc) return false;
            int repCount = 1;
            std::string_view rVal = ReaderText::TrimSv(body.substr(eq + 1u, sc - eq - 1u));
            if (!ReaderText::ParseIntSv(rVal, repCount) || repCount < 1) return false;
            repCount = std::min(repCount, 512);

            std::vector<VwfSegment> subSegs;
            if (!ParseTransitionBody(body.substr(sc + 1u), bitWidth, depth + 1, subSegs)) return false;
            for (int r = 0; r < repCount && outSegs.size() < 8192u; ++r) {
                for (const auto& sg : subSegs) {
                    if (outSegs.size() >= 8192u) break;
                    outSegs.push_back(sg);
                }
            }
            return true;
        }

        if (ReaderText::AsciiEqCI(kw, "LEVEL")) {
            const size_t sc = body.find(';', p);
            if (sc == std::string_view::npos) return false;
            std::string_view stmt = body.substr(p, sc - p);
            // Find `FOR` keyword case-insensitively
            size_t forPos = std::string_view::npos;
            for (size_t k = 0u; k + 3u <= stmt.size(); ++k) {
                if (ReaderText::AsciiEqCI(stmt.substr(k, 3u), "FOR") &&
                    (k == 0u || static_cast<unsigned char>(stmt[k - 1u]) <= 0x20u) &&
                    (k + 3u == stmt.size() || static_cast<unsigned char>(stmt[k + 3u]) <= 0x20u))
                {
                    forPos = k;
                    break;
                }
            }
            if (forPos == std::string_view::npos) return false;
            std::string_view lvlPart = ReaderText::TrimSv(stmt.substr(0u, forPos));
            std::string_view durPart = ReaderText::TrimSv(stmt.substr(forPos + 3u));
            uint64_t durPs = 0ULL;
            if (lvlPart.empty() || !ParseDurationToPs(durPart, durPs)) return false;
            outSegs.push_back({ NormalizeVwfLevel(lvlPart, bitWidth), durPs });
            p = sc + 1u;
            continue;
        }

        // Skip auxiliary VWF statements inside transition blocks (`OFFSET = ...;`, etc.)
        const size_t sc = body.find(';', p);
        if (sc == std::string_view::npos) return false;
        p = sc + 1u;
    }
    return true;
}

} // namespace DetailAlteraVwf

inline bool ParseAlteraVectorWaveformVwf(
    const uint8_t* data,
    size_t size,
    ParsedEdaBoard& outBoard)
{
    using namespace DetailAlteraVwf;

    std::string_view sv;
    if (!FormatPrologue::PrepareUtf8TextNoNul(data, size, sv, 24u, (32u << 20))) return false;

    if (!ContainsTextCI(sv, "SIGNAL") || !ContainsTextCI(sv, "TRANSITION_LIST")) return false;

    bool sawHeader = false;
    std::string vwfVersion;
    std::vector<VwfSignalDecl> sigOrder;
    std::unordered_map<std::string, size_t> sigIdx;
    std::unordered_map<std::string, std::vector<VwfSegment>> transitions;

    size_t pos = 0u;
    while (pos < sv.size()) {
        while (pos < sv.size() && static_cast<unsigned char>(sv[pos]) <= 0x20u) ++pos;
        if (pos >= sv.size()) break;

        if (pos + 1u < sv.size() && sv[pos] == '/' && sv[pos + 1u] == '*') {
            const size_t ce = sv.find("*/", pos + 2u);
            if (ce == std::string_view::npos) return false;
            pos = ce + 2u;
            continue;
        }
        if (pos + 1u < sv.size() && sv[pos] == '/' && sv[pos + 1u] == '/') {
            const size_t le = sv.find('\n', pos + 2u);
            pos = (le == std::string_view::npos) ? sv.size() : (le + 1u);
            continue;
        }

        const size_t ob = sv.find('{', pos);
        const size_t sc = sv.find(';', pos);
        if (ob == std::string_view::npos && sc == std::string_view::npos) break;

        if (sc != std::string_view::npos && (ob == std::string_view::npos || sc < ob)) {
            pos = sc + 1u;
            continue;
        }

        std::string_view head = ReaderText::TrimSv(sv.substr(pos, ob - pos));
        size_t cb = 0u;
        if (!FindMatchingBrace(sv, ob, cb)) return false;
        std::string_view body = sv.substr(ob + 1u, cb - ob - 1u);
        pos = cb + 1u;

        if (ReaderText::StartsWithCI(head, "HEADER")) {
            sawHeader = true;
            size_t lp = 0u;
            std::string_view ln;
            while (ReaderText::NextLineSv(body, lp, ln)) {
                ln = ReaderText::TrimSv(ln);
                if (ReaderText::StartsWithCI(ln, "VERSION")) {
                    const size_t eq = ln.find('=');
                    if (eq != std::string_view::npos) {
                        std::string_view v = ReaderText::TrimSv(ln.substr(eq + 1u));
                        if (!v.empty() && v.back() == ';') v.remove_suffix(1u);
                        vwfVersion = std::string(ReaderText::TrimSv(v));
                    }
                }
            }
        } else if (ReaderText::StartsWithCI(head, "SIGNAL") && !ReaderText::StartsWithCI(head, "SIGNAL_TYPE")) {
            VwfSignalDecl sd;
            sd.name = ExtractQuotedArg(head);
            if (sd.name.empty()) return false;
            size_t lp = 0u;
            std::string_view ln;
            while (ReaderText::NextLineSv(body, lp, ln)) {
                ln = ReaderText::TrimSv(ln);
                const size_t eq = ln.find('=');
                if (eq == std::string_view::npos) continue;
                std::string_view k = ReaderText::TrimSv(ln.substr(0u, eq));
                std::string_view v = ReaderText::TrimSv(ln.substr(eq + 1u));
                if (!v.empty() && v.back() == ';') v.remove_suffix(1u);
                v = ReaderText::TrimSv(v);
                if (ReaderText::AsciiEqCI(k, "WIDTH")) {
                    int w = 1;
                    if (ReaderText::ParseIntSv(v, w) && w >= 1 && w <= 256) sd.width = w;
                } else if (ReaderText::AsciiEqCI(k, "SIGNAL_TYPE")) {
                    sd.isBus = ContainsTextCI(v, "BUS");
                } else if (ReaderText::AsciiEqCI(k, "DIRECTION")) {
                    sd.direction = std::string(v);
                } else if (ReaderText::AsciiEqCI(k, "PARENT")) {
                    sd.parent = ExtractQuotedArg(v);
                }
            }
            if (sigIdx.find(sd.name) == sigIdx.end() && sigOrder.size() < 128u) {
                sigIdx[sd.name] = sigOrder.size();
                sigOrder.push_back(std::move(sd));
            }
        } else if (ReaderText::StartsWithCI(head, "TRANSITION_LIST")) {
            const std::string sName = ExtractQuotedArg(head);
            if (sName.empty()) return false;
            int w = 1;
            auto it = sigIdx.find(sName);
            if (it != sigIdx.end()) w = sigOrder[it->second].width;
            std::vector<VwfSegment> segs;
            if (!ParseTransitionBody(body, w, 0, segs)) return false;
            if (!segs.empty()) transitions[sName] = std::move(segs);
        }
    }

    if (sigOrder.empty() || transitions.empty()) return false;

    std::vector<DetailHwBin::DecodedWaveSignal> waveSigs;
    uint64_t maxEndTimePs = 0ULL;

    for (const auto& sd : sigOrder) {
        // If child bit belongs to a declared parent bus that ALREADY has its own TRANSITION_LIST, skip redundant bit row;
        // otherwise render child bits directly (standard Quartus VWF stores transitions on leaf bits!).
        if (!sd.parent.empty() && transitions.find(sd.parent) != transitions.end()) {
            continue;
        }
        auto tit = transitions.find(sd.name);
        if (tit == transitions.end() || tit->second.empty()) continue;

        DetailHwBin::DecodedWaveSignal ws;
        std::string lbl = sd.name;
        if (!sd.direction.empty()) {
            if (ContainsTextCI(sd.direction, "INPUT"))       lbl += " [IN]";
            else if (ContainsTextCI(sd.direction, "OUTPUT")) lbl += " [OUT]";
            else if (ContainsTextCI(sd.direction, "BIDIR"))  lbl += " [IO]";
        }
        ws.name = PathUtils::Utf8ToWide(lbl);
        ws.bitWidth = sd.width;

        uint64_t curPs = 0ULL;
        std::string prevSt;
        for (const auto& sg : tit->second) {
            if (ws.changes.empty() || sg.state != prevSt) {
                ws.changes.push_back({ curPs, sg.state });
                prevSt = sg.state;
            }
            if (sg.durationPs > std::numeric_limits<uint64_t>::max() - curPs) break;
            curPs += sg.durationPs;
        }
        if (curPs > 0ULL) {
            maxEndTimePs = std::max(maxEndTimePs, curPs);
            waveSigs.push_back(std::move(ws));
            if (waveSigs.size() >= 32u) break;
        }
    }

    if (waveSigs.empty() || maxEndTimePs == 0ULL) return false;

    const double spanNs = static_cast<double>(maxEndTimePs) / 1000.0;
    wchar_t titleBuf[240] = {};
    swprintf_s(titleBuf, L"Quartus Vector Waveform (.vwf%.24ls — %zu signals, %.4g ns)",
               (sawHeader && !vwfVersion.empty()) ? (L" v" + PathUtils::Utf8ToWide(vwfVersion)).c_str() : L"",
               waveSigs.size(), spanNs);

    outBoard = ParsedEdaBoard{};
    if (!DetailHwBin::RenderWaveSignalsToBoard(waveSigs, 0ULL, maxEndTimePs, titleBuf, outBoard)) {
        return false;
    }
    FinalizeBoardBounds(outBoard);
    outBoard.valid = true;
    return true;
}

} // namespace Formats
