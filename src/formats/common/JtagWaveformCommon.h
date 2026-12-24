#pragma once
// JtagWaveformCommon.h — JTAG TAP tracking and the four-lane waveform view with its graticule
// Part of EdaFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailIndustrialAndWaveEda {

using ::Explorer2::ByteIO::RdU16LE;
using ::Explorer2::ByteIO::RdU32LE;
using ::Explorer2::ByteIO::RdU64LE;
using ::Explorer2::ByteIO::RdU16BE;
using ::Explorer2::ByteIO::RdU32BE;

struct JtagBitCycle {
    uint8_t tms = 0;
    uint8_t tdi = 0;
    uint8_t tdo = 0;
    bool hasTdo = false;
};

struct JtagTapTracker {
    static constexpr size_t kMaxVisualCycles = 96;
    // IEEE 1149.1 TAP next-state table indexed by XAPP503 state encoding (0x00..0x0F) and TMS (0 or 1)
    static constexpr uint8_t kNextTap[16][2] = {
        { 0x01, 0x00 }, // 0x00 Test-Logic-Reset
        { 0x01, 0x02 }, // 0x01 Run-Test/Idle
        { 0x03, 0x09 }, // 0x02 Select-DR-Scan
        { 0x04, 0x05 }, // 0x03 Capture-DR
        { 0x04, 0x05 }, // 0x04 Shift-DR
        { 0x06, 0x08 }, // 0x05 Exit1-DR
        { 0x06, 0x07 }, // 0x06 Pause-DR
        { 0x04, 0x08 }, // 0x07 Exit2-DR
        { 0x01, 0x02 }, // 0x08 Update-DR
        { 0x0A, 0x00 }, // 0x09 Select-IR-Scan
        { 0x0B, 0x0C }, // 0x0A Capture-IR
        { 0x0B, 0x0C }, // 0x0B Shift-IR
        { 0x0D, 0x0F }, // 0x0C Exit1-IR
        { 0x0D, 0x0E }, // 0x0D Pause-IR
        { 0x0B, 0x0F }, // 0x0E Exit2-IR
        { 0x01, 0x02 }, // 0x0F Update-IR
    };

    uint8_t curState = 0x00;
    std::vector<JtagBitCycle> cycles;

    void PushClock(uint8_t tms, uint8_t tdi = 0, uint8_t tdo = 0, bool hasTdo = false) {
        if (cycles.size() < kMaxVisualCycles) {
            cycles.push_back({ static_cast<uint8_t>(tms & 1u), static_cast<uint8_t>(tdi & 1u), static_cast<uint8_t>(tdo & 1u), hasTdo });
        }
        if (curState < 16u) {
            curState = kNextTap[curState][tms & 1u];
        }
    }

    void StepTo(uint8_t target, bool forceClockIfSame) {
        if (target > 0x0Fu) return;
        if (curState == target) {
            if (forceClockIfSame) {
                if (target == 0x00u) PushClock(1);
                else if (target == 0x01u || target == 0x04u || target == 0x06u || target == 0x0Bu || target == 0x0Du) PushClock(0);
            }
            return;
        }
        int prevSt[16];
        uint8_t prevTms[16] = {};
        for (int i = 0; i < 16; ++i) prevSt[i] = -1;
        uint8_t q[16] = {};
        int qh = 0, qt = 0;
        q[qt++] = curState;
        prevSt[curState] = static_cast<int>(curState);
        while (qh < qt) {
            uint8_t u = q[qh++];
            if (u == target) break;
            for (uint8_t tms = 0; tms <= 1u; ++tms) {
                uint8_t v = kNextTap[u][tms];
                if (prevSt[v] < 0) {
                    prevSt[v] = static_cast<int>(u);
                    prevTms[v] = tms;
                    q[qt++] = v;
                }
            }
        }
        if (prevSt[target] < 0) return;
        uint8_t path[16] = {};
        int plen = 0;
        uint8_t cur = target;
        while (cur != curState && plen < 16) {
            path[plen++] = prevTms[cur];
            cur = static_cast<uint8_t>(prevSt[cur]);
        }
        for (int i = plen - 1; i >= 0; --i) {
            PushClock(path[i]);
        }
    }

    void EmitIdleClocks(uint32_t count, uint8_t waitState = 0x01u) {
        StepTo(waitState, false);
        uint32_t vis = std::min<uint32_t>(count, 8u);
        uint8_t holdTms = (waitState == 0x00u) ? 1u : 0u;
        for (uint32_t i = 0; i < vis; ++i) {
            PushClock(holdTms);
        }
    }

    void ShiftBytesBE(
        uint8_t shiftState,
        uint8_t endState,
        uint32_t numBits,
        const uint8_t* tdiBytes,
        const uint8_t* tdoBytes,
        const std::vector<uint8_t>* tdoMask,
        bool exitOnLast)
    {
        if (numBits == 0u) return;
        StepTo(shiftState, false);
        const size_t nb = (static_cast<size_t>(numBits) + 7u) / 8u;
        const uint32_t emitLimit = (cycles.size() < kMaxVisualCycles)
            ? static_cast<uint32_t>(std::min<size_t>(static_cast<size_t>(numBits), kMaxVisualCycles - cycles.size()))
            : 0u;

        for (uint32_t b = 0; b < emitLimit; ++b) {
            bool isLast = exitOnLast && (b + 1u == numBits);
            size_t byteIdx = nb - 1u - static_cast<size_t>(b / 8u);
            int bitShift = static_cast<int>(b & 7u);
            uint8_t tdiBit = (tdiBytes != nullptr) ? static_cast<uint8_t>((tdiBytes[byteIdx] >> bitShift) & 1u) : 0u;
            bool careTdo = (tdoBytes != nullptr);
            if (careTdo && tdoMask != nullptr && tdoMask->size() == nb) {
                careTdo = ((((*tdoMask)[byteIdx] >> bitShift) & 1u) != 0u);
            }
            uint8_t tdoBit = (tdoBytes != nullptr) ? static_cast<uint8_t>((tdoBytes[byteIdx] >> bitShift) & 1u) : 0u;
            cycles.push_back({ static_cast<uint8_t>(isLast ? 1u : 0u), tdiBit, tdoBit, careTdo });
        }

        if (exitOnLast) {
            curState = kNextTap[shiftState][1];
            StepTo(endState, false);
        } else {
            curState = shiftState;
        }
    }
};

inline void DrawGraticule(ParsedEdaBoard& out, float x0, float y0, float w, float h, int nx = 10, int ny = 8) {
    DetailSiliconAndBusEda::AddRectOutline(out, x0 + w * 0.5f, y0 + h * 0.5f, w, h, EdaLayerId::EdgeCuts, 0.35f);
    for (int i = 1; i < nx; ++i) {
        float x = x0 + (w * i) / nx;
        out.traces.push_back({ x, y0, x, y0 + h, 0.08f, EdaLayerId::BottomSilk, 0 });
    }
    for (int j = 1; j < ny; ++j) {
        float y = y0 + (h * j) / ny;
        out.traces.push_back({ x0, y, x0 + w, y, 0.08f, EdaLayerId::BottomSilk, 0 });
    }
}

inline void RenderJtag4LaneWaveforms(
    ParsedEdaBoard& out,
    const std::vector<JtagBitCycle>& cycles,
    const std::wstring& summaryLabel)
{
    DrawGraticule(out, -40.0f, -20.0f, 80.0f, 40.0f, 16, 4);
    out.labels.push_back({ -46.5f,  14.0f, 1.15f, EdaLayerId::TopSilk, L"TCK" });
    out.labels.push_back({ -46.5f,   5.0f, 1.15f, EdaLayerId::TopSilk, L"TMS" });
    out.labels.push_back({ -46.5f,  -5.0f, 1.15f, EdaLayerId::TopSilk, L"TDI" });
    out.labels.push_back({ -46.5f, -14.0f, 1.15f, EdaLayerId::TopSilk, L"TDO" });
    if (!summaryLabel.empty()) {
        out.labels.push_back({ -39.0f, 21.6f, 1.05f, EdaLayerId::TopSilk, summaryLabel });
    }

    const int n = static_cast<int>(std::min<size_t>(cycles.size(), JtagTapTracker::kMaxVisualCycles));
    if (n <= 0) return;
    const float step = 76.0f / static_cast<float>(n);

    for (int i = 0; i < n; ++i) {
        const float x0 = -38.0f + static_cast<float>(i) * step;
        const float xm = x0 + step * 0.5f;
        const float x1 = x0 + step;

        // Lane 1: TCK clock pulse
        out.traces.push_back({ x0, 12.2f, x0, 15.8f, 0.22f, EdaLayerId::TopSilk, 1 });
        out.traces.push_back({ x0, 15.8f, xm, 15.8f, 0.22f, EdaLayerId::TopSilk, 1 });
        out.traces.push_back({ xm, 15.8f, xm, 12.2f, 0.22f, EdaLayerId::TopSilk, 1 });
        out.traces.push_back({ xm, 12.2f, x1, 12.2f, 0.22f, EdaLayerId::TopSilk, 1 });

        // Lane 2: TMS state control
        const float yTms = cycles[static_cast<size_t>(i)].tms ? 6.8f : 3.2f;
        if (i > 0) {
            const float yPrev = cycles[static_cast<size_t>(i - 1)].tms ? 6.8f : 3.2f;
            if (yPrev != yTms) out.traces.push_back({ x0, yPrev, x0, yTms, 0.28f, EdaLayerId::InnerCopper, 2 });
        }
        out.traces.push_back({ x0, yTms, x1, yTms, 0.28f, EdaLayerId::InnerCopper, 2 });

        // Lane 3: TDI scan-in data
        const float yTdi = cycles[static_cast<size_t>(i)].tdi ? -3.2f : -6.8f;
        if (i > 0) {
            const float yPrev = cycles[static_cast<size_t>(i - 1)].tdi ? -3.2f : -6.8f;
            if (yPrev != yTdi) out.traces.push_back({ x0, yPrev, x0, yTdi, 0.28f, EdaLayerId::TopCopper, 3 });
        }
        out.traces.push_back({ x0, yTdi, x1, yTdi, 0.28f, EdaLayerId::TopCopper, 3 });

        // Lane 4: TDO expected scan-out (high/low when care bit active, mid-rail high-Z when masked/unused)
        const auto& cyc = cycles[static_cast<size_t>(i)];
        const float yTdo = cyc.hasTdo ? (cyc.tdo ? -12.2f : -15.8f) : -14.0f;
        const float wTdo = cyc.hasTdo ? 0.28f : 0.14f;
        if (i > 0) {
            const auto& prevCyc = cycles[static_cast<size_t>(i - 1)];
            const float yPrev = prevCyc.hasTdo ? (prevCyc.tdo ? -12.2f : -15.8f) : -14.0f;
            if (yPrev != yTdo) out.traces.push_back({ x0, yPrev, x0, yTdo, 0.24f, EdaLayerId::BottomCopper, 4 });
        }
        out.traces.push_back({ x0, yTdo, x1, yTdo, wTdo, EdaLayerId::BottomCopper, 4 });
    }
    out.netCount = 4;
}

} // namespace DetailIndustrialAndWaveEda
} // namespace Formats
