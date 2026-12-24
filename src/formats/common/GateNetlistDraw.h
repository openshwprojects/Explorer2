#pragma once
// GateNetlistDraw.h — A gate-level netlist laid out and drawn as a graph
// Part of EdaFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailGateAndDaqEda {

struct GatePinConn {
    std::string pinName;
    std::string netName;
    bool isOutput = false;
    bool inverted = false;
};

struct GateNode {
    std::string instName;
    std::string cellType;
    bool isPrimaryIn = false;
    bool isPrimaryOut = false;
    bool isSeq = false;
    std::vector<GatePinConn> pins;
    int level = 0;
    float x = 0.0f, y = 0.0f;
    float w = 8.0f, h = 5.0f;
};

inline bool RenderGateDagToBoard(
    const std::wstring& title,
    std::vector<GateNode>& nodes,
    ParsedEdaBoard& out)
{
    if (nodes.empty()) return false;
    const size_t n = std::min<size_t>(nodes.size(), 512);
    nodes.resize(n);

    // Map netName -> driver node index
    std::unordered_map<std::string, size_t> netDriver;
    std::set<std::string> allNets;
    for (size_t i = 0; i < n; ++i) {
        if (nodes[i].isPrimaryIn) {
            for (const auto& p : nodes[i].pins) {
                if (!p.netName.empty()) { netDriver[p.netName] = i; allNets.insert(p.netName); }
            }
        } else {
            for (const auto& p : nodes[i].pins) {
                if (!p.netName.empty()) allNets.insert(p.netName);
                if (p.isOutput && !p.netName.empty()) netDriver[p.netName] = i;
            }
        }
    }

    // Compute topological rank (cycle-safe memoized DFS; sequential latches/FFs break combinational feedback loops)
    std::vector<int> rankState(n, 0); // 0=unvisited, 1=visiting, 2=done
    auto computeRank = [&](auto& self, size_t u) -> int {
        if (rankState[u] == 2) return nodes[u].level;
        if (rankState[u] == 1) return 0; // Feedback loop broken
        rankState[u] = 1;
        if (nodes[u].isPrimaryIn) {
            nodes[u].level = 0;
        } else {
            int maxPred = 0;
            bool anyPred = false;
            for (const auto& p : nodes[u].pins) {
                if (p.isOutput) continue;
                auto it = netDriver.find(p.netName);
                if (it != netDriver.end() && it->second != u) {
                    anyPred = true;
                    // Sequential elements placed after combinational inputs unless feedback
                    int pr = (nodes[it->second].isSeq && nodes[u].isSeq) ? 0 : self(self, it->second);
                    maxPred = std::max(maxPred, pr);
                }
            }
            nodes[u].level = anyPred ? (maxPred + 1) : (nodes[u].isSeq ? 1 : 1);
        }
        rankState[u] = 2;
        return nodes[u].level;
    };

    int maxCombLevel = 1;
    for (size_t i = 0; i < n; ++i) {
        if (!nodes[i].isPrimaryOut) {
            maxCombLevel = std::max(maxCombLevel, computeRank(computeRank, i));
        }
    }
    for (size_t i = 0; i < n; ++i) {
        if (nodes[i].isPrimaryOut) {
            nodes[i].level = maxCombLevel + 1;
        }
    }

    // Group by level column and position vertically
    std::map<int, std::vector<size_t>> cols;
    for (size_t i = 0; i < n; ++i) cols[nodes[i].level].push_back(i);

    const float kColSpacing = 24.0f;
    const float kRowSpacing = 9.5f;
    for (auto& kv : cols) {
        auto& vec = kv.second;
        // Barycenter sort using fanin Y positions from earlier columns
        if (kv.first > 0) {
            std::stable_sort(vec.begin(), vec.end(), [&](size_t a, size_t b) {
                auto avgInY = [&](size_t idx) -> float {
                    float sum = 0.0f; int cnt = 0;
                    for (const auto& p : nodes[idx].pins) {
                        if (p.isOutput) continue;
                        auto it = netDriver.find(p.netName);
                        if (it != netDriver.end() && nodes[it->second].level < kv.first) {
                            sum += nodes[it->second].y; ++cnt;
                        }
                    }
                    return cnt > 0 ? (sum / static_cast<float>(cnt)) : 0.0f;
                };
                return avgInY(a) > avgInY(b);
            });
        }
        float totalH = static_cast<float>(vec.size() - 1) * kRowSpacing;
        for (size_t ri = 0; ri < vec.size(); ++ri) {
            GateNode& gn = nodes[vec[ri]];
            gn.x = static_cast<float>(kv.first) * kColSpacing;
            gn.y = totalH * 0.5f - static_cast<float>(ri) * kRowSpacing;
            size_t inCnt = 0, outCnt = 0;
            for (const auto& p : gn.pins) { if (p.isOutput) ++outCnt; else ++inCnt; }
            gn.w = (gn.isPrimaryIn || gn.isPrimaryOut) ? 5.0f : 9.0f;
            gn.h = (gn.isPrimaryIn || gn.isPrimaryOut) ? 2.4f : std::max(4.8f, static_cast<float>(std::max(inCnt, outCnt)) * 2.0f + 1.4f);
        }
    }

    out.kind = EdaDocKind::KiCadSch;
    out.formatTitle = title;

    // Record exact pin world positions per (netName) -> driver pt + sink pts
    struct PinAnchor { float x, y; int netId; };
    std::unordered_map<std::string, PinAnchor> driverPt;
    std::unordered_map<std::string, std::vector<PinAnchor>> sinkPts;
    std::unordered_map<std::string, int> netIdLookup;
    int nextNetId = 1;
    for (const auto& nm : allNets) netIdLookup[nm] = nextNetId++;

    for (size_t i = 0; i < n; ++i) {
        const GateNode& gn = nodes[i];
        float hw = gn.w * 0.5f, hh = gn.h * 0.5f;

        if (gn.isPrimaryIn) {
            // Input port chevron
            out.traces.push_back({ gn.x - hw, gn.y - hh, gn.x + hw * 0.5f, gn.y - hh, 0.24f, EdaLayerId::SchSymbol, 0 });
            out.traces.push_back({ gn.x + hw * 0.5f, gn.y - hh, gn.x + hw, gn.y, 0.24f, EdaLayerId::SchSymbol, 0 });
            out.traces.push_back({ gn.x + hw, gn.y, gn.x + hw * 0.5f, gn.y + hh, 0.24f, EdaLayerId::SchSymbol, 0 });
            out.traces.push_back({ gn.x + hw * 0.5f, gn.y + hh, gn.x - hw, gn.y + hh, 0.24f, EdaLayerId::SchSymbol, 0 });
            out.traces.push_back({ gn.x - hw, gn.y + hh, gn.x - hw, gn.y - hh, 0.24f, EdaLayerId::SchSymbol, 0 });
            out.labels.push_back({ gn.x - hw + 0.4f, gn.y - 0.3f, 0.85f, EdaLayerId::SchLabel, PathUtils::Utf8ToWide(gn.instName) });
            if (!gn.pins.empty()) {
                int nid = netIdLookup[gn.pins[0].netName];
                driverPt[gn.pins[0].netName] = { gn.x + hw, gn.y, nid };
                out.pads.push_back({ gn.x + hw, gn.y, 0.55f, 0.55f, 0, 0, 0, EdaLayerId::SchSymbol, PathUtils::Utf8ToWide(gn.instName), L"" });
            }
            continue;
        }
        if (gn.isPrimaryOut) {
            out.traces.push_back({ gn.x - hw, gn.y, gn.x - hw * 0.5f, gn.y - hh, 0.24f, EdaLayerId::SchSymbol, 0 });
            out.traces.push_back({ gn.x - hw * 0.5f, gn.y - hh, gn.x + hw, gn.y - hh, 0.24f, EdaLayerId::SchSymbol, 0 });
            out.traces.push_back({ gn.x + hw, gn.y - hh, gn.x + hw, gn.y + hh, 0.24f, EdaLayerId::SchSymbol, 0 });
            out.traces.push_back({ gn.x + hw, gn.y + hh, gn.x - hw * 0.5f, gn.y + hh, 0.24f, EdaLayerId::SchSymbol, 0 });
            out.traces.push_back({ gn.x - hw * 0.5f, gn.y + hh, gn.x - hw, gn.y, 0.24f, EdaLayerId::SchSymbol, 0 });
            out.labels.push_back({ gn.x - hw * 0.3f, gn.y - 0.3f, 0.85f, EdaLayerId::SchLabel, PathUtils::Utf8ToWide(gn.instName) });
            if (!gn.pins.empty()) {
                int nid = netIdLookup[gn.pins[0].netName];
                sinkPts[gn.pins[0].netName].push_back({ gn.x - hw, gn.y, nid });
                out.pads.push_back({ gn.x - hw, gn.y, 0.55f, 0.55f, 0, 0, 0, EdaLayerId::SchSymbol, PathUtils::Utf8ToWide(gn.instName), L"" });
            }
            continue;
        }

        // Logic gate / DFF / standard cell block
        out.traces.push_back({ gn.x - hw, gn.y - hh, gn.x + hw, gn.y - hh, 0.28f, EdaLayerId::SchSymbol, 0 });
        out.traces.push_back({ gn.x + hw, gn.y - hh, gn.x + hw, gn.y + hh, 0.28f, EdaLayerId::SchSymbol, 0 });
        out.traces.push_back({ gn.x + hw, gn.y + hh, gn.x - hw, gn.y + hh, 0.28f, EdaLayerId::SchSymbol, 0 });
        out.traces.push_back({ gn.x - hw, gn.y + hh, gn.x - hw, gn.y - hh, 0.28f, EdaLayerId::SchSymbol, 0 });
        if (gn.isSeq) {
            // IEEE clock '>' wedge on bottom-left of sequential DFF/Latch
            out.traces.push_back({ gn.x - hw, gn.y - hh + 0.6f, gn.x - hw + 1.1f, gn.y - hh + 1.2f, 0.22f, EdaLayerId::SchSymbol, 0 });
            out.traces.push_back({ gn.x - hw + 1.1f, gn.y - hh + 1.2f, gn.x - hw, gn.y - hh + 1.8f, 0.22f, EdaLayerId::SchSymbol, 0 });
        }

        std::vector<const GatePinConn*> ins, outs;
        for (const auto& p : gn.pins) {
            if (p.isOutput) outs.push_back(&p);
            else ins.push_back(&p);
        }
        for (size_t pi = 0; pi < ins.size(); ++pi) {
            float py = gn.y + hh - (gn.h / static_cast<float>(ins.size() + 1)) * static_cast<float>(pi + 1);
            float tipX = gn.x - hw - 1.6f;
            if (ins[pi]->inverted) {
                out.circles.push_back({ gn.x - hw - 0.45f, py, 0.42f, 0.20f, false, EdaLayerId::SchSymbol });
                out.traces.push_back({ tipX, py, gn.x - hw - 0.9f, py, 0.22f, EdaLayerId::SchSymbol, 0 });
            } else {
                out.traces.push_back({ tipX, py, gn.x - hw, py, 0.22f, EdaLayerId::SchSymbol, 0 });
            }
            out.pads.push_back({ tipX, py, 0.55f, 0.55f, 0, 0, 0, EdaLayerId::SchSymbol, PathUtils::Utf8ToWide(ins[pi]->pinName), PathUtils::Utf8ToWide(ins[pi]->netName) });
            if (!ins[pi]->netName.empty()) {
                sinkPts[ins[pi]->netName].push_back({ tipX, py, netIdLookup[ins[pi]->netName] });
            }
        }
        for (size_t po = 0; po < outs.size(); ++po) {
            float py = gn.y + hh - (gn.h / static_cast<float>(outs.size() + 1)) * static_cast<float>(po + 1);
            float tipX = gn.x + hw + 1.6f;
            out.traces.push_back({ gn.x + hw, py, tipX, py, 0.22f, EdaLayerId::SchSymbol, 0 });
            out.pads.push_back({ tipX, py, 0.55f, 0.55f, 0, 0, 0, EdaLayerId::SchSymbol, PathUtils::Utf8ToWide(outs[po]->pinName), PathUtils::Utf8ToWide(outs[po]->netName) });
            if (!outs[po]->netName.empty()) {
                driverPt[outs[po]->netName] = { tipX, py, netIdLookup[outs[po]->netName] };
            }
        }

        EdaComponent3D comp;
        comp.refDes = PathUtils::Utf8ToWide(gn.instName);
        comp.value = PathUtils::Utf8ToWide(gn.cellType);
        comp.footprint = PathUtils::Utf8ToWide(gn.cellType);
        comp.x = gn.x; comp.y = gn.y;
        comp.widthMm = gn.w; comp.lengthMm = gn.h; comp.heightMm = 1.2f;
        comp.pinCount = std::max(2, static_cast<int>(gn.pins.size()));
        comp.category = EdaPartCategory::IC_Package;
        out.labels.push_back({ gn.x - hw + 0.5f, gn.y + 0.3f, 0.80f, EdaLayerId::SchLabel, comp.refDes });
        out.labels.push_back({ gn.x - hw + 0.5f, gn.y - 0.9f, 0.72f, EdaLayerId::TopSilk, comp.value });
        out.components.push_back(std::move(comp));
    }

    // Route Manhattan orthogonal net wires from driver to each sink
    size_t wireIdx = 0;
    for (const auto& kv : sinkPts) {
        auto itDrv = driverPt.find(kv.first);
        if (itDrv == driverPt.end()) continue;
        const PinAnchor& src = itDrv->second;
        float channelJog = static_cast<float>((wireIdx % 7) - 3) * 0.65f;
        ++wireIdx;
        for (const auto& dst : kv.second) {
            if (out.traces.size() + 3 > 120000) break;
            float midX = (src.x + dst.x) * 0.5f + channelJog;
            if (dst.x <= src.x) {
                // Feedback wire routed over top/bottom channel
                float loopY = std::max(src.y, dst.y) + 4.2f + std::fabs(channelJog);
                out.traces.push_back({ src.x, src.y, src.x + 1.5f, src.y, 0.20f, EdaLayerId::SchWire, src.netId });
                out.traces.push_back({ src.x + 1.5f, src.y, src.x + 1.5f, loopY, 0.20f, EdaLayerId::SchWire, src.netId });
                out.traces.push_back({ src.x + 1.5f, loopY, dst.x - 1.5f, loopY, 0.20f, EdaLayerId::SchWire, src.netId });
                out.traces.push_back({ dst.x - 1.5f, loopY, dst.x - 1.5f, dst.y, 0.20f, EdaLayerId::SchWire, src.netId });
                out.traces.push_back({ dst.x - 1.5f, dst.y, dst.x, dst.y, 0.20f, EdaLayerId::SchWire, src.netId });
            } else {
                out.traces.push_back({ src.x, src.y, midX, src.y, 0.22f, EdaLayerId::SchWire, src.netId });
                out.traces.push_back({ midX, src.y, midX, dst.y, 0.22f, EdaLayerId::SchWire, src.netId });
                out.traces.push_back({ midX, dst.y, dst.x, dst.y, 0.22f, EdaLayerId::SchWire, src.netId });
            }
        }
        if (kv.second.size() >= 2 && out.vias.size() < 20000) {
            out.vias.push_back({ src.x + (kv.second[0].x - src.x) * 0.5f + channelJog, src.y, 0.55f, 0.0f, src.netId });
        }
    }

    out.netCount = std::max<size_t>(1, allNets.size());
    return !out.traces.empty();
}

inline std::string EdifIdName(const DetailSpecctra::SNode& n) {
    if (!n.isList) return n.atom;
    if (n.list.size() >= 3 && !n.list[0].isList) {
        std::string k = n.list[0].atom;
        for (char& c : k) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (k == "rename") return n.list[2].isList ? n.list[1].atom : n.list[2].atom;
        if (k == "member" && !n.list[1].isList && !n.list[2].isList) return n.list[1].atom + "[" + n.list[2].atom + "]";
    }
    return (!n.list.empty() && !n.list[0].isList) ? n.list[0].atom : "";
}

inline std::string LowerAsciiCopy(std::string_view sv) { return ::Explorer2::PathUtils::ToLowerAscii(sv); }

} // namespace DetailGateAndDaqEda

} // namespace Formats
