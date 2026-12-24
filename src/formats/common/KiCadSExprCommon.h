#pragma once
// KiCadSExprCommon.h — KiCad S-expressions: fields, layers, arcs, graphics and footprints
// Part of EdaFormatCommon.h, which includes it in order; not included on its own.

namespace DetailKiCadSExpr {

// Fast S-expression helpers for KiCad (.kicad_pcb, .kicad_sch, .kicad_mod)
inline size_t FindMatchingParen(std::string_view sv, size_t openPos) {
    int depth = 0;
    bool inQuotes = false;
    for (size_t i = openPos; i < sv.size(); ++i) {
        char c = sv[i];
        if (c == '"' && (i == 0 || sv[i - 1] != '\\')) {
            inQuotes = !inQuotes;
        } else if (!inQuotes) {
            if (c == '(') ++depth;
            else if (c == ')') {
                --depth;
                if (depth == 0) return i;
            }
        }
    }
    return std::string_view::npos;
}

inline bool ExtractSExprFloats(std::string_view block, std::string_view key, float& f1, float& f2, float* f3 = nullptr) {
    size_t pos = block.find(key);
    if (pos == std::string_view::npos) return false;
    pos += key.size();
    char buf[96] = {};
    size_t end = block.find(')', pos);
    if (end == std::string_view::npos) return false;
    size_t len = std::min<size_t>(end - pos, 95);
    std::memcpy(buf, block.data() + pos, len);
    char* p = buf;
    char* next = nullptr;
    f1 = std::strtof(p, &next);
    if (next == p) return false;
    p = next;
    f2 = std::strtof(p, &next);
    if (f3 && next != p) {
        p = next;
        *f3 = std::strtof(p, &next);
    }
    return true;
}

inline bool ExtractSExprSingleFloat(std::string_view block, std::string_view key, float& outVal) {
    size_t pos = block.find(key);
    if (pos == std::string_view::npos) return false;
    pos += key.size();
    size_t end = block.find(')', pos);
    if (end == std::string_view::npos) return false;
    char buf[48] = {};
    std::memcpy(buf, block.data() + pos, std::min<size_t>(end - pos, 47));
    char* ep = nullptr;
    float v = std::strtof(buf, &ep);
    if (ep == buf) return false;
    outVal = v;
    return true;
}

inline std::string ExtractSExprQuotedOrAtom(std::string_view block, std::string_view prefix) {
    size_t pos = block.find(prefix);
    if (pos == std::string_view::npos) return "";
    pos += prefix.size();
    while (pos < block.size() && (block[pos] == ' ' || block[pos] == '\t')) ++pos;
    if (pos >= block.size()) return "";
    if (block[pos] == '"') {
        ++pos;
        size_t endQ = block.find('"', pos);
        if (endQ == std::string_view::npos) return "";
        return std::string(block.substr(pos, endQ - pos));
    }
    size_t endA = pos;
    while (endA < block.size() && block[endA] != ' ' && block[endA] != ')' && block[endA] != '\r' && block[endA] != '\n') {
        ++endA;
    }
    return std::string(block.substr(pos, endA - pos));
}

inline EdaLayerId MapKiCadLayer(std::string_view lyr) {
    if (lyr.find("F.Cu") != std::string_view::npos || lyr.find("*.Cu") != std::string_view::npos) return EdaLayerId::TopCopper;
    if (lyr.find("B.Cu") != std::string_view::npos) return EdaLayerId::BottomCopper;
    if (lyr.find("Edge.Cuts") != std::string_view::npos) return EdaLayerId::EdgeCuts;
    if (lyr.find(".Cu") != std::string_view::npos) return EdaLayerId::InnerCopper;
    // Back-side silk, fab, courtyard, mask, paste and adhesive layers belong to the bottom, not the top
    if (lyr.find("B.") != std::string_view::npos) return EdaLayerId::BottomSilk;
    return EdaLayerId::TopSilk;
}

inline float ExtractKiCadStrokeWidth(std::string_view blk, float defW = 0.20f) {
    float w = defW, dummy = 0.0f;
    if (!ExtractSExprFloats(blk, "(width ", w, dummy)) {
        ExtractSExprSingleFloat(blk, "(width ", w);
    }
    if (w <= 0.01f) {
        ExtractSExprSingleFloat(blk, "(stroke (width ", w);
    }
    return std::isfinite(w) ? std::max(0.12f, w) : defW;
}

inline void AppendKiCadArc3Pt(
    std::vector<EdaTraceSeg>& dst,
    float x1, float y1, float xm, float ym, float x2, float y2,
    float w, EdaLayerId lid, int netId = 0)
{
    if (!std::isfinite(x1) || !std::isfinite(y1) || !std::isfinite(xm) ||
        !std::isfinite(ym) || !std::isfinite(x2) || !std::isfinite(y2))
    {
        return;
    }
    const double d = 2.0 * (static_cast<double>(x1) * (ym - y2) +
                            static_cast<double>(xm) * (y2 - y1) +
                            static_cast<double>(x2) * (y1 - ym));
    if (std::fabs(d) < 1e-6) {
        dst.push_back({ x1, y1, xm, ym, w, lid, netId });
        dst.push_back({ xm, ym, x2, y2, w, lid, netId });
        return;
    }
    const double s1 = static_cast<double>(x1) * x1 + static_cast<double>(y1) * y1;
    const double sm = static_cast<double>(xm) * xm + static_cast<double>(ym) * ym;
    const double s2 = static_cast<double>(x2) * x2 + static_cast<double>(y2) * y2;
    const double cx = (s1 * (ym - y2) + sm * (y2 - y1) + s2 * (y1 - ym)) / d;
    const double cy = (s1 * (x2 - xm) + sm * (x1 - x2) + s2 * (xm - x1)) / d;
    const double r  = std::hypot(x1 - cx, y1 - cy);
    if (!std::isfinite(r) || r < 1e-4 || r > 1e5) {
        dst.push_back({ x1, y1, x2, y2, w, lid, netId });
        return;
    }

    const double a1 = std::atan2(y1 - cy, x1 - cx);
    const double am = std::atan2(ym - cy, xm - cx);
    const double a2 = std::atan2(y2 - cy, x2 - cx);
    constexpr double kTwoPi = 6.28318530717958647692;
    auto normPos = [&](double a) {
        while (a < 0.0) a += kTwoPi;
        while (a >= kTwoPi) a -= kTwoPi;
        return a;
    };
    const double ccwMid = normPos(am - a1);
    const double ccwEnd = normPos(a2 - a1);
    const double sweep  = (ccwMid <= ccwEnd) ? ccwEnd : (ccwEnd - kTwoPi);
    const int steps = std::clamp(static_cast<int>(std::ceil(std::fabs(sweep) / 0.22)), 4, 32);
    float px = x1, py = y1;
    for (int i = 1; i <= steps; ++i) {
        const double ang = a1 + sweep * (static_cast<double>(i) / steps);
        float nx = (i == steps) ? x2 : static_cast<float>(cx + r * std::cos(ang));
        float ny = (i == steps) ? y2 : static_cast<float>(cy + r * std::sin(ang));
        dst.push_back({ px, py, nx, ny, w, lid, netId });
        px = nx; py = ny;
    }
}

inline void AppendKiCadArcCenterEndAngle(
    std::vector<EdaTraceSeg>& dst,
    float cx, float cy, float sx, float sy, float sweepDeg,
    float w, EdaLayerId lid, int netId = 0)
{
    const float r = std::hypot(sx - cx, sy - cy);
    if (!std::isfinite(r) || r < 1e-4f || std::fabs(sweepDeg) < 0.5f) return;
    const float a0 = std::atan2(sy - cy, sx - cx);
    const float sweepRad = sweepDeg * 3.14159265f / 180.0f;
    const int steps = std::clamp(static_cast<int>(std::ceil(std::fabs(sweepDeg) / 12.0f)), 4, 32);
    float px = sx, py = sy;
    for (int i = 1; i <= steps; ++i) {
        const float ang = a0 + sweepRad * (static_cast<float>(i) / steps);
        const float nx = cx + r * std::cos(ang);
        const float ny = cy + r * std::sin(ang);
        dst.push_back({ px, py, nx, ny, w, lid, netId });
        px = nx; py = ny;
    }
}

inline void ExtractKiCadPtsList(std::string_view blk, std::vector<std::pair<float, float>>& outPts) {
    outPts.clear();
    size_t ptsPos = blk.find("(pts");
    if (ptsPos == std::string_view::npos) return;
    size_t ptsClose = FindMatchingParen(blk, ptsPos);
    if (ptsClose == std::string_view::npos) return;
    std::string_view ptsBlk = blk.substr(ptsPos, ptsClose - ptsPos + 1);
    size_t p = 4;
    while (p < ptsBlk.size() && outPts.size() < 4096) {
        size_t xyPos = ptsBlk.find("(xy ", p);
        if (xyPos == std::string_view::npos) break;
        float x = 0.0f, y = 0.0f;
        if (ExtractSExprFloats(ptsBlk.substr(xyPos), "(xy ", x, y) && std::isfinite(x) && std::isfinite(y)) {
            outPts.emplace_back(x, y);
        }
        size_t xyEnd = ptsBlk.find(')', xyPos + 4);
        p = (xyEnd == std::string_view::npos) ? ptsBlk.size() : (xyEnd + 1);
    }
}

inline void ParseKiCadGraphicSExprBlock(std::string_view kw, std::string_view blk, ParsedEdaBoard& out) {
    const float w = ExtractKiCadStrokeWidth(blk, 0.22f);
    const std::string lyr = ExtractSExprQuotedOrAtom(blk, "(layer ");
    const EdaLayerId lid = MapKiCadLayer(lyr);

    if (kw == "gr_circle" || kw == "fp_circle") {
        float cx = 0.0f, cy = 0.0f, ex = 0.0f, ey = 0.0f;
        if (ExtractSExprFloats(blk, "(center ", cx, cy) && ExtractSExprFloats(blk, "(end ", ex, ey)) {
            const float r = std::hypot(ex - cx, ey - cy);
            if (std::isfinite(r) && r > 0.02f) {
                const bool filled = (blk.find("(fill solid)") != std::string_view::npos ||
                                     blk.find("(fill yes)") != std::string_view::npos);
                out.circles.push_back({ cx, -cy, r, w, filled, lid });
            }
        }
        return;
    }

    if (kw == "arc" || kw == "gr_arc" || kw == "fp_arc") {
        float x1 = 0.0f, y1 = 0.0f, xm = 0.0f, ym = 0.0f, x2 = 0.0f, y2 = 0.0f, angDeg = 0.0f;
        if (ExtractSExprFloats(blk, "(start ", x1, y1) && ExtractSExprFloats(blk, "(end ", x2, y2)) {
            if (ExtractSExprFloats(blk, "(mid ", xm, ym)) {
                AppendKiCadArc3Pt(out.traces, x1, -y1, xm, -ym, x2, -y2, w, lid, 0);
            } else if (ExtractSExprSingleFloat(blk, "(angle ", angDeg)) {
                // KiCad 5 legacy arc: (start cx cy) is center, (end sx sy) is start point, (angle deg) CW in Y-down -> -deg in Y-up
                AppendKiCadArcCenterEndAngle(out.traces, x1, -y1, x2, -y2, -angDeg, w, lid, 0);
            }
        }
        return;
    }

    if (kw == "gr_poly" || kw == "fp_poly") {
        std::vector<std::pair<float, float>> pts;
        ExtractKiCadPtsList(blk, pts);
        if (pts.size() >= 2) {
            for (size_t i = 0; i + 1 < pts.size(); ++i) {
                out.traces.push_back({ pts[i].first, -pts[i].second, pts[i + 1].first, -pts[i + 1].second, w, lid, 0 });
            }
            if (pts.size() >= 3) {
                out.traces.push_back({ pts.back().first, -pts.back().second, pts.front().first, -pts.front().second, w, lid, 0 });
            }
        }
        return;
    }

    if (kw == "gr_text") {
        std::string txt = ExtractSExprQuotedOrAtom(blk, "(gr_text ");
        float tx = 0.0f, ty = 0.0f;
        if (!txt.empty() && ExtractSExprFloats(blk, "(at ", tx, ty) && out.labels.size() < 4096) {
            out.labels.push_back({ tx, -ty, 1.0f, lid, PathUtils::Utf8ToWide(txt) });
        }
        return;
    }

    float x1 = 0.0f, y1 = 0.0f, x2 = 0.0f, y2 = 0.0f;
    if (ExtractSExprFloats(blk, "(start ", x1, y1) && ExtractSExprFloats(blk, "(end ", x2, y2)) {
        if (kw == "gr_rect" || kw == "fp_rect") {
            DrawEdaBoxRect(out, x1, -y1, x2, -y2, w, lid, 0);
        } else {
            out.traces.push_back({ x1, -y1, x2, -y2, w, lid, 0 });
        }
    }
}

inline void ParseKiCadFootprintSExprBlock(std::string_view kw, std::string_view blk, ParsedEdaBoard& out) {
    EdaComponent3D comp;
    std::string pkgName = ExtractSExprQuotedOrAtom(blk, kw == "footprint" ? "(footprint " : "(module ");
    size_t colon = pkgName.find(':');
    if (colon != std::string::npos) pkgName = pkgName.substr(colon + 1);
    comp.footprint = PathUtils::Utf8ToWide(pkgName);

    float fx = 0.0f, fy = 0.0f, frot = 0.0f;
    ExtractSExprFloats(blk, "(at ", fx, fy, &frot);
    comp.x = fx;
    comp.y = -fy;
    comp.rotDeg = frot;

    std::string lyr = ExtractSExprQuotedOrAtom(blk, "(layer ");
    comp.bottomSide = (lyr.find("B.Cu") != std::string_view::npos);

    std::string refStr = ExtractSExprQuotedOrAtom(blk, "(fp_text reference ");
    if (refStr.empty()) refStr = ExtractSExprQuotedOrAtom(blk, "(property \"Reference\" ");
    std::string valStr = ExtractSExprQuotedOrAtom(blk, "(fp_text value ");
    if (valStr.empty()) valStr = ExtractSExprQuotedOrAtom(blk, "(property \"Value\" ");
    comp.refDes = PathUtils::Utf8ToWide(refStr.empty() ? "U?" : refStr);
    comp.value = PathUtils::Utf8ToWide(valStr);

    float rad = comp.rotDeg * 3.14159265f / 180.0f;
    float cs = std::cos(rad);
    float sn = std::sin(rad);
    float minPx = 1e9f, minPy = 1e9f, maxPx = -1e9f, maxPy = -1e9f;

    auto xfLocalToBoard = [&](float lx, float lyRaw, float& bx, float& by) {
        const float ly = -lyRaw;
        bx = comp.x + (lx * cs - ly * sn);
        by = comp.y + (lx * sn + ly * cs);
        minPx = std::min(minPx, lx); maxPx = std::max(maxPx, lx);
        minPy = std::min(minPy, ly); maxPy = std::max(maxPy, ly);
    };

    size_t subPos = 1 + kw.size();
    while (subPos < blk.size()) {
        size_t subOpen = blk.find('(', subPos);
        if (subOpen == std::string_view::npos || subOpen + 2 >= blk.size()) break;
        size_t subKwEnd = subOpen + 1;
        while (subKwEnd < blk.size() && blk[subKwEnd] > ' ' && blk[subKwEnd] != '(' && blk[subKwEnd] != ')') ++subKwEnd;
        std::string_view subKw = blk.substr(subOpen + 1, subKwEnd - (subOpen + 1));

        if (subKw == "pad") {
            size_t subClose = FindMatchingParen(blk, subOpen);
            if (subClose == std::string_view::npos) break;
            std::string_view padBlk = blk.substr(subOpen, subClose - subOpen + 1);
            std::string pinNm = ExtractSExprQuotedOrAtom(padBlk, "(pad ");
            float px = 0.0f, py = 0.0f, prot = 0.0f, pw = 1.0f, ph = 1.0f, dr = 0.0f, dummy = 0.0f;
            if (ExtractSExprFloats(padBlk, "(at ", px, py, &prot)) {
                ExtractSExprFloats(padBlk, "(size ", pw, ph);
                if (!ExtractSExprFloats(padBlk, "(drill ", dr, dummy)) {
                    ExtractSExprSingleFloat(padBlk, "(drill ", dr);
                }
                float ly = -py;
                float bx = comp.x + (px * cs - ly * sn);
                float by = comp.y + (px * sn + ly * cs);
                EdaPadPrim pad;
                pad.x = bx;
                pad.y = by;
                pad.w = std::max(0.2f, pw);
                pad.h = std::max(0.2f, ph);
                pad.drill = dr;
                pad.rotDeg = prot;
                pad.pinName = PathUtils::Utf8ToWide(pinNm);
                // (pad <name> <type> <shape> ...): circle, oval (a stadium), roundrect (KiCad 6+ default) or rect
                const std::string_view padHead = padBlk.substr(0, std::min(padBlk.size(), padBlk.find('(', 1)));
                pad.shape = (padHead.find(" circle") != std::string_view::npos) ? 0
                          : (padHead.find(" oval") != std::string_view::npos) ? 3
                          : (padHead.find(" roundrect") != std::string_view::npos) ? 2 : 1;
                if (padBlk.find("thru_hole") != std::string_view::npos || dr > 0.05f) {
                    pad.layer = EdaLayerId::PadsThrough;
                } else {
                    pad.layer = comp.bottomSide ? EdaLayerId::BottomCopper : EdaLayerId::TopCopper;
                }
                out.pads.push_back(pad);
                ++comp.pinCount;
                minPx = std::min(minPx, px - pw * 0.5f);
                maxPx = std::max(maxPx, px + pw * 0.5f);
                minPy = std::min(minPy, ly - ph * 0.5f);
                maxPy = std::max(maxPy, ly + ph * 0.5f);
            }
            subPos = subClose + 1;
            continue;
        } else if (subKw == "fp_line" || subKw == "fp_rect" || subKw == "fp_circle" ||
                   subKw == "fp_arc"  || subKw == "fp_poly")
        {
            size_t subClose = FindMatchingParen(blk, subOpen);
            if (subClose == std::string_view::npos) break;
            std::string_view gBlk = blk.substr(subOpen, subClose - subOpen + 1);
            const float sw = ExtractKiCadStrokeWidth(gBlk, 0.15f);
            const std::string subLyr = ExtractSExprQuotedOrAtom(gBlk, "(layer ");
            const EdaLayerId silkLayer = subLyr.empty()
                ? (comp.bottomSide ? EdaLayerId::BottomSilk : EdaLayerId::TopSilk)
                : MapKiCadLayer(subLyr);

            if (subKw == "fp_line" || subKw == "fp_rect") {
                float x1 = 0.0f, y1 = 0.0f, x2 = 0.0f, y2 = 0.0f;
                if (ExtractSExprFloats(gBlk, "(start ", x1, y1) && ExtractSExprFloats(gBlk, "(end ", x2, y2)) {
                    if (subKw == "fp_line") {
                        float bx1 = 0, by1 = 0, bx2 = 0, by2 = 0;
                        xfLocalToBoard(x1, y1, bx1, by1);
                        xfLocalToBoard(x2, y2, bx2, by2);
                        out.traces.push_back({ bx1, by1, bx2, by2, sw, silkLayer, 0 });
                    } else {
                        float c0x = 0, c0y = 0, c1x = 0, c1y = 0, c2x = 0, c2y = 0, c3x = 0, c3y = 0;
                        xfLocalToBoard(x1, y1, c0x, c0y);
                        xfLocalToBoard(x2, y1, c1x, c1y);
                        xfLocalToBoard(x2, y2, c2x, c2y);
                        xfLocalToBoard(x1, y2, c3x, c3y);
                        out.traces.push_back({ c0x, c0y, c1x, c1y, sw, silkLayer, 0 });
                        out.traces.push_back({ c1x, c1y, c2x, c2y, sw, silkLayer, 0 });
                        out.traces.push_back({ c2x, c2y, c3x, c3y, sw, silkLayer, 0 });
                        out.traces.push_back({ c3x, c3y, c0x, c0y, sw, silkLayer, 0 });
                    }
                }
            } else if (subKw == "fp_circle") {
                float cx = 0.0f, cy = 0.0f, ex = 0.0f, ey = 0.0f;
                if (ExtractSExprFloats(gBlk, "(center ", cx, cy) && ExtractSExprFloats(gBlk, "(end ", ex, ey)) {
                    const float r = std::hypot(ex - cx, ey - cy);
                    if (std::isfinite(r) && r > 0.02f) {
                        float bcx = 0, bcy = 0;
                        xfLocalToBoard(cx, cy, bcx, bcy);
                        minPx = std::min(minPx, cx - r); maxPx = std::max(maxPx, cx + r);
                        minPy = std::min(minPy, -cy - r); maxPy = std::max(maxPy, -cy + r);
                        out.circles.push_back({ bcx, bcy, r, sw, false, silkLayer });
                    }
                }
            } else if (subKw == "fp_arc") {
                float x1 = 0.0f, y1 = 0.0f, xm = 0.0f, ym = 0.0f, x2 = 0.0f, y2 = 0.0f, angDeg = 0.0f;
                if (ExtractSExprFloats(gBlk, "(start ", x1, y1) && ExtractSExprFloats(gBlk, "(end ", x2, y2)) {
                    if (ExtractSExprFloats(gBlk, "(mid ", xm, ym)) {
                        float bx1 = 0, by1 = 0, bxm = 0, bym = 0, bx2 = 0, by2 = 0;
                        xfLocalToBoard(x1, y1, bx1, by1);
                        xfLocalToBoard(xm, ym, bxm, bym);
                        xfLocalToBoard(x2, y2, bx2, by2);
                        AppendKiCadArc3Pt(out.traces, bx1, by1, bxm, bym, bx2, by2, sw, silkLayer, 0);
                    } else if (ExtractSExprSingleFloat(gBlk, "(angle ", angDeg)) {
                        float bcx = 0, bcy = 0, bsx = 0, bsy = 0;
                        xfLocalToBoard(x1, y1, bcx, bcy);
                        xfLocalToBoard(x2, y2, bsx, bsy);
                        AppendKiCadArcCenterEndAngle(out.traces, bcx, bcy, bsx, bsy, -angDeg, sw, silkLayer, 0);
                    }
                }
            } else if (subKw == "fp_poly") {
                std::vector<std::pair<float, float>> pts;
                ExtractKiCadPtsList(gBlk, pts);
                if (pts.size() >= 2) {
                    std::vector<std::pair<float, float>> bpts(pts.size());
                    for (size_t i = 0; i < pts.size(); ++i) {
                        xfLocalToBoard(pts[i].first, pts[i].second, bpts[i].first, bpts[i].second);
                    }
                    for (size_t i = 0; i + 1 < bpts.size(); ++i) {
                        out.traces.push_back({ bpts[i].first, bpts[i].second, bpts[i + 1].first, bpts[i + 1].second, sw, silkLayer, 0 });
                    }
                    if (bpts.size() >= 3) {
                        out.traces.push_back({ bpts.back().first, bpts.back().second, bpts.front().first, bpts.front().second, sw, silkLayer, 0 });
                    }
                }
            }
            subPos = subClose + 1;
            continue;
        }
        subPos = subKwEnd;
    }

    if (minPx < maxPx && minPy < maxPy) {
        comp.widthMm = std::clamp(maxPx - minPx, 1.0f, 40.0f);
        comp.lengthMm = std::clamp(maxPy - minPy, 0.8f, 40.0f);
    }
    comp.category = ClassifyComponent(comp.refDes, comp.footprint, comp.widthMm, comp.lengthMm, comp.heightMm, comp.pinCount);
    out.labels.push_back({ comp.x, comp.y, 1.0f, comp.bottomSide ? EdaLayerId::BottomSilk : EdaLayerId::TopSilk, comp.refDes });
    out.components.push_back(std::move(comp));
}

} // namespace DetailKiCadSExpr
