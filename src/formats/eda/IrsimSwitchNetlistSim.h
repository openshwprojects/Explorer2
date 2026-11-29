#pragma once
// IrsimSwitchNetlistSim.h — Stanford / Magic VLSI IRSIM Switch-Level Transistor Netlist (.sim) Reader
// Parses `| units: <scale> tech: <tech> format: MIT|LBL|SU` headers, switch-level MOS transistors
// (`n`/`p`/`d`/`e` `<gate> <source> <drain> <length> <width> [<x> <y>]`), resistors (`r`), lumped node
// capacitances (`C`), and net aliases (`=`), rendering CMOS transistor schematics & VDD/GND power bars!
// NOTE: Included inside `namespace Explorer2`. Do NOT add `#include` directives here.

namespace Formats {

namespace DetailIrsimSim {

struct SimFet {
    char type = 'n'; // 'n' NMOS, 'p' PMOS, 'd' Depletion, 'r' Resistor
    std::string gate;
    std::string src;
    std::string drn;
    double lengthVal = 2.0;
    double widthVal = 4.0;
    bool hasPhysXY = false;
    double physX = 0.0;
    double physY = 0.0;
};

inline bool IsSimVdd(std::string_view n) {
    return ReaderText::AsciiEqCI(n, "Vdd") || ReaderText::AsciiEqCI(n, "VDD!") ||
           ReaderText::AsciiEqCI(n, "VCC") || ReaderText::AsciiEqCI(n, "VPWR");
}

inline bool IsSimGnd(std::string_view n) {
    return ReaderText::AsciiEqCI(n, "Gnd") || ReaderText::AsciiEqCI(n, "GND!") ||
           ReaderText::AsciiEqCI(n, "VSS") || ReaderText::AsciiEqCI(n, "VGND") || n == "0";
}

} // namespace DetailIrsimSim

inline bool ParseIrsimSwitchNetlistSim(
    const uint8_t* data,
    size_t size,
    ParsedEdaBoard& outBoard)
{
    using namespace DetailIrsimSim;

    std::string_view sv;
    if (!FormatPrologue::PrepareUtf8TextNoNul(data, size, sv, 12u, (32u << 20))) return false;

    bool sawPipeHdr = false;
    std::string techName;
    double unitCentiMicron = 100.0;
    std::vector<SimFet> fets;
    size_t capCount = 0u;
    std::unordered_map<std::string, std::string> aliases;

    size_t pos = 0u;
    std::string_view rawLine;
    while (ReaderText::NextLineSv(sv, pos, rawLine)) {
        std::string_view line = ReaderText::TrimSv(rawLine);
        if (line.empty()) continue;

        if (line.front() == '|') {
            sawPipeHdr = true;
            std::string_view cmt = ReaderText::TrimSv(line.substr(1u));
            std::string_view rem = cmt, tk;
            while (ReaderText::NextTokenSv(rem, tk)) {
                if (ReaderText::AsciiEqCI(tk, "units:")) {
                    std::string_view uTok;
                    double uv = 0.0;
                    if (ReaderText::NextTokenSv(rem, uTok) && ReaderText::ParseDoubleSv(uTok, uv) && uv > 0.0) {
                        unitCentiMicron = uv;
                    }
                } else if (ReaderText::AsciiEqCI(tk, "tech:")) {
                    std::string_view tTok;
                    if (ReaderText::NextTokenSv(rem, tTok)) techName = std::string(tTok);
                }
            }
            continue;
        }

        std::vector<std::string_view> toks;
        std::string_view rem = line, tk;
        while (ReaderText::NextTokenSv(rem, tk)) toks.push_back(tk);
        if (toks.empty()) continue;

        if (toks[0].size() != 1u) return false;
        const char cmd = toks[0][0];

        if (cmd == 'n' || cmd == 'p' || cmd == 'd' || cmd == 'e' ||
            cmd == 'N' || cmd == 'P' || cmd == 'D' || cmd == 'E')
        {
            // `<type> <gate> <source> <drain> [<bulk>] <l> <w> [<x> <y>] [attrs...]`
            // Standard MIT/SU format: `type gate source drain l w [x y]`; LBL may include `bulk` before `l w`
            if (toks.size() < 6u) return false;
            SimFet f;
            f.type = static_cast<char>(std::tolower(static_cast<unsigned char>(cmd)));
            if (f.type == 'e') f.type = 'n';
            f.gate = std::string(toks[1]);
            f.src  = std::string(toks[2]);
            f.drn  = std::string(toks[3]);

            size_t lwIdx = 4u;
            double lv = 0.0, wv = 0.0;
            if (!ReaderText::ParseDoubleSv(toks[4], lv) || !ReaderText::ParseDoubleSv(toks[5], wv)) {
                // Check LBL 4-terminal variant (`type gate src drn bulk l w`)
                if (toks.size() >= 7u &&
                    ReaderText::ParseDoubleSv(toks[5], lv) &&
                    ReaderText::ParseDoubleSv(toks[6], wv))
                {
                    lwIdx = 5u;
                } else {
                    return false;
                }
            }
            if (!(lv > 0.0) || !(wv > 0.0) || !std::isfinite(lv) || !std::isfinite(wv)) return false;
            f.lengthVal = lv;
            f.widthVal  = wv;

            if (toks.size() >= lwIdx + 4u &&
                toks[lwIdx + 2u].find('=') == std::string_view::npos &&
                toks[lwIdx + 3u].find('=') == std::string_view::npos)
            {
                double px = 0.0, py = 0.0;
                if (ReaderText::ParseDoubleSv(toks[lwIdx + 2u], px) &&
                    ReaderText::ParseDoubleSv(toks[lwIdx + 3u], py) &&
                    std::isfinite(px) && std::isfinite(py))
                {
                    f.hasPhysXY = true;
                    f.physX = px;
                    f.physY = py;
                }
            }
            if (fets.size() < 2048u) fets.push_back(std::move(f));
        } else if (cmd == 'r' || cmd == 'R') {
            if (toks.size() < 4u) return false;
            double rv = 0.0;
            if (!ReaderText::ParseDoubleSv(toks[3], rv) || !(rv >= 0.0)) return false;
            SimFet rDev;
            rDev.type = 'r';
            rDev.src = std::string(toks[1]);
            rDev.drn = std::string(toks[2]);
            rDev.widthVal = rv;
            if (fets.size() < 2048u) fets.push_back(std::move(rDev));
        } else if (cmd == 'C' || cmd == 'c') {
            if (toks.size() < 3u) return false;
            double cv = 0.0;
            if (!ReaderText::ParseDoubleSv(toks.back(), cv) || !std::isfinite(cv)) return false;
            ++capCount;
        } else if (cmd == '=') {
            if (toks.size() >= 3u) aliases[std::string(toks[2])] = std::string(toks[1]);
        } else if (cmd == 'A' || cmd == 't' || cmd == 's' || cmd == 'S') {
            // Valid IRSIM node attribute / threshold / subcircuit line
        } else {
            return false;
        }
    }

    if (fets.empty()) return false;
    // Without a `| units:` / `|` IRSIM header, require at least 2 transistors so trivial single-line prose cannot false-match
    if (!sawPipeHdr && fets.size() < 2u) return false;

    auto canonNet = [&](const std::string& n) -> std::string {
        auto it = aliases.find(n);
        return (it != aliases.end()) ? it->second : n;
    };

    outBoard = ParsedEdaBoard{};
    outBoard.kind = EdaDocKind::KiCadSch;

    const size_t nDraw = std::min<size_t>(fets.size(), 96u);
    const size_t cols = std::clamp<size_t>(static_cast<size_t>(std::ceil(std::sqrt(static_cast<double>(nDraw)))), 2u, 10u);
    const float colPitch = 22.0f;
    const float rowPitch = 18.0f;
    const size_t nRows = (nDraw + cols - 1u) / cols;

    // Check if useful spread of physical `(x, y)` coordinates exists
    double minPx = 1e30, maxPx = -1e30, minPy = 1e30, maxPy = -1e30;
    size_t physCnt = 0u;
    for (size_t i = 0; i < nDraw; ++i) {
        if (fets[i].hasPhysXY) {
            minPx = std::min(minPx, fets[i].physX); maxPx = std::max(maxPx, fets[i].physX);
            minPy = std::min(minPy, fets[i].physY); maxPy = std::max(maxPy, fets[i].physY);
            ++physCnt;
        }
    }
    const bool usePhysLayout = (physCnt == nDraw && nDraw >= 2u && (maxPx > minPx || maxPy > minPy));
    const double physSpan = std::max({ 1.0, maxPx - minPx, maxPy - minPy });
    const double targetSpanMm = static_cast<double>(cols) * static_cast<double>(colPitch);

    struct PinPt { float x; float y; };
    std::map<std::string, std::vector<PinPt>> netAnchors;
    std::map<std::string, int> netIds;
    int nextNetId = 1;

    auto addTerm = [&](const std::string& rawNet, float px, float py, std::string_view role) {
        if (rawNet.empty()) return;
        const std::string net = canonNet(rawNet);
        int& nid = netIds[net];
        if (nid == 0) nid = nextNetId++;
        netAnchors[net].push_back({ px, py });
        outBoard.pads.push_back({
            px, py, 0.55f, 0.55f, 0.0f, 0.0f, 0, EdaLayerId::SchSymbol,
            PathUtils::Utf8ToWide(role), PathUtils::Utf8ToWide(net)
        });
    };

    const float railSpanW = static_cast<float>(cols) * colPitch + 8.0f;
    const float vddY = 12.0f;
    const float gndY = -static_cast<float>(nRows) * rowPitch - 6.0f;
    outBoard.traces.push_back({ -8.0f, vddY, railSpanW, vddY, 0.36f, EdaLayerId::TopCopper, 1 });
    outBoard.labels.push_back({ -14.0f, vddY, 0.95f, EdaLayerId::SchLabel, L"Vdd" });
    outBoard.traces.push_back({ -8.0f, gndY, railSpanW, gndY, 0.36f, EdaLayerId::BottomCopper, 2 });
    outBoard.labels.push_back({ -14.0f, gndY, 0.95f, EdaLayerId::SchLabel, L"Gnd" });

    size_t nmosCnt = 0u, pmosCnt = 0u;
    for (const auto& f : fets) {
        if (f.type == 'p') ++pmosCnt;
        else if (f.type == 'n' || f.type == 'd') ++nmosCnt;
    }

    for (size_t i = 0; i < nDraw; ++i) {
        const SimFet& f = fets[i];
        float cx = static_cast<float>(i % cols) * colPitch;
        float cy = -static_cast<float>(i / cols) * rowPitch;
        if (usePhysLayout) {
            cx = static_cast<float>(((f.physX - minPx) / physSpan) * targetSpanMm);
            cy = static_cast<float>(((f.physY - minPy) / physSpan) * targetSpanMm) - static_cast<float>(targetSpanMm * 0.5);
        }

        const std::string refStr = (f.type == 'r' ? "R" : "M") + std::to_string(i + 1u);
        if (f.type == 'r') {
            DrawEdaBoxRect(outBoard, cx - 1.2f, cy - 2.4f, cx + 1.2f, cy + 2.4f, 0.24f, EdaLayerId::SchSymbol, 0);
            outBoard.traces.push_back({ cx, cy + 2.4f, cx, cy + 3.6f, 0.22f, EdaLayerId::SchSymbol, 0 });
            outBoard.traces.push_back({ cx, cy - 2.4f, cx, cy - 3.6f, 0.22f, EdaLayerId::SchSymbol, 0 });
            addTerm(f.src, cx, cy + 3.6f, "1");
            addTerm(f.drn, cx, cy - 3.6f, "2");
        } else {
            const bool isP = (f.type == 'p');
            const float chW = (f.type == 'd') ? 0.44f : 0.26f;
            outBoard.traces.push_back({ cx - 1.2f, cy - 2.2f, cx - 1.2f, cy + 2.2f, 0.26f, EdaLayerId::SchSymbol, 0 });
            outBoard.traces.push_back({ cx - 0.3f, cy - 2.6f, cx - 0.3f, cy + 2.6f, chW,   EdaLayerId::SchSymbol, 0 });
            if (isP) {
                outBoard.circles.push_back({ cx - 1.75f, cy, 0.50f, 0.22f, false, EdaLayerId::SchSymbol });
                outBoard.traces.push_back({ cx - 3.8f, cy, cx - 2.25f, cy, 0.22f, EdaLayerId::SchSymbol, 0 });
            } else {
                outBoard.traces.push_back({ cx - 3.8f, cy, cx - 1.2f, cy, 0.22f, EdaLayerId::SchSymbol, 0 });
            }
            outBoard.traces.push_back({ cx - 0.3f, cy + 1.8f, cx + 1.6f, cy + 1.8f, 0.22f, EdaLayerId::SchSymbol, 0 });
            outBoard.traces.push_back({ cx + 1.6f, cy + 1.8f, cx + 1.6f, cy + 3.4f, 0.22f, EdaLayerId::SchSymbol, 0 });
            outBoard.traces.push_back({ cx - 0.3f, cy - 1.8f, cx + 1.6f, cy - 1.8f, 0.22f, EdaLayerId::SchSymbol, 0 });
            outBoard.traces.push_back({ cx + 1.6f, cy - 1.8f, cx + 1.6f, cy - 3.4f, 0.22f, EdaLayerId::SchSymbol, 0 });

            const std::string& topNet = isP ? f.src : f.drn;
            const std::string& botNet = isP ? f.drn : f.src;
            addTerm(topNet, cx + 1.6f, cy + 3.4f, isP ? "S" : "D");
            addTerm(f.gate, cx - 3.8f, cy,        "G");
            addTerm(botNet, cx + 1.6f, cy - 3.4f, isP ? "D" : "S");

            wchar_t wlLbl[64] = {};
            swprintf_s(wlLbl, L"%hs %hc %.3g/%.3g", refStr.c_str(), isP ? 'P' : 'N', f.widthVal, f.lengthVal);
            outBoard.labels.push_back({ cx + 2.2f, cy, 0.72f, EdaLayerId::SchLabel, wlLbl });
        }

        EdaComponent3D comp{};
        comp.refDes = PathUtils::Utf8ToWide(refStr);
        comp.value = (f.type == 'p') ? L"PMOS" : ((f.type == 'd') ? L"DMOS" : ((f.type == 'r') ? L"RES" : L"NMOS"));
        comp.footprint = L"IRSIM_SWITCH";
        comp.x = cx;
        comp.y = cy;
        comp.widthMm = 5.4f;
        comp.lengthMm = 6.8f;
        comp.heightMm = 0.9f;
        comp.pinCount = (f.type == 'r') ? 2 : 3;
        comp.category = (f.type == 'r') ? EdaPartCategory::ResistorSMD : EdaPartCategory::TransistorSOT;
        outBoard.components.push_back(std::move(comp));
    }

    // Route nets (connecting Vdd/Gnd directly to top/bottom power rails and signal nets via L-manhattan segments)
    for (const auto& kv : netAnchors) {
        const std::string& net = kv.first;
        const auto& pts = kv.second;
        const int nid = netIds[net];
        if (IsSimVdd(net)) {
            for (const auto& p : pts) {
                outBoard.traces.push_back({ p.x, p.y, p.x, vddY, 0.20f, EdaLayerId::TopCopper, nid });
                outBoard.vias.push_back({ p.x, vddY, 0.45f, 0.0f, nid });
            }
            continue;
        }
        if (IsSimGnd(net)) {
            for (const auto& p : pts) {
                outBoard.traces.push_back({ p.x, p.y, p.x, gndY, 0.20f, EdaLayerId::BottomCopper, nid });
                outBoard.vias.push_back({ p.x, gndY, 0.45f, 0.0f, nid });
            }
            continue;
        }
        for (size_t k = 1u; k < pts.size() && outBoard.traces.size() < 64000u; ++k) {
            const auto& a = pts[k - 1u];
            const auto& b = pts[k];
            outBoard.traces.push_back({ a.x, a.y, b.x, a.y, 0.20f, EdaLayerId::SchWire, nid });
            outBoard.traces.push_back({ b.x, a.y, b.x, b.y, 0.20f, EdaLayerId::SchWire, nid });
        }
        if (!pts.empty() && outBoard.labels.size() < 2048u) {
            outBoard.labels.push_back({ pts[0].x - 1.5f, pts[0].y + 0.6f, 0.72f, EdaLayerId::TopSilk, PathUtils::Utf8ToWide(net) });
        }
    }

    outBoard.netCount = netIds.size();
    wchar_t titleBuf[240] = {};
    swprintf_s(titleBuf, L"IRSIM Switch-Level Netlist (.sim%.36ls — %zu NMOS, %zu PMOS, %zu caps, %.0f cm-u)",
               techName.empty() ? L"" : (L" [" + PathUtils::Utf8ToWide(techName) + L"]").c_str(),
               nmosCnt, pmosCnt, capCount, unitCentiMicron);
    outBoard.formatTitle = titleBuf;
    FinalizeBoardBounds(outBoard);
    outBoard.valid = true;
    return true;
}

} // namespace Formats
