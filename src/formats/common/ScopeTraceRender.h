#pragma once
// ScopeTraceRender.h — One oscilloscope trace drawn on a graticule
// Part of EdaFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailIndustrialAndWaveEda {

inline bool RenderSingleScopeTrace(
    ParsedEdaBoard& out,
    const std::vector<float>& samples,
    const std::wstring& fmtTitle,
    const std::wstring& metaLabel)
{
        if (samples.size() < 2) return false;

        out.kind = EdaDocKind::KiCadSch;
        out.formatTitle = fmtTitle;
        DrawGraticule(out, -40.0f, -25.0f, 80.0f, 50.0f, 10, 8);

        float mn = samples[0], mx = samples[0];
        for (float v : samples) { mn = std::min(mn, v); mx = std::max(mx, v); }
        float span = std::max(1e-6f, mx - mn);

        // Zero-volt ground reference indicator on graticule
        float yZeroLine = std::clamp(-20.0f + ((0.0f - mn) / span) * 40.0f, -24.0f, 24.0f);
        out.traces.push_back({ -40.0f, yZeroLine, -38.5f, yZeroLine, 0.28f, EdaLayerId::InnerCopper, 2 });

        for (size_t i = 1; i < samples.size(); ++i) {
            float x0 = -39.0f + (static_cast<float>(i - 1) / static_cast<float>(samples.size() - 1)) * 78.0f;
            float x1 = -39.0f + (static_cast<float>(i)     / static_cast<float>(samples.size() - 1)) * 78.0f;
            float y0 = -20.0f + ((samples[i - 1] - mn) / span) * 40.0f;
            float y1 = -20.0f + ((samples[i]     - mn) / span) * 40.0f;
            out.traces.push_back({ x0, y0, x1, y1, 0.30f, EdaLayerId::TopCopper, 1 });
        }
        out.labels.push_back({ -39.0f, 26.8f, 1.15f, EdaLayerId::TopSilk, metaLabel });
        return true;
}

} // namespace DetailIndustrialAndWaveEda
} // namespace Formats
