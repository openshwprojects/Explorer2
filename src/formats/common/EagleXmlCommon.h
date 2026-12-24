#pragma once
// EagleXmlCommon.h — Eagle XML: wires, rotations, symbols, packages and the shared drawing tags
// Part of EdaFormatCommon.h, which includes it in order; not included on its own.

namespace DetailEagleXml {

    struct EagleSymDef {
        std::vector<EdaTraceSeg> lines;
        std::vector<EdaCirclePrim> circles;
        std::vector<EdaPadPrim> pins;
        float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;

        void Expand(float x, float y) {
            minX = std::min(minX, x);
            minY = std::min(minY, y);
            maxX = std::max(maxX, x);
            maxY = std::max(maxY, y);
        }
    };
    struct EagleGateDef {
        std::string symName;
        float gx = 0.0f;
        float gy = 0.0f;
    };
    struct EagleDevSetDef {
        std::string libName;
        std::string firstGate;
        std::unordered_map<std::string, EagleGateDef> gates;
    };
    struct EaglePartDef {
        std::string libName;
        std::string devSet;
        std::wstring value;
    };

inline void AddCurvedOrStraightWire(
    std::vector<EdaTraceSeg>& dst, float x1, float y1, float x2, float y2,
    float curveDeg, float w, EdaLayerId lid)
{
        if (std::fabs(curveDeg) < 1.0f || (std::fabs(x2 - x1) < 1e-5f && std::fabs(y2 - y1) < 1e-5f)) {
            dst.push_back({ x1, y1, x2, y2, w, lid, 0 });
            return;
        }
        float rad = curveDeg * 3.14159265f / 180.0f;
        float dx = x2 - x1, dy = y2 - y1;
        float chord = std::hypot(dx, dy);
        float halfSin = std::sin(std::fabs(rad) * 0.5f);
        if (halfSin < 1e-4f) {
            dst.push_back({ x1, y1, x2, y2, w, lid, 0 });
            return;
        }
        float radius = (chord * 0.5f) / halfSin;
        float mx = (x1 + x2) * 0.5f, my = (y1 + y2) * 0.5f;
        float h = std::sqrt(std::max(0.0f, radius * radius - (chord * chord * 0.25f)));
        float sign = (std::fabs(rad) > 3.14159265f) ? -1.0f : 1.0f;
        if (rad < 0.0f) sign = -sign;
        float nx = -dy / chord, ny = dx / chord;
        float cx = mx + nx * h * sign;
        float cy = my + ny * h * sign;
        float a0 = std::atan2(y1 - cy, x1 - cx);
        int steps = std::clamp(static_cast<int>(std::fabs(curveDeg) / 15.0f), 4, 24);
        float px = x1, py = y1;
        for (int s = 1; s <= steps; ++s) {
            float a = a0 + rad * (static_cast<float>(s) / static_cast<float>(steps));
            float qx = cx + radius * std::cos(a);
            float qy = cy + radius * std::sin(a);
            if (s == steps) { qx = x2; qy = y2; }
            dst.push_back({ px, py, qx, qy, w, lid, 0 });
            px = qx; py = qy;
        }
}

inline void ParseEagleRot(std::string_view rotSv, bool& outMirror, float& outDeg) {
        outMirror = false;
        outDeg = 0.0f;
        if (rotSv.empty()) return;
        if (rotSv.find('M') != std::string_view::npos) outMirror = true;
        size_t rPos = rotSv.find('R');
        if (rPos != std::string_view::npos && rPos + 1 < rotSv.size()) {
            char rbuf[16] = {};
            std::memcpy(rbuf, rotSv.data() + rPos + 1, std::min<size_t>(15, rotSv.size() - rPos - 1));
            outDeg = std::strtof(rbuf, nullptr);
        }
}

inline void ParseEagleDevSetContentTag(
    std::string_view tag,
    const std::string& currentLibName,
    const std::string& currentDevSetName,
    std::unordered_map<std::string, EagleDevSetDef>& devSetMap)
{
    if (tag.rfind("gate ", 0) == 0) {
        std::string_view gName, sName;
        if (GetXmlAttr(tag, "name", gName) && GetXmlAttr(tag, "symbol", sName)) {
            std::string dsKey = currentLibName.empty() ? currentDevSetName : (currentLibName + ":" + currentDevSetName);
            auto& ds = devSetMap[dsKey];
            EagleGateDef gd;
            gd.symName.assign(sName.data(), sName.size());
            gd.gx = GetXmlFloat(tag, "x", 0.0f);
            gd.gy = GetXmlFloat(tag, "y", 0.0f);
            std::string gk(gName);
            if (ds.firstGate.empty()) ds.firstGate = gk;
            ds.gates[gk] = std::move(gd);
        }
    }
}

inline void ParseEagleSymbolContentTag(std::string_view tag, EagleSymDef& sym) {
    if (tag.rfind("wire ", 0) == 0) {
        float x1 = GetXmlFloat(tag, "x1");
        float y1 = GetXmlFloat(tag, "y1");
        float x2 = GetXmlFloat(tag, "x2");
        float y2 = GetXmlFloat(tag, "y2");
        float curve = GetXmlFloat(tag, "curve", 0.0f);
        float w = std::max(0.16f, GetXmlFloat(tag, "width", 0.25f));
        AddCurvedOrStraightWire(sym.lines, x1, y1, x2, y2, curve, w, EdaLayerId::SchSymbol);
        sym.Expand(x1, y1);
        sym.Expand(x2, y2);
    } else if (tag.rfind("rectangle ", 0) == 0) {
        float x1 = GetXmlFloat(tag, "x1");
        float y1 = GetXmlFloat(tag, "y1");
        float x2 = GetXmlFloat(tag, "x2");
        float y2 = GetXmlFloat(tag, "y2");
        sym.lines.push_back({ x1, y1, x2, y1, 0.22f, EdaLayerId::SchSymbol, 0 });
        sym.lines.push_back({ x2, y1, x2, y2, 0.22f, EdaLayerId::SchSymbol, 0 });
        sym.lines.push_back({ x2, y2, x1, y2, 0.22f, EdaLayerId::SchSymbol, 0 });
        sym.lines.push_back({ x1, y2, x1, y1, 0.22f, EdaLayerId::SchSymbol, 0 });
        sym.Expand(x1, y1);
        sym.Expand(x2, y2);
    } else if (tag.rfind("circle ", 0) == 0) {
        EdaCirclePrim c;
        c.cx = GetXmlFloat(tag, "x");
        c.cy = GetXmlFloat(tag, "y");
        c.radius = std::max(0.15f, GetXmlFloat(tag, "radius", 1.0f));
        c.width = std::max(0.16f, GetXmlFloat(tag, "width", 0.22f));
        c.layer = EdaLayerId::SchSymbol;
        sym.circles.push_back(c);
        sym.Expand(c.cx - c.radius, c.cy - c.radius);
        sym.Expand(c.cx + c.radius, c.cy + c.radius);
    } else if (tag.rfind("pin ", 0) == 0) {
        float px = GetXmlFloat(tag, "x");
        float py = GetXmlFloat(tag, "y");
        std::string_view lenSv, rotSv, nmSv;
        float pinLen = 5.08f; // Eagle default "middle" = 5.08 mm (0.2 in)
        if (GetXmlAttr(tag, "length", lenSv)) {
            if (lenSv == "point") pinLen = 0.0f;
            else if (lenSv == "short") pinLen = 2.54f;
            else if (lenSv == "middle") pinLen = 5.08f;
            else if (lenSv == "long") pinLen = 7.62f;
            else pinLen = GetXmlFloat(tag, "length", 5.08f);
        }
        bool pMir = false;
        float pDeg = 0.0f;
        if (GetXmlAttr(tag, "rot", rotSv)) ParseEagleRot(rotSv, pMir, pDeg);
        float prad = pDeg * 3.14159265f / 180.0f;
        float dirX = (pMir ? -1.0f : 1.0f) * std::cos(prad);
        float dirY = std::sin(prad);
        if (pinLen > 0.05f) {
            float bx = px + dirX * pinLen;
            float by = py + dirY * pinLen;
            sym.lines.push_back({ px, py, bx, by, 0.22f, EdaLayerId::SchSymbol, 0 });
            sym.Expand(bx, by);
        }
        sym.Expand(px, py);

        EdaPadPrim p;
        p.x = px;
        p.y = py;
        p.w = 0.6f;
        p.h = 0.6f;
        p.shape = 0;
        p.layer = EdaLayerId::SchSymbol;
        if (GetXmlAttr(tag, "name", nmSv)) p.pinName = PathUtils::Utf8ToWide(nmSv);
        sym.pins.push_back(std::move(p));
    }
}

inline void EaglePkgExpand(EaglePkgDef& pkg, float x, float y) {
    pkg.minX = std::min(pkg.minX, x);
    pkg.maxX = std::max(pkg.maxX, x);
    pkg.minY = std::min(pkg.minY, y);
    pkg.maxY = std::max(pkg.maxY, y);
}

// keepout and restrict layers (39..43) hold nothing that is drawn
inline bool EagleIsRestrictLayer(int lyr) { return lyr >= 39 && lyr <= 43; }

inline void ParseEaglePackageContentTag(std::string_view tag, EaglePkgDef& pkg) {
    auto readPadRot = [&](EdaPadPrim& p) {
        std::string_view rotSv;
        if (GetXmlAttr(tag, "rot", rotSv)) {
            bool padMirror = false;
            ParseEagleRot(rotSv, padMirror, p.rotDeg);
        }
    };
    auto expandPad = [&](const EdaPadPrim& p) {
        const float rad = p.rotDeg * 3.14159265f / 180.0f;
        const float ac = std::fabs(std::cos(rad)), as = std::fabs(std::sin(rad));
        const float hx = 0.5f * (p.w * ac + p.h * as), hy = 0.5f * (p.w * as + p.h * ac);
        EaglePkgExpand(pkg, p.x - hx, p.y - hy);
        EaglePkgExpand(pkg, p.x + hx, p.y + hy);
    };
    auto expandSegs = [&](size_t from) {
        for (size_t i = from; i < pkg.localSilk.size(); ++i) {
            EaglePkgExpand(pkg, pkg.localSilk[i].x1, pkg.localSilk[i].y1);
            EaglePkgExpand(pkg, pkg.localSilk[i].x2, pkg.localSilk[i].y2);
        }
    };

    if (tag.rfind("smd ", 0) == 0) {
        EdaPadPrim p;
        p.x = GetXmlFloat(tag, "x");
        p.y = GetXmlFloat(tag, "y");
        p.w = GetXmlFloat(tag, "dx", 1.0f);
        p.h = GetXmlFloat(tag, "dy", 1.0f);
        int lyr = GetXmlInt(tag, "layer", 1);
        p.layer = (lyr == 16) ? EdaLayerId::BottomCopper : EdaLayerId::TopCopper;
        // roundness 0..100 % of the shorter side: 100 makes a circle or a stadium
        const int roundness = GetXmlInt(tag, "roundness", 0);
        if (roundness >= 100) p.shape = (std::fabs(p.w - p.h) < 1e-4f) ? 0 : 3;
        else if (roundness > 0) p.shape = 2;
        else p.shape = 1;
        readPadRot(p);
        std::string_view nm;
        if (GetXmlAttr(tag, "name", nm)) p.pinName = PathUtils::Utf8ToWide(nm);
        pkg.localPads.push_back(p);
        expandPad(p);
    } else if (tag.rfind("pad ", 0) == 0) {
        EdaPadPrim p;
        p.x = GetXmlFloat(tag, "x");
        p.y = GetXmlFloat(tag, "y");
        p.drill = GetXmlFloat(tag, "drill", 0.8f);
        float diam = GetXmlFloat(tag, "diameter", p.drill * 1.75f);
        if (diam <= 0.01f) diam = p.drill * 1.75f;
        p.w = diam;
        p.h = diam;
        p.layer = EdaLayerId::PadsThrough;
        std::string_view shapeSv;
        GetXmlAttr(tag, "shape", shapeSv);
        if (shapeSv == "square") {
            p.shape = 1;
        } else if (shapeSv == "long" || shapeSv == "offset") {
            p.shape = 3;
            p.w = diam * 2.0f; // the default elongation of 100 % doubles the length along the pad's x
        } else {
            p.shape = 0;       // round; an octagon is drawn round too
        }
        readPadRot(p);
        std::string_view nm;
        if (GetXmlAttr(tag, "name", nm)) p.pinName = PathUtils::Utf8ToWide(nm);
        pkg.localPads.push_back(p);
        expandPad(p);
    } else if (tag.rfind("wire ", 0) == 0) {
        const int lyr = GetXmlInt(tag, "layer", 21);
        if (EagleIsRestrictLayer(lyr)) return;
        const size_t before = pkg.localSilk.size();
        AddCurvedOrStraightWire(pkg.localSilk, GetXmlFloat(tag, "x1"), GetXmlFloat(tag, "y1"),
                                GetXmlFloat(tag, "x2"), GetXmlFloat(tag, "y2"), GetXmlFloat(tag, "curve", 0.0f),
                                std::max(0.12f, GetXmlFloat(tag, "width", 0.15f)), MapEagleLayer(lyr, false));
        expandSegs(before);
    } else if (tag.rfind("circle ", 0) == 0) {
        const int lyr = GetXmlInt(tag, "layer", 21);
        if (EagleIsRestrictLayer(lyr)) return;
        EdaCirclePrim ci;
        ci.cx = GetXmlFloat(tag, "x");
        ci.cy = GetXmlFloat(tag, "y");
        ci.radius = std::max(0.05f, GetXmlFloat(tag, "radius", 1.0f));
        const float w = GetXmlFloat(tag, "width", 0.15f);
        ci.filled = (w <= 0.0f); // width 0 fills the circle
        ci.width = std::max(0.12f, w);
        ci.layer = MapEagleLayer(lyr, false);
        pkg.localCircles.push_back(ci);
        EaglePkgExpand(pkg, ci.cx - ci.radius, ci.cy - ci.radius);
        EaglePkgExpand(pkg, ci.cx + ci.radius, ci.cy + ci.radius);
    } else if (tag.rfind("rectangle ", 0) == 0) {
        const int lyr = GetXmlInt(tag, "layer", 21);
        if (EagleIsRestrictLayer(lyr)) return;
        const float x1 = GetXmlFloat(tag, "x1"), y1 = GetXmlFloat(tag, "y1");
        const float x2 = GetXmlFloat(tag, "x2"), y2 = GetXmlFloat(tag, "y2");
        float rotDeg = 0.0f;
        std::string_view rotSv;
        if (GetXmlAttr(tag, "rot", rotSv)) { bool m = false; ParseEagleRot(rotSv, m, rotDeg); }
        // a rotated rectangle turns about its centre
        const EagleElementXform rxf((x1 + x2) * 0.5f, (y1 + y2) * 0.5f, rotDeg, false);
        const float hx = (x2 - x1) * 0.5f, hy = (y2 - y1) * 0.5f;
        const float lx[4] = { -hx, hx, hx, -hx }, ly[4] = { -hy, -hy, hy, hy };
        float wx[4], wy[4];
        for (int k = 0; k < 4; ++k) rxf.Apply(lx[k], ly[k], wx[k], wy[k]);
        const size_t before = pkg.localSilk.size();
        for (int k = 0; k < 4; ++k)
            pkg.localSilk.push_back({ wx[k], wy[k], wx[(k + 1) % 4], wy[(k + 1) % 4], 0.12f, MapEagleLayer(lyr, false), 0 });
        expandSegs(before);
    } else if (tag.rfind("polygon ", 0) == 0 && tag.back() != '/') {
        const int lyr = GetXmlInt(tag, "layer", 1);
        pkg.polyPts.clear();
        pkg.polyLayer = EagleIsRestrictLayer(lyr) ? -1 : lyr;
        pkg.polyWidth = std::max(0.1f, GetXmlFloat(tag, "width", 0.1f));
        pkg.inPoly = true;
    } else if (tag.rfind("vertex ", 0) == 0) {
        if (pkg.inPoly && pkg.polyPts.size() < 4096)
            pkg.polyPts.push_back({ GetXmlFloat(tag, "x"), GetXmlFloat(tag, "y"), GetXmlFloat(tag, "curve", 0.0f) });
    } else if (tag.rfind("/polygon", 0) == 0) {
        if (pkg.inPoly && pkg.polyLayer >= 0 && pkg.polyPts.size() >= 2) {
            const size_t before = pkg.localSilk.size();
            const size_t n = pkg.polyPts.size();
            for (size_t i = 0; i < n; ++i) {
                const auto& a = pkg.polyPts[i];
                const auto& b = pkg.polyPts[(i + 1) % n];
                // a vertex's curve bends the edge that starts at it
                AddCurvedOrStraightWire(pkg.localSilk, a.x, a.y, b.x, b.y, a.curve, pkg.polyWidth, MapEagleLayer(pkg.polyLayer, false));
            }
            expandSegs(before);
        }
        pkg.inPoly = false;
        pkg.polyPts.clear();
    }
}

inline void RecordEaglePackageTag(
    std::string_view tag,
    const std::string& currentLibName,
    const std::string& currentPkgName,
    std::unordered_map<std::string, EaglePkgDef>& pkgMap)
{
    ParseEaglePackageContentTag(tag, pkgMap[currentPkgName]);
    if (!currentLibName.empty()) {
        ParseEaglePackageContentTag(tag, pkgMap[currentLibName + ":" + currentPkgName]);
    }
}

inline bool TryParseEagleCommonDrawTag(
    std::string_view xml,
    size_t& pos,
    std::string_view tag,
    bool isSch,
    bool& inNet,
    std::string& currentNetName,
    ParsedEdaBoard& out)
{
    if (tag.rfind("wire ", 0) == 0) {
        int lyr = GetXmlInt(tag, "layer", isSch ? 91 : 1);
        if (!isSch && (lyr == 19 || lyr >= 100)) return true;
        float x1 = GetXmlFloat(tag, "x1");
        float y1 = GetXmlFloat(tag, "y1");
        float x2 = GetXmlFloat(tag, "x2");
        float y2 = GetXmlFloat(tag, "y2");
        float curve = GetXmlFloat(tag, "curve", 0.0f);
        float w = std::max(0.15f, GetXmlFloat(tag, "width", 0.25f));
        EdaLayerId lid = (isSch && inNet) ? EdaLayerId::SchWire : MapEagleLayer(lyr, isSch);
        AddCurvedOrStraightWire(out.traces, x1, y1, x2, y2, curve, w, lid);
        return true;
    }
    if (tag.rfind("rectangle ", 0) == 0) {
        int lyr = GetXmlInt(tag, "layer", isSch ? 94 : 21);
        float x1 = GetXmlFloat(tag, "x1"), y1 = GetXmlFloat(tag, "y1");
        float x2 = GetXmlFloat(tag, "x2"), y2 = GetXmlFloat(tag, "y2");
        DrawEdaBoxRect(out, x1, y1, x2, y2, 0.22f, MapEagleLayer(lyr, isSch), 0);
        return true;
    }
    if (tag.rfind("text ", 0) == 0 && tag.back() != '/') {
        size_t endTxt = xml.find("</text>", pos);
        if (endTxt != std::string_view::npos) {
            std::string_view body = xml.substr(pos, endTxt - pos);
            if (!body.empty() && body[0] != '>' && out.labels.size() < 2048) {
                float tx = GetXmlFloat(tag, "x");
                float ty = GetXmlFloat(tag, "y");
                float sz = std::clamp(GetXmlFloat(tag, "size", 1.27f), 0.7f, 4.0f);
                int lyr = GetXmlInt(tag, "layer", isSch ? 94 : 21);
                out.labels.push_back({ tx, ty, sz, MapEagleLayer(lyr, isSch), PathUtils::Utf8ToWide(body) });
            }
            pos = endTxt + 7;
        }
        return true;
    }
    if (tag.rfind("circle ", 0) == 0) {
        EdaCirclePrim c;
        c.cx = GetXmlFloat(tag, "x");
        c.cy = GetXmlFloat(tag, "y");
        c.radius = GetXmlFloat(tag, "radius", 1.0f);
        c.width = std::max(0.15f, GetXmlFloat(tag, "width", 0.2f));
        c.layer = MapEagleLayer(GetXmlInt(tag, "layer", 21), isSch);
        out.circles.push_back(c);
        return true;
    }
    if (tag.rfind("signal ", 0) == 0 || tag.rfind("net ", 0) == 0) {
        ++out.netCount;
        std::string_view nn;
        if (GetXmlAttr(tag, "name", nn)) currentNetName.assign(nn.data(), nn.size());
        if (tag.back() != '/') inNet = true;
        return true;
    }
    return false;
}

} // namespace DetailEagleXml
