#pragma once
// CanFrameCommon.h — CAN and CAN FD frames and the view that shows a bus log
// Part of EdaFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailCan {

struct CanFrame {
    double timestamp = 0.0;
    uint16_t channel = 1;
    uint32_t canId = 0;
    bool extId = false;
    bool isFd = false;
    bool isTx = false;
    uint8_t dlcBytes = 0;
    uint8_t data[64] = {};
};

inline uint8_t CanFdDlcToBytes(uint8_t dlc) {
    static const uint8_t kLut[16] = { 0,1,2,3,4,5,6,7,8, 12,16,20,24,32,48,64 };
    return (dlc < 16) ? kLut[dlc] : std::min<uint8_t>(dlc, 64);
}

inline bool RenderCanFramesToBoard(const std::vector<CanFrame>& frames, const wchar_t* titlePrefix, ParsedEdaBoard& out) {
    if (frames.empty()) return false;
    out.kind = EdaDocKind::KiCadSch;

    double minT = frames[0].timestamp, maxT = frames[0].timestamp;
    std::map<uint32_t, std::vector<const CanFrame*>> byId;
    for (const auto& f : frames) {
        minT = std::min(minT, f.timestamp);
        maxT = std::max(maxT, f.timestamp);
        if (byId.size() < 16 || byId.count(f.canId)) {
            byId[f.canId].push_back(&f);
        }
    }

    double spanT = maxT - minT;
    bool singleInstant = (spanT < 1e-9);
    if (singleInstant) spanT = 0.001;

    wchar_t hdrTitle[192] = {};
    swprintf_s(hdrTitle, L"%s (%zu frames, %zu IDs, %.3f..%.3f s)",
        titlePrefix, frames.size(), byId.size(), minT, maxT);
    out.formatTitle = hdrTitle;

    const float plotX0 = -24.0f, plotW = 84.0f;
    int row = 0;
    for (const auto& kv : byId) {
        uint32_t canId = kv.first;
        const auto& vec = kv.second;
        float yBase = 24.0f - row * 9.0f;

        wchar_t idHex[32] = {};
        swprintf_s(idHex, vec[0]->extId ? L"0x%08X" : L"0x%03X", canId);

        EdaComponent3D node;
        node.refDes = idHex;
        node.value = std::to_wstring(vec.size()) + (vec[0]->isFd ? L" FD" : L" Rx/Tx");
        node.footprint = L"CAN_ID_CH" + std::to_wstring(vec[0]->channel);
        node.x = -36.0f;
        node.y = yBase;
        node.widthMm = 14.0f;
        node.lengthMm = 5.5f;
        node.heightMm = 1.4f;
        node.category = EdaPartCategory::IC_Package;
        out.components.push_back(node);
        DetailSiliconAndBusEda::AddRectOutline(out, node.x, node.y, node.widthMm, node.lengthMm, EdaLayerId::SchSymbol, 0.25f);
        out.labels.push_back({ node.x, yBase + 0.8f, 1.0f, EdaLayerId::SchLabel, node.refDes + L" (" + node.value + L")" });

        // Baseline rail
        out.traces.push_back({ plotX0, yBase - 2.6f, plotX0 + plotW, yBase - 2.6f, 0.12f, EdaLayerId::BottomSilk, 0 });

        EdaLayerId waveLayer = (row % 2 == 0) ? EdaLayerId::TopCopper : EdaLayerId::SchWire;
        float prevX = plotX0;
        float prevY = yBase - 2.2f;

        for (size_t fi = 0; fi < vec.size(); ++fi) {
            const CanFrame* f = vec[fi];
            float fx = singleInstant
                ? (plotX0 + (static_cast<float>(fi) / std::max<size_t>(1, vec.size())) * plotW)
                : (plotX0 + static_cast<float>((f->timestamp - minT) / spanT) * plotW);

            if (fx > prevX + 0.05f) {
                out.traces.push_back({ prevX, prevY, fx, prevY, 0.24f, waveLayer, row + 1 });
            }

            // Plot actual byte/bit transitions inside this frame burst
            float slotW = (vec.size() == 1) ? (plotW * 0.85f) : std::clamp(plotW / static_cast<float>(vec.size() * 2 + 2), 1.6f, 14.0f);
            int nBytes = std::max<int>(1, f->dlcBytes);
            float byteW = slotW / static_cast<float>(nBytes);
            float bx = fx;
            for (int b = 0; b < nBytes; ++b) {
                uint8_t byteVal = f->data[b];
                float levelY = (yBase - 2.2f) + (static_cast<float>(byteVal) / 255.0f) * 4.6f;
                out.traces.push_back({ bx, prevY, bx, levelY, 0.26f, EdaLayerId::TopSilk, row + 1 });
                out.traces.push_back({ bx, levelY, bx + byteW, levelY, 0.28f, waveLayer, row + 1 });
                prevY = levelY;
                bx += byteW;
            }
            prevX = std::min(plotX0 + plotW, bx);

            if (fi < 4) {
                wchar_t payTxt[48] = {};
                if (f->dlcBytes >= 2) {
                    swprintf_s(payTxt, L"t=%.4fs [%02X %02X..]", f->timestamp, f->data[0], f->data[1]);
                } else if (f->dlcBytes == 1) {
                    swprintf_s(payTxt, L"t=%.4fs [%02X]", f->timestamp, f->data[0]);
                } else {
                    swprintf_s(payTxt, L"t=%.4fs [DLC0]", f->timestamp);
                }
                out.labels.push_back({ fx + 4.0f, yBase + 2.9f, 0.85f, EdaLayerId::SchLabel, payTxt });
            }
        }
        if (prevX < plotX0 + plotW) {
            out.traces.push_back({ prevX, prevY, plotX0 + plotW, prevY, 0.22f, waveLayer, row + 1 });
        }
        ++row;
    }

    DetailSiliconAndBusEda::AddRectOutline(out, plotX0 + plotW * 0.5f, 24.0f - (row - 1) * 4.5f, plotW + 4.0f, row * 9.0f + 4.0f, EdaLayerId::EdgeCuts, 0.32f);
    out.netCount = byId.size();
    return true;
}

} // namespace DetailCan

} // namespace Formats
