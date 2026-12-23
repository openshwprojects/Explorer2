#pragma once
// KiCadPcb.h — KiCad S-Expression PCB Layout (.kicad_pcb) Reader
// NOTE: Included inside `namespace Explorer2` in src/EdaReaders.cpp. Do NOT add `#include` directives here.

inline bool ParseKiCadPcb(std::string_view txt, ParsedEdaBoard& out) {
    using namespace DetailKiCadSExpr;
    if (txt.find('\0') != std::string_view::npos) return false;
    txt = ReaderText::StripUtf8Bom(txt);
    if (txt.find("(kicad_pcb") == std::string_view::npos) {
        return false;
    }

    out.kind = EdaDocKind::KiCadPcb;
    out.formatTitle = L"KiCad PCB Layout (.kicad_pcb)";

    size_t pos = 0;
    while (pos < txt.size()) {
        size_t openP = txt.find('(', pos);
        if (openP == std::string_view::npos || openP + 2 >= txt.size()) break;

        size_t kwEnd = openP + 1;
        while (kwEnd < txt.size() && txt[kwEnd] > ' ' && txt[kwEnd] != '(' && txt[kwEnd] != ')') ++kwEnd;
        std::string_view kw = txt.substr(openP + 1, kwEnd - (openP + 1));

        if (kw == "segment" || kw == "arc" || kw == "gr_line" || kw == "gr_rect" ||
            kw == "gr_circle" || kw == "gr_arc" || kw == "gr_poly" || kw == "gr_text")
        {
            size_t closeP = FindMatchingParen(txt, openP);
            if (closeP == std::string_view::npos) break;
            ParseKiCadGraphicSExprBlock(kw, txt.substr(openP, closeP - openP + 1), out);
            pos = closeP + 1;
            continue;
        }

        if (kw == "via") {
            size_t closeP = FindMatchingParen(txt, openP);
            if (closeP == std::string_view::npos) break;
            std::string_view blk = txt.substr(openP, closeP - openP + 1);
            float vx = 0.0f, vy = 0.0f, sz = 0.8f, dr = 0.4f;
            if (ExtractSExprFloats(blk, "(at ", vx, vy)) {
                ExtractSExprSingleFloat(blk, "(size ", sz);
                ExtractSExprSingleFloat(blk, "(drill ", dr);
                out.vias.push_back({ vx, -vy, std::max(0.3f, sz), std::max(0.15f, dr), 0 });
            }
            pos = closeP + 1;
            continue;
        }

        if (kw == "net") {
            size_t closeP = FindMatchingParen(txt, openP);
            if (closeP == std::string_view::npos) break;
            ++out.netCount;
            pos = closeP + 1;
            continue;
        }

        // Copper pour: (zone (net N) (layer "F.Cu") | (layers ...) ... (polygon (pts ...)) (filled_polygon (layer ..)
        // (pts (xy x y) ...)) ...). The filled polygons are what the board carries (hatched here); a zone that was never
        // filled shows its outline. Its (net N) is a reference, not a net of its own
        if (kw == "zone") {
            size_t closeP = FindMatchingParen(txt, openP);
            if (closeP == std::string_view::npos) break;
            const std::string_view zoneBlk = txt.substr(openP, closeP - openP + 1);
            // The zone's own layer: "(layer X)" at the top, else the first of "(layers X Y)" (KiCad 6+ multi-layer)
            std::string zoneLayer = ExtractSExprQuotedOrAtom(zoneBlk, "(layer ");
            if (zoneLayer.empty()) zoneLayer = ExtractSExprQuotedOrAtom(zoneBlk, "(layers ");
            auto readPts = [](std::string_view blk, std::vector<std::pair<float, float>>& pts) {
                pts.clear();
                size_t p = blk.find("(pts");
                while (p != std::string_view::npos && pts.size() < 200000) {
                    p = blk.find("(xy ", p);
                    if (p == std::string_view::npos) break;
                    float x = 0.0f, y = 0.0f;
                    if (ExtractSExprFloats(blk.substr(p, 96), "(xy ", x, y) && std::isfinite(x) && std::isfinite(y)) {
                        pts.push_back({ x, -y });
                    }
                    p += 4;
                }
            };
            std::vector<std::pair<float, float>> pts;
            bool anyFill = false;
            for (size_t fp = zoneBlk.find("(filled_polygon"); fp != std::string_view::npos;
                 fp = zoneBlk.find("(filled_polygon", fp + 1)) {
                const size_t fe = FindMatchingParen(zoneBlk, fp);
                if (fe == std::string_view::npos) break;
                const std::string_view polyBlk = zoneBlk.substr(fp, fe - fp + 1);
                std::string lyr = ExtractSExprQuotedOrAtom(polyBlk, "(layer ");
                if (lyr.empty()) lyr = zoneLayer;
                const EdaLayerId lid = MapKiCadLayer(lyr);
                readPts(polyBlk, pts);
                if (pts.size() < 3) continue;
                anyFill = true;
                for (size_t k = 0; k < pts.size(); ++k) {
                    const auto& a = pts[k];
                    const auto& b = pts[(k + 1) % pts.size()];
                    out.traces.push_back({ a.first, a.second, b.first, b.second, 0.15f, lid, 0 });
                }
                Formats::DetailBoardFabEda::HatchPolygonHorizontal(pts, lid, 0, out, 40.0f, 0.20f, 1.0f, 0.75f);
            }
            if (!anyFill) {
                const size_t op = zoneBlk.find("(polygon");
                const size_t oe = (op == std::string_view::npos) ? op : FindMatchingParen(zoneBlk, op);
                if (oe != std::string_view::npos) {
                    readPts(zoneBlk.substr(op, oe - op + 1), pts);
                    const EdaLayerId lid = MapKiCadLayer(zoneLayer);
                    for (size_t k = 0; pts.size() >= 2 && k < pts.size(); ++k) {
                        const auto& a = pts[k];
                        const auto& b = pts[(k + 1) % pts.size()];
                        out.traces.push_back({ a.first, a.second, b.first, b.second, 0.10f, lid, 0 });
                    }
                }
            }
            pos = closeP + 1;
            continue;
        }

        if (kw == "footprint" || kw == "module") {
            size_t closeP = FindMatchingParen(txt, openP);
            if (closeP == std::string_view::npos) break;
            ParseKiCadFootprintSExprBlock(kw, txt.substr(openP, closeP - openP + 1), out);
            pos = closeP + 1;
            continue;
        }

        pos = kwEnd;
    }

    FinalizeBoardBounds(out);
    out.valid = (!out.traces.empty() || !out.pads.empty() || !out.components.empty() ||
                 !out.vias.empty()   || !out.circles.empty());
    return out.valid;
}
