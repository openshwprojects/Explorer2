#pragma once
// OdbPlusPlusCommon.h — ODB++: symbol definitions, the components stream and the matrix of layers
// Part of EdaFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailSiliconAndBusEda {

struct OdbSymInfo {
    float wMm = 0.254f;
    float hMm = 0.254f;
    float drillMm = 0.0f;
    uint8_t shape = 0; // 0=round, 1=rect, 3=oval
};

inline OdbSymInfo ParseOdbSymbolDef(std::string_view def, bool fileIsMm) {
    OdbSymInfo s;
    std::string d = TrimAsciiView(def);
    bool explicitMm = false, explicitIn = false;
    size_t sp = d.find_first_of(" \t");
    if (sp != std::string::npos) {
        std::string tail = TrimAsciiView(std::string_view(d).substr(sp + 1));
        if (!tail.empty() && (tail[0] == 'M' || tail[0] == 'm')) explicitMm = true;
        if (!tail.empty() && (tail[0] == 'I' || tail[0] == 'i')) explicitIn = true;
        d.resize(sp);
    }
    auto scaleDim = [&](float v) -> float {
        if (explicitMm) return v * 0.001f; // microns in ODB++ metric symbol
        if (explicitIn) return v * 0.0254f; // mils in ODB++ inch symbol
        if (fileIsMm && v >= 50.0f) return v * 0.001f; // microns (e.g. r250 = 0.25mm)
        return v * 0.0254f; // mils (e.g. r10 = 0.254mm)
    };

    if (d.rfind("rect", 0) == 0 && d.size() > 4) {
        float w = 0.0f, h = 0.0f;
        if (sscanf_s(d.c_str() + 4, "%fx%f", &w, &h) == 2) {
            s.wMm = std::max(0.08f, scaleDim(w));
            s.hMm = std::max(0.08f, scaleDim(h));
            s.shape = 1;
            return s;
        }
    }
    if (d.rfind("oval", 0) == 0 && d.size() > 4) {
        float w = 0.0f, h = 0.0f;
        if (sscanf_s(d.c_str() + 4, "%fx%f", &w, &h) == 2) {
            s.wMm = std::max(0.08f, scaleDim(w));
            s.hMm = std::max(0.08f, scaleDim(h));
            s.shape = 3;
            return s;
        }
    }
    if ((d[0] == 'r' || d[0] == 's') && d.size() > 1 && ((d[1] >= '0' && d[1] <= '9') || d[1] == '.')) {
        float v = std::strtof(d.c_str() + 1, nullptr);
        float mm = std::max(0.06f, scaleDim(v));
        s.wMm = mm;
        s.hMm = mm;
        s.shape = (d[0] == 's') ? 1 : 0;
    }
    return s;
}

inline void ParseOdbComponentsStream(std::string_view sv, bool bottomLayer, ParsedEdaBoard& out, size_t& validRecords) {
    bool isMm = false;
    float uScale = 25.4f;
    size_t pos = 0;
    while (pos < sv.size() && out.components.size() < 8000) {
        size_t eol = sv.find('\n', pos);
        if (eol == std::string_view::npos) eol = sv.size();
        std::string_view ln = sv.substr(pos, eol - pos);
        pos = eol + 1;
        while (!ln.empty() && (ln.front() == ' ' || ln.front() == '\t')) ln.remove_prefix(1);
        while (!ln.empty() && (ln.back() == '\r' || ln.back() == ' ')) ln.remove_suffix(1);
        if (ln.empty() || ln[0] == '#') continue;

        if (ln.rfind("UNITS=", 0) == 0) {
            isMm = ContainsAsciiI(ln.substr(6), "MM");
            uScale = isMm ? 1.0f : 25.4f;
            continue;
        }
        if (ln == "U MM") { isMm = true; uScale = 1.0f; continue; }
        if (ln == "U INCH" || ln == "U IN") { isMm = false; uScale = 25.4f; continue; }

        if (ln.rfind("CMP ", 0) == 0 && ln.size() > 8) {
            // CMP <pkg_ref> <x> <y> <rot> <mirror> <comp_name> [part_name] [attrs...]
            std::string body(ln.substr(4));
            size_t semi = body.find(';');
            if (semi != std::string::npos) body.resize(semi);

            int pkgIdx = 0;
            float cx = 0.0f, cy = 0.0f, rot = 0.0f;
            char mirrorCh = 'N';
            char compName[64] = {};
            char partName[64] = {};
            int n = sscanf_s(body.c_str(), "%d %f %f %f %c %63s %63s",
                &pkgIdx, &cx, &cy, &rot, &mirrorCh, 1,
                compName, static_cast<unsigned>(sizeof(compName)),
                partName, static_cast<unsigned>(sizeof(partName)));
            if (n >= 6) {
                EdaComponent3D c;
                c.refDes = PathUtils::Utf8ToWide(compName);
                c.value = (n >= 7) ? PathUtils::Utf8ToWide(partName) : L"";
                c.footprint = L"PKG_" + std::to_wstring(pkgIdx);
                c.x = cx * uScale;
                c.y = cy * uScale;
                c.rotDeg = rot;
                c.bottomSide = bottomLayer || (mirrorCh == 'M' || mirrorCh == 'm');
                c.category = ClassifyComponent(c.refDes, c.value.empty() ? c.footprint : c.value, c.widthMm, c.lengthMm, c.heightMm, c.pinCount);
                out.components.push_back(c);
                ++validRecords;
            }
        } else if (ln.rfind("TOP ", 0) == 0 && out.pads.size() < 40000) {
            // TOP <pin_num> <x> <y> <rot> <mirror> <net_num> <subnet_num> <pin_name>
            int pinNum = 0, netNum = 0, subNet = 0;
            float px = 0.0f, py = 0.0f, rot = 0.0f;
            char mir = 'N';
            char pinName[32] = {};
            std::string body(ln.substr(4));
            int n = sscanf_s(body.c_str(), "%d %f %f %f %c %d %d %31s",
                &pinNum, &px, &py, &rot, &mir, 1, &netNum, &subNet, pinName, static_cast<unsigned>(sizeof(pinName)));
            if (n >= 4) {
                EdaLayerId pl = (bottomLayer || mir == 'M') ? EdaLayerId::BottomCopper : EdaLayerId::TopCopper;
                out.pads.push_back({ px * uScale, py * uScale, 0.85f, 0.85f, rot, 0.0f, 1, pl,
                    (n >= 8) ? PathUtils::Utf8ToWide(pinName) : std::to_wstring(pinNum), L"" });
                ++validRecords;
            }
        }
    }
}

inline void ParseOdbMatrixLayers(std::string_view matrixTxt, std::unordered_map<std::string, EdaLayerId>& outLayerMap) {
    struct MatLayer { std::string name; std::string type; int row = 0; };
    std::vector<MatLayer> sigLayers;
    size_t pos = 0;
    while ((pos = matrixTxt.find("LAYER", pos)) != std::string_view::npos) {
        size_t ob = matrixTxt.find('{', pos);
        if (ob == std::string_view::npos) break;
        size_t cb = matrixTxt.find('}', ob);
        if (cb == std::string_view::npos) break;
        std::string_view blk = matrixTxt.substr(ob + 1, cb - ob - 1);
        pos = cb + 1;

        std::string name, type, ctx;
        int row = 0;
        size_t lp = 0;
        while (lp < blk.size()) {
            size_t eol = blk.find('\n', lp);
            if (eol == std::string_view::npos) eol = blk.size();
            std::string kv = TrimAsciiView(blk.substr(lp, eol - lp));
            lp = eol + 1;
            size_t eq = kv.find('=');
            if (eq == std::string::npos) continue;
            std::string k = PathUtils::ToLowerAscii(TrimAsciiView(std::string_view(kv).substr(0, eq)));
            std::string v = PathUtils::ToLowerAscii(TrimAsciiView(std::string_view(kv).substr(eq + 1)));
            if (k == "name") name = v;
            else if (k == "type") type = v;
            else if (k == "context") ctx = v;
            else if (k == "row") row = std::atoi(v.c_str());
        }
        if (name.empty()) continue;
        if (type == "signal" || type == "power_ground" || type == "mixed") {
            sigLayers.push_back({ name, type, row });
        } else if (type == "silk_screen") {
            outLayerMap[name] = ContainsAsciiI(name, "bot") || ContainsAsciiI(name, "ssb") ? EdaLayerId::BottomSilk : EdaLayerId::TopSilk;
        } else if (type == "drill") {
            outLayerMap[name] = EdaLayerId::Drills;
        } else if (type == "rout") {
            outLayerMap[name] = EdaLayerId::EdgeCuts;
        }
    }
    std::sort(sigLayers.begin(), sigLayers.end(), [](const MatLayer& a, const MatLayer& b) { return a.row < b.row; });
    for (size_t i = 0; i < sigLayers.size(); ++i) {
        if (i == 0) outLayerMap[sigLayers[i].name] = EdaLayerId::TopCopper;
        else if (i + 1 == sigLayers.size()) outLayerMap[sigLayers[i].name] = EdaLayerId::BottomCopper;
        else outLayerMap[sigLayers[i].name] = EdaLayerId::InnerCopper;
    }
}

} // namespace DetailSiliconAndBusEda
} // namespace Formats
