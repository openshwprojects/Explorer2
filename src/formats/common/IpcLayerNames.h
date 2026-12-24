#pragma once
// IpcLayerNames.h — IPC-2581 / ODB++ layer names and functions mapped to board layers
// Part of EdaFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailSiliconAndBusEda {

inline EdaLayerId ClassifyIpcLayerName(std::string_view name, std::string_view func = {}, std::string_view side = {}) {
    if (ContainsAsciiI(func, "BOARD_OUTLINE") || ContainsAsciiI(func, "ROUT") || ContainsAsciiI(func, "PROFILE"))
        return EdaLayerId::EdgeCuts;
    if (ContainsAsciiI(func, "DRILL"))
        return EdaLayerId::Drills;
    if (ContainsAsciiI(func, "SILK") || ContainsAsciiI(func, "LEGEND")) {
        return ContainsAsciiI(side, "BOT") ? EdaLayerId::BottomSilk : EdaLayerId::TopSilk;
    }
    if (ContainsAsciiI(func, "CONDUCTOR") || ContainsAsciiI(func, "SIGNAL") || ContainsAsciiI(func, "PLANE") || ContainsAsciiI(func, "MIXED")) {
        if (ContainsAsciiI(side, "BOT")) return EdaLayerId::BottomCopper;
        if (ContainsAsciiI(side, "INT")) return EdaLayerId::InnerCopper;
        return EdaLayerId::TopCopper;
    }
    if (ContainsAsciiI(name, "OUTLINE") || ContainsAsciiI(name, "PROFILE") || ContainsAsciiI(name, "EDGE") || ContainsAsciiI(name, "ROUT"))
        return EdaLayerId::EdgeCuts;
    if (ContainsAsciiI(name, "DRILL"))
        return EdaLayerId::Drills;
    if (ContainsAsciiI(name, "SILK") || ContainsAsciiI(name, "LEGEND") || ContainsAsciiI(name, "SST") || ContainsAsciiI(name, "SSB") || ContainsAsciiI(name, "GTO") || ContainsAsciiI(name, "GBO")) {
        return (ContainsAsciiI(name, "BOT") || ContainsAsciiI(name, "SSB") || ContainsAsciiI(name, "GBO") || ContainsAsciiI(name, "B.") || ContainsAsciiI(name, "B_"))
            ? EdaLayerId::BottomSilk : EdaLayerId::TopSilk;
    }
    if (ContainsAsciiI(name, "BOT") || ContainsAsciiI(name, "GBL") || ContainsAsciiI(name, "B.CU") || ContainsAsciiI(name, "B_CU"))
        return EdaLayerId::BottomCopper;
    if (ContainsAsciiI(name, "INNER") || ContainsAsciiI(name, "IN1") || ContainsAsciiI(name, "IN2") || ContainsAsciiI(name, "MID"))
        return EdaLayerId::InnerCopper;
    return EdaLayerId::TopCopper;
}

} // namespace DetailSiliconAndBusEda
} // namespace Formats
