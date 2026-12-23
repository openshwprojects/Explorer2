#pragma once
// EasyEdaStdJson.h — EasyEDA / JLCPCB Standard JSON (.json) Reader
// NOTE: Included inside `namespace Explorer2` in src/EdaReaders.cpp. Do NOT add `#include` directives here.

namespace Formats {

inline bool IsLikelyEasyEdaJsonBytes(const uint8_t* data, size_t size) {
    if (!data || size < 24) return false;
    size_t scan = std::min<size_t>(size, 8192);
    for (size_t i = 0; i < scan; ++i) {
        if (data[i] == 0) return false;
    }
    std::string_view sv(reinterpret_cast<const char*>(data), scan);
    if (sv.find("[\"DOCTYPE\"") != std::string_view::npos || sv.find("[ \"DOCTYPE\"") != std::string_view::npos) {
        return true; // EasyEDA Pro JSON-Lines
    }
    return (sv.find("\"docType\"") != std::string_view::npos &&
            (sv.find("\"shape\"") != std::string_view::npos ||
             sv.find("\"canvas\"") != std::string_view::npos ||
             sv.find("\"editorVersion\"") != std::string_view::npos ||
             sv.find("CA~") != std::string_view::npos)) ||
           (sv.find("\"schematics\"") != std::string_view::npos && sv.find("\"dataStr\"") != std::string_view::npos);
}

// An EasyEDA path ("M x y L x y A rx ry rot large sweep x y Z", also lower case, H and V) as polylines in EasyEDA
// units. Arcs are flattened through the SVG endpoint-to-centre conversion (SVG 1.1 F.6.5); a bare list of numbers
// ("x y x y ...") is one polyline. Each polyline ends with its first point again when the path closed it (Z).
inline void FlattenEasyEdaPath(std::string_view d, std::vector<std::vector<std::pair<float, float>>>& out) {
    out.clear();
    size_t p = 0;
    char cmd = 'L';
    double cx = 0.0, cy = 0.0, sx = 0.0, sy = 0.0;
    auto skipSep = [&]() { while (p < d.size() && (d[p] == ' ' || d[p] == ',' || d[p] == '\t' || d[p] == '\r' || d[p] == '\n')) ++p; };
    auto readNum = [&](double& v) -> bool {
        skipSep();
        if (p >= d.size()) return false;
        const size_t st = p;
        if (d[p] == '-' || d[p] == '+') ++p;
        bool digits = false;
        while (p < d.size() && ((d[p] >= '0' && d[p] <= '9') || d[p] == '.')) { ++p; digits = true; }
        if (digits && p < d.size() && (d[p] == 'e' || d[p] == 'E')) {
            ++p;
            if (p < d.size() && (d[p] == '-' || d[p] == '+')) ++p;
            while (p < d.size() && d[p] >= '0' && d[p] <= '9') ++p;
        }
        if (!digits) { p = st; return false; }
        char buf[64] = {};
        std::memcpy(buf, d.data() + st, std::min<size_t>(p - st, 63));
        v = std::strtod(buf, nullptr);
        return std::isfinite(v);
    };
    auto lineTo = [&](double x, double y) {
        if (out.empty()) out.push_back({ { static_cast<float>(cx), static_cast<float>(cy) } });
        if (out.back().size() < 100000) out.back().push_back({ static_cast<float>(x), static_cast<float>(y) });
        cx = x; cy = y;
    };
    size_t guard = 0;
    while (p < d.size() && ++guard < 400000) {
        skipSep();
        if (p >= d.size()) break;
        const char c = d[p];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
            cmd = c;
            ++p;
            if (cmd == 'Z' || cmd == 'z') {
                if (!out.empty() && out.back().size() >= 2) lineTo(sx, sy);
                cx = sx; cy = sy;
                cmd = 'L';
            }
            continue;
        }
        const bool rel = (cmd >= 'a' && cmd <= 'z');
        const char up = static_cast<char>(std::toupper(static_cast<unsigned char>(cmd)));
        double a1 = 0.0, a2 = 0.0;
        if (up == 'M') {
            if (!readNum(a1) || !readNum(a2)) break;
            cx = rel ? cx + a1 : a1; cy = rel ? cy + a2 : a2;
            sx = cx; sy = cy;
            if (out.size() < 4096) out.push_back({ { static_cast<float>(cx), static_cast<float>(cy) } });
            cmd = rel ? 'l' : 'L'; // further pairs after a moveto are lines
        } else if (up == 'L') {
            if (!readNum(a1) || !readNum(a2)) break;
            lineTo(rel ? cx + a1 : a1, rel ? cy + a2 : a2);
        } else if (up == 'H') {
            if (!readNum(a1)) break;
            lineTo(rel ? cx + a1 : a1, cy);
        } else if (up == 'V') {
            if (!readNum(a1)) break;
            lineTo(cx, rel ? cy + a1 : a1);
        } else if (up == 'A') {
            double rx = 0.0, ry = 0.0, rot = 0.0, large = 0.0, sweep = 0.0, x = 0.0, y = 0.0;
            if (!readNum(rx) || !readNum(ry) || !readNum(rot) || !readNum(large) || !readNum(sweep) || !readNum(x) || !readNum(y)) break;
            if (rel) { x += cx; y += cy; }
            rx = std::fabs(rx); ry = std::fabs(ry);
            if (rx < 1e-9 || ry < 1e-9 || (std::fabs(x - cx) < 1e-9 && std::fabs(y - cy) < 1e-9)) { lineTo(x, y); continue; }
            const double phi = rot * 3.14159265358979323846 / 180.0, cp = std::cos(phi), sp = std::sin(phi);
            const double dx = (cx - x) / 2.0, dy = (cy - y) / 2.0;
            const double x1 = cp * dx + sp * dy, y1 = -sp * dx + cp * dy;
            const double lam = (x1 * x1) / (rx * rx) + (y1 * y1) / (ry * ry);
            if (lam > 1.0) { rx *= std::sqrt(lam); ry *= std::sqrt(lam); }
            const double num = rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1;
            const double den = rx * rx * y1 * y1 + ry * ry * x1 * x1;
            double co = (den > 0.0) ? std::sqrt(std::max(0.0, num / den)) : 0.0;
            if ((large != 0.0) == (sweep != 0.0)) co = -co;
            const double cxp = co * rx * y1 / ry, cyp = -co * ry * x1 / rx;
            const double ccx = cp * cxp - sp * cyp + (cx + x) / 2.0, ccy = sp * cxp + cp * cyp + (cy + y) / 2.0;
            auto ang = [](double ux, double uy, double vx, double vy) {
                return std::atan2(ux * vy - uy * vx, ux * vx + uy * vy);
            };
            const double th1 = ang(1.0, 0.0, (x1 - cxp) / rx, (y1 - cyp) / ry);
            double dth = ang((x1 - cxp) / rx, (y1 - cyp) / ry, (-x1 - cxp) / rx, (-y1 - cyp) / ry);
            if (sweep == 0.0 && dth > 0.0) dth -= 2.0 * 3.14159265358979323846;
            else if (sweep != 0.0 && dth < 0.0) dth += 2.0 * 3.14159265358979323846;
            const int segs = std::clamp(static_cast<int>(std::ceil(std::fabs(dth) / (3.14159265358979323846 / 18.0))), 2, 72);
            for (int k = 1; k <= segs; ++k) {
                const double t = th1 + dth * k / segs;
                const double ex = rx * std::cos(t), ey = ry * std::sin(t);
                if (k == segs) lineTo(x, y);
                else lineTo(cp * ex - sp * ey + ccx, sp * ex + cp * ey + ccy);
            }
        } else {
            // a command this flattener does not draw (C, Q, S, T): skip its numbers
            double skip = 0.0;
            if (!readNum(skip)) ++p;
        }
    }
    out.erase(std::remove_if(out.begin(), out.end(), [](const std::vector<std::pair<float, float>>& pl) { return pl.size() < 2; }), out.end());
}

// Parse EasyEDA Standard JSON ("head": {"docType": "1".."6"}, "shape": [ "TRACK~...", "PAD~...", "LIB~...", ... ])
inline bool ParseEasyEdaStandardJson(std::string_view sv, ParsedEdaBoard& out) {
    using namespace DetailEasyEda;
    if (!IsBalancedJsonText(sv)) return false;

    size_t p = 0;
    JVal root;
    if (!ParseJsonValue(sv, p, 0, root) || root.kind != JVal::Kind::Object) return false;

    // Support both single-doc {"head":..., "shape":[...]} and multi-doc {"schematics":[{"dataStr":{...}}], "pcbs":[...]}
    const JVal* docObj = &root;
    if (const JVal* pcbs = root.Find("pcbs"); pcbs && pcbs->kind == JVal::Kind::Array && !pcbs->arrVal.empty()) {
        if (const JVal* ds = pcbs->arrVal[0].Find("dataStr"); ds && ds->kind == JVal::Kind::Object) docObj = ds;
    } else if (const JVal* schs = root.Find("schematics"); schs && schs->kind == JVal::Kind::Array && !schs->arrVal.empty()) {
        if (const JVal* ds = schs->arrVal[0].Find("dataStr"); ds && ds->kind == JVal::Kind::Object) docObj = ds;
    }

    const JVal* head = docObj->Find("head");
    const JVal* shapes = docObj->Find("shape");
    if (!head || head->kind != JVal::Kind::Object || !shapes || shapes->kind != JVal::Kind::Array || shapes->arrVal.empty()) {
        return false;
    }

    int docType = 3;
    if (const JVal* dt = head->Find("docType")) {
        docType = (dt->kind == JVal::Kind::Number) ? static_cast<int>(dt->numVal) : std::atoi(dt->strVal.c_str());
    }
    const bool isSch = (docType == 1 || docType == 2 || docType == 5);
    const float kScale = 0.254f; // 1 EasyEDA unit = 10 mil = 0.254 mm

    std::string projTitle;
    if (const JVal* cp = head->Find("c_para"); cp && cp->kind == JVal::Kind::Object) {
        if (const JVal* nm = cp->Find("name"); nm && nm->kind == JVal::Kind::String) projTitle = nm->strVal;
        else if (const JVal* pk = cp->Find("package"); pk && pk->kind == JVal::Kind::String) projTitle = pk->strVal;
    }

    out.kind = isSch ? EdaDocKind::KiCadSch : EdaDocKind::KiCadPcb;
    out.formatTitle = isSch ? L"EasyEDA Standard Schematic (.json)" : L"EasyEDA Standard PCB (.json)";
    if (!projTitle.empty()) out.formatTitle += L" — " + PathUtils::Utf8ToWide(projTitle);

    std::unordered_map<std::string, int> netIds;
    auto getNetId = [&](std::string_view netSv) -> int {
        if (netSv.empty()) return 0;
        std::string s(netSv);
        auto it = netIds.find(s);
        if (it != netIds.end()) return it->second;
        int id = static_cast<int>(netIds.size() + 1);
        netIds[std::move(s)] = id;
        return id;
    };

    // a path's polylines as segments (EasyEDA y grows downwards, the board's upwards)
    auto emitPath = [&](std::string_view d, float width, EdaLayerId lid, int netId) {
        std::vector<std::vector<std::pair<float, float>>> polys;
        FlattenEasyEdaPath(d, polys);
        for (const auto& pl : polys) {
            for (size_t i = 0; i + 1 < pl.size() && out.traces.size() < 120000; ++i) {
                out.traces.push_back({ pl[i].first * kScale, -pl[i].second * kScale,
                                       pl[i + 1].first * kScale, -pl[i + 1].second * kScale, width, lid, netId });
            }
        }
    };

    auto processPcbPrim = [&](std::string_view prim, std::string* ioRefDes, std::string* ioVal) {
        auto f = SplitByChar(prim, '~');
        if (f.size() < 3) return;
        std::string_view cmd = f[0];

        if (cmd == "TRACK" && f.size() >= 5) {
            float w = std::clamp(ParseF32Sv(f[1], 1.0f) * kScale, 0.08f, 4.0f);
            EdaLayerId lid = MapEasyEdaStdLayer(std::atoi(std::string(f[2]).c_str()));
            int nid = getNetId(f[3]);
            std::vector<float> coords;
            ParseSpaceFloats(f[4], coords);
            for (size_t i = 0; i + 3 < coords.size() && out.traces.size() < 120000; i += 2) {
                out.traces.push_back({ coords[i] * kScale, -coords[i + 1] * kScale,
                                       coords[i + 2] * kScale, -coords[i + 3] * kScale, w, lid, nid });
            }
        } else if (cmd == "PAD" && f.size() >= 10) {
            // PAD~shape~cx~cy~w~h~layerId~net~pinNum~holeRadius~points~rotDeg
            std::string_view sh = f[1];
            float cx = ParseF32Sv(f[2]) * kScale;
            float cy = -ParseF32Sv(f[3]) * kScale;
            float pw = std::max(0.15f, ParseF32Sv(f[4], 4.0f) * kScale);
            float ph = std::max(0.15f, ParseF32Sv(f[5], 4.0f) * kScale);
            int lyr = std::atoi(std::string(f[6]).c_str());
            getNetId(f[7]);
            float holeD = std::max(0.0f, ParseF32Sv(f[9], 0.0f) * 2.0f * kScale);
            float rot = (f.size() >= 12) ? ParseF32Sv(f[11], 0.0f) : 0.0f;

            EdaPadPrim pad{};
            pad.x = cx; pad.y = cy; pad.w = pw; pad.h = ph;
            pad.rotDeg = rot;
            pad.drill = holeD;
            pad.shape = (sh == "RECT") ? 1 : ((sh == "OVAL") ? 3 : 0);
            pad.layer = (holeD > 0.05f || lyr == 11) ? EdaLayerId::PadsThrough : MapEasyEdaStdLayer(lyr);
            pad.pinName = PathUtils::Utf8ToWide(f[8]);
            pad.netName = PathUtils::Utf8ToWide(f[7]);
            out.pads.push_back(std::move(pad));
        } else if (cmd == "VIA" && f.size() >= 6) {
            float vx = ParseF32Sv(f[1]) * kScale;
            float vy = -ParseF32Sv(f[2]) * kScale;
            float diam = std::max(0.25f, ParseF32Sv(f[3], 2.4f) * kScale);
            int nid = getNetId(f[4]);
            float drill = std::max(0.12f, ParseF32Sv(f[5], 0.6f) * 2.0f * kScale);
            out.vias.push_back({ vx, vy, diam, drill, nid });
        } else if (cmd == "CIRCLE" && f.size() >= 6) {
            float cx = ParseF32Sv(f[1]) * kScale;
            float cy = -ParseF32Sv(f[2]) * kScale;
            float r  = std::max(0.1f, ParseF32Sv(f[3]) * kScale);
            float sw = std::clamp(ParseF32Sv(f[4], 1.0f) * kScale, 0.08f, 2.0f);
            EdaLayerId lid = MapEasyEdaStdLayer(std::atoi(std::string(f[5]).c_str()));
            out.circles.push_back({ cx, cy, r, sw, false, lid });
        } else if (cmd == "ARC" && f.size() >= 5) {
            // ARC~strokeWidth~layerId~net~path (M x y A rx ry rot large sweep x y)~helperDots~id~locked
            const float w = std::clamp(ParseF32Sv(f[1], 1.0f) * kScale, 0.08f, 4.0f);
            emitPath(f[4], w, MapEasyEdaStdLayer(std::atoi(std::string(f[2]).c_str())), getNetId(f[3]));
        } else if (cmd == "HOLE" && f.size() >= 4) {
            // HOLE~x~y~radius~id~locked: an unplated hole
            const float hx = ParseF32Sv(f[1]) * kScale, hy = -ParseF32Sv(f[2]) * kScale;
            const float hr = std::max(0.05f, ParseF32Sv(f[3], 1.0f) * kScale);
            out.circles.push_back({ hx, hy, hr, 0.1f, true, EdaLayerId::Drills });
        } else if ((cmd == "SOLIDREGION" && f.size() >= 4) || (cmd == "COPPERAREA" && f.size() >= 5)) {
            // SOLIDREGION~layerId~net~path~type~id; COPPERAREA~strokeWidth~layerId~net~path~clearance~fillStyle~id..
            const bool area = (cmd == "COPPERAREA");
            const EdaLayerId lid = MapEasyEdaStdLayer(std::atoi(std::string(f[area ? 2 : 1]).c_str()));
            const int nid = getNetId(f[area ? 3 : 2]);
            std::string path(f[area ? 4 : 3]);
            const size_t firstNonSpace = path.find_first_not_of(" \t");
            if (firstNonSpace != std::string::npos && std::isdigit(static_cast<unsigned char>(path[firstNonSpace])) == 0 &&
                path[firstNonSpace] != '-' && path[firstNonSpace] != '.') {
                emitPath(path, 0.18f, lid, nid);
            } else {
                emitPath("M " + path + " Z", 0.18f, lid, nid); // a bare point list is a closed outline too
            }
        } else if (cmd == "TEXT" && f.size() >= 11) {
            std::string_view tType = f[1]; // P=Prefix/RefDes, N=Name/Value, L=Label
            float tx = ParseF32Sv(f[2]) * kScale;
            float ty = -ParseF32Sv(f[3]) * kScale;
            EdaLayerId lid = MapEasyEdaStdLayer(std::atoi(std::string(f[7]).c_str()));
            std::string_view txt = f[10];
            if (ioRefDes && tType == "P" && !txt.empty()) *ioRefDes = std::string(txt);
            if (ioVal && tType == "N" && !txt.empty()) *ioVal = std::string(txt);
            if (!txt.empty() && (f.size() < 13 || f[12] != "none") && out.labels.size() < 8000) {
                out.labels.push_back({ tx, ty, 0.9f, lid, PathUtils::Utf8ToWide(txt) });
            }
        }
    };

    auto processSchPrim = [&](std::string_view prim, std::string* ioRefDes, std::string* ioVal) {
        auto f = SplitByChar(prim, '~');
        if (f.size() < 2) return;
        std::string_view cmd = f[0];

        if ((cmd == "A" || cmd == "PT") && f.size() >= 2) {
            // A~path (M x y A rx ry rot large sweep x y)~..., PT~path~...: symbol arcs and paths
            emitPath(f[1], 0.22f, EdaLayerId::SchSymbol, 0);
        } else if (cmd == "PG" && f.size() >= 2) {
            // PG~x y x y ...~...: a closed polygon
            emitPath("M " + std::string(f[1]) + " Z", 0.22f, EdaLayerId::SchSymbol, 0);
        } else if ((cmd == "W" || cmd == "B" || cmd == "PL") && f.size() >= 2) {
            std::vector<float> pts;
            ParseSpaceFloats(f[1], pts);
            EdaLayerId lid = (cmd == "PL") ? EdaLayerId::SchSymbol : EdaLayerId::SchWire;
            float sw = (cmd == "B") ? 0.50f : 0.25f;
            for (size_t i = 0; i + 3 < pts.size() && out.traces.size() < 120000; i += 2) {
                out.traces.push_back({ pts[i] * kScale, -pts[i + 1] * kScale,
                                       pts[i + 2] * kScale, -pts[i + 3] * kScale, sw, lid, 1 });
            }
        } else if (cmd == "R" && f.size() >= 7) {
            float x = ParseF32Sv(f[1]) * kScale;
            float y = -ParseF32Sv(f[2]) * kScale;
            float w = ParseF32Sv(f[5]) * kScale;
            float h = ParseF32Sv(f[6]) * kScale;
            out.traces.push_back({ x,     y,     x + w, y,     0.26f, EdaLayerId::SchSymbol, 0 });
            out.traces.push_back({ x + w, y,     x + w, y - h, 0.26f, EdaLayerId::SchSymbol, 0 });
            out.traces.push_back({ x + w, y - h, x,     y - h, 0.26f, EdaLayerId::SchSymbol, 0 });
            out.traces.push_back({ x,     y - h, x,     y,     0.26f, EdaLayerId::SchSymbol, 0 });
        } else if (cmd == "E" && f.size() >= 5) {
            float cx = ParseF32Sv(f[1]) * kScale;
            float cy = -ParseF32Sv(f[2]) * kScale;
            float r  = std::max(0.2f, ParseF32Sv(f[3]) * kScale);
            out.circles.push_back({ cx, cy, r, 0.22f, false, EdaLayerId::SchSymbol });
        } else if (cmd == "J" && f.size() >= 3) {
            float jx = ParseF32Sv(f[1]) * kScale;
            float jy = -ParseF32Sv(f[2]) * kScale;
            out.vias.push_back({ jx, jy, 0.65f, 0.0f, 0 });
        } else if (cmd == "N" && f.size() >= 6) {
            float nx = ParseF32Sv(f[1]) * kScale;
            float ny = -ParseF32Sv(f[2]) * kScale;
            getNetId(f[5]);
            out.labels.push_back({ nx, ny, 0.95f, EdaLayerId::SchLabel, PathUtils::Utf8ToWide(f[5]) });
        } else if (cmd == "P" && f.size() >= 6) {
            // EasyEDA Sch Pin: P~show~0~pinNum~x~y~rot~id^^dotX~dotY^^M x1 y1 L x2 y2...^^0~nx~ny~...~pinName
            auto sections = SplitBySubstr(prim, "^^");
            auto hdr = SplitByChar(sections[0], '~');
            float px = (hdr.size() >= 5) ? ParseF32Sv(hdr[4]) * kScale : 0.0f;
            float py = (hdr.size() >= 6) ? -ParseF32Sv(hdr[5]) * kScale : 0.0f;
            std::string pinDes = (hdr.size() >= 4) ? std::string(hdr[3]) : "";
            std::string pinName = pinDes;
            if (sections.size() >= 3) {
                std::vector<float> pts;
                ParseSpaceFloats(sections[2], pts);
                for (size_t i = 0; i + 3 < pts.size(); i += 2) {
                    out.traces.push_back({ pts[i] * kScale, -pts[i + 1] * kScale,
                                           pts[i + 2] * kScale, -pts[i + 3] * kScale, 0.24f, EdaLayerId::SchSymbol, 0 });
                }
            }
            if (sections.size() >= 4) {
                auto nf = SplitByChar(sections[3], '~');
                if (nf.size() >= 5 && !nf[4].empty()) pinName = std::string(nf[4]);
            }
            EdaPadPrim pad{};
            pad.x = px; pad.y = py; pad.w = 0.65f; pad.h = 0.65f;
            pad.layer = EdaLayerId::SchSymbol;
            pad.pinName = PathUtils::Utf8ToWide(pinName);
            out.pads.push_back(std::move(pad));
        } else if (cmd == "T" && f.size() >= 12) {
            std::string_view tKind = f[1]; // P=Prefix, N=Name/Value
            float tx = ParseF32Sv(f[2]) * kScale;
            float ty = -ParseF32Sv(f[3]) * kScale;
            std::string_view txt = f[11];
            if (ioRefDes && tKind == "P" && !txt.empty()) *ioRefDes = std::string(txt);
            if (ioVal && tKind == "N" && !txt.empty()) *ioVal = std::string(txt);
            if (!txt.empty() && out.labels.size() < 8000) {
                out.labels.push_back({ tx, ty, 0.9f, EdaLayerId::SchLabel, PathUtils::Utf8ToWide(txt) });
            }
        }
    };

    for (const auto& item : shapes->arrVal) {
        if (item.kind != JVal::Kind::String || item.strVal.empty()) continue;
        std::string_view s = item.strVal;
        if (s.rfind("LIB~", 0) == 0) {
            auto parts = SplitBySubstr(s, "#@$");
            auto libHdr = SplitByChar(parts[0], '~');
            float lx = (libHdr.size() >= 2) ? ParseF32Sv(libHdr[1]) * kScale : 0.0f;
            float ly = (libHdr.size() >= 3) ? -ParseF32Sv(libHdr[2]) * kScale : 0.0f;
            float rot = (libHdr.size() >= 5) ? ParseF32Sv(libHdr[4], 0.0f) : 0.0f;

            std::string pkgName = "EASYEDA_PKG";
            if (libHdr.size() >= 4) {
                auto kvPairs = SplitByChar(libHdr[3], '`');
                for (size_t k = 0; k + 1 < kvPairs.size(); k += 2) {
                    if (kvPairs[k] == "package") pkgName = std::string(kvPairs[k + 1]);
                }
            }

            std::string refDes, valStr;
            size_t padsBefore = out.pads.size();
            for (size_t pi = 1; pi < parts.size(); ++pi) {
                if (isSch) processSchPrim(parts[pi], &refDes, &valStr);
                else       processPcbPrim(parts[pi], &refDes, &valStr);
            }

            EdaComponent3D comp;
            comp.refDes = PathUtils::Utf8ToWide(refDes.empty() ? ("U" + std::to_string(out.components.size() + 1)) : refDes);
            comp.value = PathUtils::Utf8ToWide(valStr);
            comp.footprint = PathUtils::Utf8ToWide(pkgName);
            comp.x = lx; comp.y = ly;
            comp.rotDeg = rot;
            comp.pinCount = std::max<int>(2, static_cast<int>(out.pads.size() - padsBefore));
            comp.category = ClassifyComponent(comp.refDes, comp.footprint, comp.widthMm, comp.lengthMm, comp.heightMm, comp.pinCount);
            out.components.push_back(std::move(comp));
        } else {
            if (isSch) processSchPrim(s, nullptr, nullptr);
            else       processPcbPrim(s, nullptr, nullptr);
        }
    }

    if (out.traces.empty() && out.pads.empty() && out.vias.empty() && out.components.empty() && out.circles.empty()) {
        out = ParsedEdaBoard{};
        return false;
    }
    out.netCount = std::max<size_t>(1, netIds.empty() ? out.components.size() : netIds.size());
    return true;
}

inline bool ParseEasyEdaStdJsonFile(const uint8_t* data, size_t size, ParsedEdaBoard& out) {
    if (!data || size < 16 || size > 64 * 1024 * 1024) return false;
    std::string_view sv(reinterpret_cast<const char*>(data), size);
    if (sv.find("[\"DOCTYPE\"") != std::string_view::npos || sv.find("[ \"DOCTYPE\"") != std::string_view::npos) {
        return false;
    }
    // 4. EasyEDA Standard JSON (.json)
    if (!IsLikelyEasyEdaJsonBytes(data, size)) {
        return false;
    }
    return ParseEasyEdaStandardJson(sv, out);
}

} // namespace Formats
