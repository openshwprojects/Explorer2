#pragma once
// WaveSignalBoard.h — Decoded waveform signals drawn as traces
// Part of EdaFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailHwBin {

struct DecodedWaveSignal {
    std::wstring name;
    int bitWidth = 1;
    bool isReal = false;
    std::vector<std::pair<uint64_t, std::string>> changes; // (timestamp, state e.g. "0", "1", "x", "z", or multi-bit)
    std::vector<std::pair<uint64_t, double>> realChanges;  // (timestamp, IEEE-754 double for FST_VT_REAL)
};

inline bool RenderWaveSignalsToBoard(
    const std::vector<DecodedWaveSignal>& sigs,
    uint64_t startTime,
    uint64_t endTime,
    const std::wstring& title,
    ParsedEdaBoard& out)
{
    if (sigs.empty()) return false;
    out.kind = EdaDocKind::KiCadSch;
    out.formatTitle = title;

    uint64_t minT = startTime, maxT = endTime;
    for (const auto& s : sigs) {
        for (const auto& c : s.changes) {
            if (c.first < minT) minT = c.first;
            if (c.first > maxT) maxT = c.first;
        }
        for (const auto& rc : s.realChanges) {
            if (rc.first < minT) minT = rc.first;
            if (rc.first > maxT) maxT = rc.first;
        }
    }
    double spanT = (maxT > minT) ? static_cast<double>(maxT - minT) : 100.0;
    const float x0 = -24.0f, plotW = 84.0f;
    size_t maxRows = std::min<size_t>(sigs.size(), 24);

    for (size_t r = 0; r < maxRows; ++r) {
        const auto& s = sigs[r];
        float yMid = 24.0f - static_cast<float>(r) * 7.5f;
        EdaLayerId lid = (r % 2 == 0) ? EdaLayerId::TopCopper : EdaLayerId::SchWire;

        if (s.isReal) {
            double rMin = 1e300, rMax = -1e300;
            for (const auto& rc : s.realChanges) {
                if (std::isfinite(rc.second)) {
                    rMin = std::min(rMin, rc.second);
                    rMax = std::max(rMax, rc.second);
                }
            }
            if (rMin > rMax) { rMin = -1.0; rMax = 1.0; }
            double rSpan = (rMax - rMin > 1e-12) ? (rMax - rMin) : 1.0;

            wchar_t realLbl[160] = {};
            swprintf_s(realLbl, L"%.80s [%.3g..%.3g]", s.name.c_str(), rMin, rMax);
            out.labels.push_back({ -36.0f, yMid, 1.05f, EdaLayerId::SchLabel, realLbl });

            if (s.realChanges.empty()) {
                out.traces.push_back({ x0, yMid, x0 + plotW, yMid, 0.24f, lid, static_cast<int>(r + 1) });
                continue;
            }
            auto realToY = [&](double v) -> float {
                if (!std::isfinite(v)) return yMid;
                float norm = (rMax - rMin > 1e-12) ? static_cast<float>((v - rMin) / rSpan) : 0.5f;
                return (yMid - 2.3f) + std::clamp(norm, 0.0f, 1.0f) * 4.6f;
            };
            float prevX = x0;
            float prevY = realToY(s.realChanges[0].second);
            for (size_t ci = 0; ci < s.realChanges.size(); ++ci) {
                float cx = x0 + static_cast<float>((static_cast<double>(s.realChanges[ci].first - minT) / spanT)) * plotW;
                cx = std::clamp(cx, x0, x0 + plotW);
                float newY = realToY(s.realChanges[ci].second);
                if (ci > 0) {
                    out.traces.push_back({ prevX, prevY, cx, newY, 0.30f, EdaLayerId::InnerCopper, static_cast<int>(r + 1) });
                } else if (cx > prevX + 0.01f) {
                    out.traces.push_back({ prevX, prevY, cx, prevY, 0.28f, EdaLayerId::InnerCopper, static_cast<int>(r + 1) });
                }
                prevX = cx;
                prevY = newY;
            }
            if (prevX < x0 + plotW) {
                out.traces.push_back({ prevX, prevY, x0 + plotW, prevY, 0.28f, EdaLayerId::InnerCopper, static_cast<int>(r + 1) });
            }
            continue;
        }

        out.labels.push_back({ -36.0f, yMid, 1.05f, EdaLayerId::SchLabel, s.name });
        auto stateToLevel = [&](const std::string& st) -> float {
            if (st.empty()) return yMid - 2.0f;
            if (s.bitWidth == 1 && st.size() == 1) {
                char ch = st[0];
                if (ch == '1' || ch == 'H' || ch == 'h') return yMid + 2.2f;
                if (ch == '0' || ch == 'L' || ch == 'l') return yMid - 2.2f;
                return yMid; // 'X', 'Z', 'U', 'W'
            }
            // Multi-bit bus: map binary value to analog/stepped height + draw bus transition diamond
            uint32_t v = 0;
            for (char ch : st) {
                v = (v << 1) | ((ch == '1' || ch == 'H' || ch == 'h') ? 1u : 0u);
            }
            uint32_t maxV = (s.bitWidth >= 16) ? 65535u : ((1u << std::clamp(s.bitWidth, 1, 16)) - 1u);
            float norm = (maxV > 0) ? (static_cast<float>(v & maxV) / static_cast<float>(maxV)) : 0.0f;
            return (yMid - 2.2f) + norm * 4.4f;
        };

        if (s.changes.empty()) {
            out.traces.push_back({ x0, yMid - 2.2f, x0 + plotW, yMid - 2.2f, 0.24f, lid, static_cast<int>(r + 1) });
            continue;
        }

        float prevX = x0;
        float prevY = stateToLevel(s.changes[0].second);
        for (size_t ci = 0; ci < s.changes.size(); ++ci) {
            uint64_t t = s.changes[ci].first;
            float cx = x0 + static_cast<float>((static_cast<double>(t - minT) / spanT)) * plotW;
            cx = std::clamp(cx, x0, x0 + plotW);
            float newY = stateToLevel(s.changes[ci].second);
            if (cx > prevX + 0.01f) {
                out.traces.push_back({ prevX, prevY, cx, prevY, 0.28f, lid, static_cast<int>(r + 1) });
            }
            if (ci > 0 && std::fabs(newY - prevY) > 0.01f) {
                out.traces.push_back({ cx, prevY, cx, newY, 0.28f, EdaLayerId::TopSilk, static_cast<int>(r + 1) });
            }
            if (s.bitWidth > 1 && ci < 8) {
                uint32_t v = 0;
                for (char ch : s.changes[ci].second) v = (v << 1) | ((ch == '1') ? 1u : 0u);
                wchar_t busHex[24] = {};
                swprintf_s(busHex, L"0x%X", v);
                out.labels.push_back({ cx + 2.0f, yMid + 2.6f, 0.8f, EdaLayerId::TopSilk, busHex });
            }
            prevX = cx;
            prevY = newY;
        }
        if (prevX < x0 + plotW) {
            out.traces.push_back({ prevX, prevY, x0 + plotW, prevY, 0.28f, lid, static_cast<int>(r + 1) });
        }
    }

    DetailSiliconAndBusEda::AddRectOutline(out, x0 + plotW * 0.5f, 24.0f - static_cast<float>(maxRows - 1) * 3.75f,
        plotW + 4.0f, static_cast<float>(maxRows) * 7.5f + 4.0f, EdaLayerId::EdgeCuts, 0.30f);
    out.netCount = sigs.size();
    return !out.traces.empty();
}

} // namespace DetailHwBin

} // namespace Formats
