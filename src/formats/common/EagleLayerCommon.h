#pragma once
// EagleLayerCommon.h — Eagle layers, package definitions and element transforms
// Part of EdaFormatCommon.h, which includes it in order; not included on its own.

inline EdaLayerId MapEagleLayer(int eagleLayer, bool isSch) {
    if (isSch) {
        if (eagleLayer == 91 || eagleLayer == 92) return EdaLayerId::SchWire;
        if (eagleLayer == 94) return EdaLayerId::SchSymbol;
        return EdaLayerId::SchLabel;
    }
    switch (eagleLayer) {
    case 1:  return EdaLayerId::TopCopper;
    case 16: return EdaLayerId::BottomCopper;
    case 20: return EdaLayerId::EdgeCuts;
    case 21: case 25: case 27: case 51: return EdaLayerId::TopSilk;
    case 22: case 26: case 28: case 52: return EdaLayerId::BottomSilk;
    case 17: case 18: return EdaLayerId::PadsThrough;
    default:
        if (eagleLayer >= 2 && eagleLayer <= 15) return EdaLayerId::InnerCopper;
        return EdaLayerId::TopSilk;
    }
}

struct EaglePkgDef {
    std::vector<EdaPadPrim> localPads;
    std::vector<EdaTraceSeg> localSilk;
    std::vector<EdaCirclePrim> localCircles;
    float minX = -1.5f, minY = -1.0f, maxX = 1.5f, maxY = 1.0f;
    // <polygon> being read: its <vertex> children arrive as separate tags
    struct PolyPt { float x, y, curve; };
    std::vector<PolyPt> polyPts;
    int polyLayer = -1;
    float polyWidth = 0.1f;
    bool inPoly = false;
};

// EAGLE places a part by rotating its own geometry by the R angle first and mirroring it (x -> -x) after that,
// so "MR90" turns the other way than "R90" when seen from the top (KiCad's importer does the same: angle + 180,
// then a top-bottom flip). A pad's own angle adds to the part's angle and changes sign with the mirror.
struct EagleElementXform {
    float ox = 0.0f, oy = 0.0f, deg = 0.0f, cs = 1.0f, sn = 0.0f;
    bool mirror = false;
    EagleElementXform(float x, float y, float rotDeg, bool mirrored) : ox(x), oy(y), deg(rotDeg), mirror(mirrored) {
        const float rad = rotDeg * 3.14159265f / 180.0f;
        cs = std::cos(rad);
        sn = std::sin(rad);
    }
    void Apply(float lx, float ly, float& outX, float& outY) const {
        const float rx = lx * cs - ly * sn;
        const float ry = lx * sn + ly * cs;
        outX = ox + (mirror ? -rx : rx);
        outY = oy + ry;
    }
    float Angle(float localDeg) const { return mirror ? -(deg + localDeg) : (deg + localDeg); }
};

// a part placed on the bottom side moves its top-side layers to the bottom and the other way round
inline EdaLayerId EagleOtherSide(EdaLayerId l) {
    switch (l) {
    case EdaLayerId::TopCopper:    return EdaLayerId::BottomCopper;
    case EdaLayerId::BottomCopper: return EdaLayerId::TopCopper;
    case EdaLayerId::TopSilk:      return EdaLayerId::BottomSilk;
    case EdaLayerId::BottomSilk:   return EdaLayerId::TopSilk;
    default:                       return l;
    }
}
