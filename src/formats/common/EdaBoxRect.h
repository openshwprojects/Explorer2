#pragma once
// EdaBoxRect.h — A rectangle outline as four traces
// Part of EdaFormatCommon.h, which includes it in order; not included on its own.

inline void DrawEdaBoxRect(ParsedEdaBoard& out, float x0, float y0, float x1, float y1, float strokeW, EdaLayerId lid, int netId = 0) {
    out.traces.push_back({ x0, y0, x1, y0, strokeW, lid, netId });
    out.traces.push_back({ x1, y0, x1, y1, strokeW, lid, netId });
    out.traces.push_back({ x1, y1, x0, y1, strokeW, lid, netId });
    out.traces.push_back({ x0, y1, x0, y0, strokeW, lid, netId });
}
