#pragma once
// FieldbusPlacementCommon.h — The schematic box of the fieldbus readers and a lower-case helper of the placement readers
// Part of EdaFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

inline void DrawFieldbusSchRect(ParsedEdaBoard& out, float cx, float cy, float w, float h, float strokeW, EdaLayerId lid, int netId = 0) {
    DrawEdaBoxRect(out, cx - w * 0.5f, cy - h * 0.5f, cx + w * 0.5f, cy + h * 0.5f, strokeW, lid, netId);
}

namespace DetailBoardPlacementEda {
inline std::string LowerAsciiSymSes(std::string_view sv) { return ::Explorer2::PathUtils::ToLowerAscii(sv); }
} // namespace DetailBoardPlacementEda

} // namespace Formats
