#pragma once
// DxfLayerMap.h — DXF layer names mapped to board layers
// Part of EdaFormatCommon.h, which includes it in order; not included on its own.

inline EdaLayerId MapDxfLayerToEda(std::string_view layerName) {
    if (layerName.empty() || layerName == "0") return EdaLayerId::TopCopper;
    uint32_t h = 2166136261u;
    for (char c : layerName) {
        h ^= static_cast<uint8_t>(std::toupper(static_cast<unsigned char>(c)));
        h *= 16777619u;
    }
    switch (h % 5) {
    case 0: return EdaLayerId::TopCopper;
    case 1: return EdaLayerId::BottomCopper;
    case 2: return EdaLayerId::TopSilk;
    case 3: return EdaLayerId::EdgeCuts;
    default: return EdaLayerId::InnerCopper;
    }
}
