#pragma once
// MentorPadsAscii.h — Mentor Graphics / Siemens PADS Layout ASCII (.pads / .asc, "!PADS-POWERPCB-V9.5-MILS!") reader
// Reads the units (MILS, METRIC, INCHES and BASIC = 1/38100 mil), the *VIA* table, *PARTDECAL* footprints (outline
// pieces with arcs, text / label entries, terminals, pad stacks with finger shapes), *PARTTYPE* -> decal names,
// *PART* placements (top and mirrored bottom, label entries skipped), *LINES* items (board outline, copper, 2D lines
// and their text, corners relative to the item's origin) and *ROUTE* / *SIGNAL* tracks: one corner per line
// ("x y layer width flags [CW|CCW] [via]"), the segment taking the layer of the corner it starts at, a corner marked
// CW / CCW being the centre of an arc to the next corner, layer 0 (unrouted) and 65 (pad end) drawing nothing.

namespace Formats {

namespace DetailMentorPads {

struct PadsPin {
    float rx = 0.0f;
    float ry = 0.0f;
    float wMm = 1.2f;
    float hMm = 1.2f;
    float rotDeg = 0.0f;   // finger orientation
    float offMm = 0.0f;    // finger offset along its orientation
    float drillMm = 0.0f;
    uint8_t shape = 0;     // 0=circle, 1=rect, 2=roundrect, 3=oval
    bool sized = false;
    std::wstring pinNum;
};

struct PadsDecal {
    std::vector<PadsPin> pins;
    std::vector<EdaTraceSeg> outline;   // decal units already turned into mm, part-local
    std::vector<EdaCirclePrim> circles;
};

struct PadsVia {
    float diaMm = 0.6f;
    float drillMm = 0.3f;
};

inline float UnitScaleToMm(std::string_view tok, float curScale) {
    if (ReaderText::AsciiEqCI(tok, "METRIC") || ReaderText::AsciiEqCI(tok, "MM")) return 1.0f;
    if (ReaderText::AsciiEqCI(tok, "MILS") || ReaderText::AsciiEqCI(tok, "MIL")) return 0.0254f;
    if (ReaderText::AsciiEqCI(tok, "INCHES") || ReaderText::AsciiEqCI(tok, "INCH")) return 25.4f;
    if (ReaderText::AsciiEqCI(tok, "BASIC")) return 25.4f / 38100000.0f; // 38 100 000 basic units per inch
    return curScale;
}

inline EdaLayerId MapPadsLayer(int lyr) {
    if (lyr <= 1) return EdaLayerId::TopCopper;
    if (lyr == 2) return EdaLayerId::BottomCopper;
    if (lyr >= 26 && lyr <= 29) return EdaLayerId::TopSilk;
    return EdaLayerId::InnerCopper;
}

inline std::vector<std::string_view> Tokens(std::string_view line) {
    std::vector<std::string_view> t;
    std::string_view rem = line, tk;
    while (t.size() < 64 && ReaderText::NextTokenSv(rem, tk)) t.push_back(tk);
    return t;
}

inline bool Num(std::string_view tk, float& v) { return ReaderText::ParseFloatSv(tk, v) && std::isfinite(v); }

inline bool IsNumberToken(std::string_view tk) {
    float v = 0.0f;
    return !tk.empty() && (std::isdigit(static_cast<unsigned char>(tk[0])) || tk[0] == '-' || tk[0] == '+' || tk[0] == '.') && Num(tk, v);
}

// Points of an arc around (cx, cy) from angle a0 sweeping by sweep (radians), without its start point
inline void ArcPoints(float cx, float cy, float r, float a0, float sweep, std::vector<std::pair<float, float>>& pts) {
    const int segs = std::clamp(static_cast<int>(std::ceil(std::fabs(sweep) / (3.14159265f / 18.0f))), 1, 72);
    for (int k = 1; k <= segs; ++k) {
        const float a = a0 + sweep * static_cast<float>(k) / static_cast<float>(segs);
        pts.push_back({ cx + r * std::cos(a), cy + r * std::sin(a) });
    }
}

// A piece corner line "x y" or, for an arc, "x y beginAngle sweepAngle bx1 by1 bx2 by2" (tenths of a degree; the
// arc's bounding box gives its centre and radius): appends the corner and, for an arc, the arc's points after it
inline bool AppendPieceCorner(const std::vector<std::string_view>& t, float scale, float ox, float oy,
                              std::vector<std::pair<float, float>>& pts) {
    float x = 0.0f, y = 0.0f;
    if (t.size() < 2 || !Num(t[0], x) || !Num(t[1], y)) return false;
    pts.push_back({ ox + x * scale, oy + y * scale });
    float ab = 0.0f, aa = 0.0f, bx1 = 0.0f, by1 = 0.0f, bx2 = 0.0f, by2 = 0.0f;
    if (t.size() >= 8 && Num(t[2], ab) && Num(t[3], aa) && Num(t[4], bx1) && Num(t[5], by1) && Num(t[6], bx2) && Num(t[7], by2) &&
        std::fabs(aa) > 0.0f) {
        const float cx = ox + (bx1 + bx2) * 0.5f * scale, cy = oy + (by1 + by2) * 0.5f * scale;
        const float r = std::fabs(bx2 - bx1) * 0.5f * scale;
        if (r > 0.0f) ArcPoints(cx, cy, r, ab / 10.0f * 3.14159265f / 180.0f, aa / 10.0f * 3.14159265f / 180.0f, pts);
    }
    return true;
}

} // namespace DetailMentorPads

inline bool ParseMentorPadsAscii(
    const uint8_t* data,
    size_t size,
    ParsedEdaBoard& out)
{
    using namespace DetailMentorPads;
    if (!data || size < 20 || size > 64u * 1024u * 1024u) return false;
    std::string_view sv = ReaderText::StripUtf8Bom(std::string_view(reinterpret_cast<const char*>(data), size));
    if (sv.find('\0') != std::string_view::npos) return false;

    if (sv.find("*PADS-") == std::string_view::npos && sv.find("!PADS-") == std::string_view::npos) {
        return false;
    }

    float scaleMm = 0.0254f; // Default PADS unit is MILS
    bool basicUnits = false;
    int majorVersion = 0;    // 9 and up (and unknown) write a font line in every text / label entry
    enum class Sec { None, Pcb, Via, PartDecal, PartType, Part, Lines, Route, Other };
    Sec sec = Sec::None;

    std::unordered_map<std::string, PadsDecal> decals;
    std::unordered_map<std::string, std::vector<std::string>> partTypeDecals;
    std::unordered_map<std::string, PadsVia> vias;

    // reading state of the multi-line records
    int skipLines = 0;                // label / text entry lines still to skip
    auto entryLines = [&]() { return (majorVersion >= 9 || majorVersion == 0) ? 3 : 2; };

    // *VIA*
    std::string viaName;
    int viaStackLeft = 0;

    // *PARTDECAL*
    std::string decalName;
    float decalScale = 0.0254f;
    int decalPiecesLeft = 0, decalTextLeft = 0, decalTermLeft = 0, decalStacksLeft = 0;
    int pieceCornersLeft = 0;
    std::string pieceType;
    float pieceWidth = 0.2f;
    EdaLayerId pieceLayer = EdaLayerId::TopSilk;
    std::vector<std::pair<float, float>> piecePts;
    int padPinIdx = -1, padLinesLeft = 0;
    float padDrillFromHeader = 0.0f;

    // *LINES*
    float itemX = 0.0f, itemY = 0.0f;
    std::string itemType;
    int itemPiecesLeft = 0, itemTextLeft = 0;

    // *ROUTE*
    int curNetId = 0;
    std::set<std::string> netNames;
    struct Corner { float x, y; int layer; float w; };
    bool havePrev = false;
    Corner prev{};
    bool pendingArc = false;
    float arcCx = 0.0f, arcCy = 0.0f;
    bool arcCw = false;

    auto drawable = [](const std::string& type) {
        return !(type == "TAG" || type == "BASPNT" || type.rfind("KPT", 0) == 0 || type.rfind("KP", 0) == 0);
    };
    // the corners of a finished piece as segments (CIRCLE: its two corners are the ends of a diameter)
    auto flushPiece = [&](std::vector<EdaTraceSeg>& dstSegs, std::vector<EdaCirclePrim>* dstCircles) {
        if (drawable(pieceType) && piecePts.size() >= 2) {
            const bool circle = (pieceType == "CIRCLE" || pieceType == "COPCIR" || pieceType == "CIRCUT" || pieceType == "KPTCIR");
            if (circle) {
                const float cx = (piecePts[0].first + piecePts[1].first) * 0.5f, cy = (piecePts[0].second + piecePts[1].second) * 0.5f;
                const float r = std::hypot(piecePts[1].first - piecePts[0].first, piecePts[1].second - piecePts[0].second) * 0.5f;
                if (r > 0.0f) {
                    if (dstCircles) dstCircles->push_back({ cx, cy, r, pieceWidth, false, pieceLayer });
                    else {
                        std::vector<std::pair<float, float>> ring{ { cx + r, cy } };
                        ArcPoints(cx, cy, r, 0.0f, 6.2831853f, ring);
                        for (size_t i = 0; i + 1 < ring.size(); ++i)
                            dstSegs.push_back({ ring[i].first, ring[i].second, ring[i + 1].first, ring[i + 1].second, pieceWidth, pieceLayer, 0 });
                    }
                }
            } else {
                for (size_t i = 0; i + 1 < piecePts.size() && dstSegs.size() < 200000; ++i)
                    dstSegs.push_back({ piecePts[i].first, piecePts[i].second, piecePts[i + 1].first, piecePts[i + 1].second, pieceWidth, pieceLayer, 0 });
                const bool closed = (pieceType.find("CLS") != std::string::npos || pieceType == "CLOSED");
                if (closed && piecePts.size() >= 3) {
                    const auto& a = piecePts.back();
                    const auto& b = piecePts.front();
                    if (std::fabs(a.first - b.first) > 1e-6f || std::fabs(a.second - b.second) > 1e-6f)
                        dstSegs.push_back({ a.first, a.second, b.first, b.second, pieceWidth, pieceLayer, 0 });
                }
            }
        }
        piecePts.clear();
    };
    // "TYPE CORNERS WIDTH [LEVEL ...]" of a piece; lineStyleFirst: decal pieces may write a line style before the level
    auto startPiece = [&](const std::vector<std::string_view>& t, float scale, bool decalPiece) -> bool {
        float corners = 0.0f, w = 0.0f;
        if (t.size() < 3 || !Num(t[1], corners) || !Num(t[2], w) || corners < 0.0f) return false;
        pieceType = ReaderText::ToUpperAscii(t[0]);
        pieceCornersLeft = std::min(static_cast<int>(corners), 65536);
        pieceWidth = std::max(0.08f, w * scale);
        int level = 0;
        float v1 = 0.0f, v2 = 0.0f;
        const bool has1 = t.size() >= 4 && Num(t[3], v1);
        const bool has2 = t.size() >= 5 && Num(t[4], v2);
        if (decalPiece && has1 && has2) level = static_cast<int>(v2);
        else if (has1) level = static_cast<int>(v1);
        const bool copper = pieceType.rfind("COP", 0) == 0;
        if (itemType == "BOARD" && !decalPiece) pieceLayer = EdaLayerId::EdgeCuts;
        else if (copper || (!decalPiece && itemType == "COPPER")) pieceLayer = MapPadsLayer(level);
        else pieceLayer = (level == 2 || level == 22 || level == 28 || level == 29) ? EdaLayerId::BottomSilk : EdaLayerId::TopSilk;
        piecePts.clear();
        return true;
    };

    size_t pos = 0;
    std::string_view rawLine;
    while (ReaderText::NextLineSv(sv, pos, rawLine)) {
        std::string_view line = ReaderText::TrimSv(rawLine);
        if (line.empty()) continue;

        // Header "!PADS-POWERPCB-V9.5-MILS! ...": product, version and units, split on '-'
        if (line.front() == '!') {
            const size_t end = line.find('!', 1);
            std::string_view hdr = line.substr(1, (end == std::string_view::npos ? line.size() : end) - 1);
            size_t st = 0;
            while (st <= hdr.size()) {
                size_t dash = hdr.find('-', st);
                if (dash == std::string_view::npos) dash = hdr.size();
                std::string_view part = hdr.substr(st, dash - st);
                if (part.size() >= 2 && (part[0] == 'V' || part[0] == 'v') && std::isdigit(static_cast<unsigned char>(part[1])))
                    majorVersion = std::atoi(std::string(part.substr(1)).c_str());
                const float sc = UnitScaleToMm(part, -1.0f);
                if (sc > 0.0f) { scaleMm = sc; basicUnits = ReaderText::AsciiEqCI(part, "BASIC"); }
                st = dash + 1;
            }
            continue;
        }
        if (ReaderText::AsciiEqCI(line, "MILS") || ReaderText::AsciiEqCI(line, "METRIC") ||
            ReaderText::AsciiEqCI(line, "INCHES") || ReaderText::AsciiEqCI(line, "BASIC")) {
            scaleMm = UnitScaleToMm(line, scaleMm);
            basicUnits = ReaderText::AsciiEqCI(line, "BASIC");
            continue;
        }

        if (line.front() == '*') {
            if (ReaderText::StartsWithCI(line, "*REMARK*")) continue;
            // a section ends whatever record was open
            if (sec == Sec::PartDecal && pieceCornersLeft >= 0 && !piecePts.empty() && !decalName.empty())
                flushPiece(decals[decalName].outline, &decals[decalName].circles);
            if (sec == Sec::Lines && !piecePts.empty()) flushPiece(out.traces, &out.circles);
            skipLines = 0;
            pieceCornersLeft = 0;
            if (ReaderText::StartsWithCI(line, "*END*")) break;
            if (ReaderText::StartsWithCI(line, "*SIGNAL*") || ReaderText::StartsWithCI(line, "*SIG*")) {
                sec = Sec::Route;
                const size_t sp = line.find('*', 1);
                std::string_view rem = line.substr(sp + 1), netTok;
                if (ReaderText::NextTokenSv(rem, netTok)) {
                    std::string nm(netTok);
                    if (!nm.empty() && nm.back() == ';') nm.pop_back();
                    netNames.insert(nm);
                    curNetId = static_cast<int>(netNames.size());
                }
                havePrev = false;
                pendingArc = false;
                continue;
            }
            if (ReaderText::StartsWithCI(line, "*PADS-")) {
                std::string_view rem = line, tk;
                while (ReaderText::NextTokenSv(rem, tk)) scaleMm = UnitScaleToMm(tk, scaleMm);
                sec = Sec::Other;
            } else if (ReaderText::StartsWithCI(line, "*PCB*")) sec = Sec::Pcb;
            else if (ReaderText::StartsWithCI(line, "*VIA*")) { sec = Sec::Via; viaStackLeft = 0; }
            else if (ReaderText::StartsWithCI(line, "*PARTDECAL*")) { sec = Sec::PartDecal; decalName.clear(); decalPiecesLeft = decalTextLeft = decalTermLeft = decalStacksLeft = 0; padLinesLeft = 0; }
            else if (ReaderText::StartsWithCI(line, "*PARTTYPE*")) sec = Sec::PartType;
            else if (ReaderText::StartsWithCI(line, "*PART*") || ReaderText::StartsWithCI(line, "*PARTS*")) sec = Sec::Part;
            else if (ReaderText::StartsWithCI(line, "*LINES*") || ReaderText::StartsWithCI(line, "*BOARD*")) { sec = Sec::Lines; itemPiecesLeft = itemTextLeft = 0; }
            else if (ReaderText::StartsWithCI(line, "*ROUTE*") || ReaderText::StartsWithCI(line, "*ROUTES*")) sec = Sec::Route;
            else sec = Sec::Other;
            continue;
        }

        if (skipLines > 0) { --skipLines; continue; }
        const auto t = Tokens(line);
        if (t.empty()) continue;

        if (sec == Sec::Pcb) {
            // UNITS 0|1|2 = mils, metric, inches (a BASIC file keeps its basic units)
            if (ReaderText::AsciiEqCI(t[0], "UNITS") && t.size() >= 2 && !basicUnits) {
                if (t[1] == "0") scaleMm = 0.0254f;
                else if (t[1] == "1") scaleMm = 1.0f;
                else if (t[1] == "2") scaleMm = 25.4f;
            }
        } else if (sec == Sec::Via) {
            // NAME DRILL STACKLINES [START END], then STACKLINES "level size shape ..."
            float v0 = 0.0f, v1 = 0.0f, sz = 0.0f;
            if (viaStackLeft > 0) {
                --viaStackLeft;
                if (t.size() >= 2 && Num(t[0], v0) && Num(t[1], sz) && (v0 == -2.0f || v0 == -1.0f || v0 == 0.0f || v0 == 1.0f)) {
                    auto& v = vias[viaName];
                    v.diaMm = std::max(v.diaMm, sz * scaleMm);
                }
            } else if (t.size() >= 3 && !IsNumberToken(t[0]) && Num(t[1], v0) && Num(t[2], v1)) {
                viaName = ReaderText::ToUpperAscii(t[0]);
                PadsVia v;
                v.drillMm = std::max(0.0f, v0 * scaleMm);
                v.diaMm = 0.0f;
                vias[viaName] = v;
                viaStackLeft = std::min(static_cast<int>(v1), 64);
            }
        } else if (sec == Sec::PartDecal) {
            if (pieceCornersLeft > 0) {
                --pieceCornersLeft;
                AppendPieceCorner(t, decalScale, 0.0f, 0.0f, piecePts);
                if (pieceCornersLeft == 0 && !decalName.empty()) flushPiece(decals[decalName].outline, &decals[decalName].circles);
                continue;
            }
            if (decalPiecesLeft > 0) {
                --decalPiecesLeft;
                if (startPiece(t, decalScale, true) && pieceCornersLeft == 0 && !decalName.empty())
                    flushPiece(decals[decalName].outline, &decals[decalName].circles);
                continue;
            }
            if (decalTextLeft > 0) { // text and label entries: attribute line, font line (V9+), name line
                --decalTextLeft;
                skipLines = entryLines() - 1;
                continue;
            }
            if (padLinesLeft > 0) {
                --padLinesLeft;
                // "level size shape [shape fields] [drill [P|N]]"
                float lvl = 0.0f, szRaw = 0.0f;
                if (t.size() >= 3 && Num(t[0], lvl) && Num(t[1], szRaw) && !decalName.empty()) {
                    const std::string shp = ReaderText::ToUpperAscii(t[2]);
                    const int ilvl = static_cast<int>(lvl);
                    size_t k = 3;
                    PadsPin proto;
                    proto.wMm = proto.hMm = szRaw * decalScale;
                    proto.shape = 0;
                    if (shp == "S") { proto.shape = 1; if (t.size() > k && IsNumberToken(t[k])) ++k; }
                    else if (shp == "RF" || shp == "OF" || shp == "RC") {
                        float ori = 0.0f, len = 0.0f, off = 0.0f;
                        if (t.size() > k + 2 && Num(t[k], ori) && Num(t[k + 1], len) && Num(t[k + 2], off)) {
                            proto.rotDeg = ori;
                            proto.wMm = std::max(len, szRaw) * decalScale;
                            proto.hMm = szRaw * decalScale;
                            proto.offMm = off * decalScale;
                            k += 3;
                        }
                        if (shp == "RC" && t.size() > k && IsNumberToken(t[k])) ++k;
                        proto.shape = (shp == "OF") ? 3 : ((shp == "RC") ? 2 : 1);
                    } else if (shp == "RT" || shp == "ST") {
                        proto.shape = (shp == "ST") ? 1 : 0;
                        while (t.size() > k && IsNumberToken(t[k]) && k < 6) ++k;
                    } else if (shp == "A") {
                        if (t.size() > k && IsNumberToken(t[k])) ++k;
                    }
                    float drill = padDrillFromHeader;
                    if (t.size() > k && Num(t[k], drill)) drill = drill * decalScale;
                    else drill = padDrillFromHeader;
                    // the top (-2) or the all-layers (0) line sizes the pad; anti-pads (RA / SA) and empty lines do not
                    const bool sizing = (szRaw > 0.0f) && shp != "RA" && shp != "SA" && (ilvl == -2 || ilvl == 0 || ilvl == 1);
                    auto& pins = decals[decalName].pins;
                    auto apply = [&](PadsPin& p) {
                        if (sizing && (!p.sized || ilvl == -2)) {
                            p.wMm = proto.wMm; p.hMm = proto.hMm; p.shape = proto.shape;
                            p.rotDeg = proto.rotDeg; p.offMm = proto.offMm;
                            p.sized = true;
                        }
                        if (drill > 0.0f) p.drillMm = drill;
                    };
                    if (padPinIdx == 0) { for (auto& p : pins) apply(p); }
                    else if (padPinIdx > 0 && static_cast<size_t>(padPinIdx) <= pins.size()) apply(pins[static_cast<size_t>(padPinIdx - 1)]);
                }
                continue;
            }
            if (decalTermLeft > 0 && (t[0].front() == 'T' || t[0].front() == 't')) {
                // T<x> <y> <nmx> <nmy> [pin]  or  T <x> <y> ...
                --decalTermLeft;
                std::vector<std::string_view> tt = t;
                std::string_view first = tt[0].substr(1);
                if (first.empty()) tt.erase(tt.begin()); else tt[0] = first;
                float tx = 0.0f, ty = 0.0f;
                if (tt.size() >= 2 && Num(tt[0], tx) && Num(tt[1], ty) && !decalName.empty()) {
                    PadsPin pin;
                    pin.rx = tx * decalScale;
                    pin.ry = ty * decalScale;
                    auto& pins = decals[decalName].pins;
                    pin.pinNum = (tt.size() >= 5) ? PathUtils::Utf8ToWide(tt[4]) : std::to_wstring(pins.size() + 1);
                    pins.push_back(std::move(pin));
                }
                continue;
            }
            if (ReaderText::AsciiEqCI(t[0], "PAD") && t.size() >= 3) {
                // PAD pin_index stack_lines [P|N|drill] ...
                float pi = 0.0f, nl = 0.0f, dr = 0.0f;
                if (Num(t[1], pi) && Num(t[2], nl)) {
                    padPinIdx = static_cast<int>(pi);
                    padLinesLeft = std::clamp(static_cast<int>(nl), 0, 64);
                    padDrillFromHeader = (t.size() >= 4 && Num(t[3], dr)) ? dr * decalScale : 0.0f;
                    if (decalStacksLeft > 0) --decalStacksLeft;
                }
                continue;
            }
            // Decal header: NAME UNITS ORIX ORIY PIECES TERMINALS STACKS [TEXT LABELS]
            float ox = 0.0f, oy = 0.0f, np = 0.0f, nt = 0.0f, ns = 0.0f;
            if (t.size() >= 7 && (t[1] == "I" || t[1] == "M" || t[1] == "U" || t[1] == "i" || t[1] == "m") &&
                Num(t[2], ox) && Num(t[3], oy) && Num(t[4], np) && Num(t[5], nt) && Num(t[6], ns)) {
                decalName = ReaderText::ToUpperAscii(t[0]);
                decals[decalName] = {};
                // a BASIC file writes its decals in basic units whatever the letter says
                decalScale = basicUnits ? scaleMm : ((t[1] == "M" || t[1] == "m") ? 1.0f : 0.0254f);
                decalPiecesLeft = std::min(static_cast<int>(np), 4096);
                decalTermLeft = std::min(static_cast<int>(nt), 8192);
                decalStacksLeft = std::min(static_cast<int>(ns), 8192);
                float ntx = 0.0f, nlb = 0.0f;
                decalTextLeft = ((t.size() >= 8 && Num(t[7], ntx)) ? static_cast<int>(ntx) : 0) +
                                ((t.size() >= 9 && Num(t[8], nlb)) ? static_cast<int>(nlb) : 0);
                decalTextLeft = std::clamp(decalTextLeft, 0, 256);
                pieceCornersLeft = 0;
                padLinesLeft = 0;
            }
        } else if (sec == Sec::PartType) {
            // NAME DECAL[:ALTDECAL...] UNITS FAMILY ...; the gate / pin lines under it have a number second
            if (t.size() >= 4 && !IsNumberToken(t[1]) && (t[2] == "I" || t[2] == "M" || t[2] == "U" || t[2] == "i" || t[2] == "m")) {
                std::vector<std::string> list;
                std::string_view rest = t[1];
                size_t st = 0;
                while (st <= rest.size()) {
                    size_t c = rest.find(':', st);
                    if (c == std::string_view::npos) c = rest.size();
                    if (c > st) list.push_back(ReaderText::ToUpperAscii(rest.substr(st, c - st)));
                    st = c + 1;
                }
                partTypeDecals[ReaderText::ToUpperAscii(t[0])] = std::move(list);
            }
        } else if (sec == Sec::Part) {
            if (ReaderText::StartsWithCI(t[0], ".REUSE.")) continue;
            // REFNM PTYPENM[@DECAL] X Y ORI GLUE MIRROR ALT CLSTID CLSTATTR BROTHERID LABELS, then LABELS entries
            float x = 0, y = 0, rot = 0;
            if (t.size() < 7 || !Num(t[2], x) || !Num(t[3], y)) continue;
            // the glue (U / G) and mirror (N / M) flags tell a part line from anything else in the section
            auto isOneOf = [](std::string_view tk, const char* a1, const char* a2) {
                return ReaderText::AsciiEqCI(tk, a1) || ReaderText::AsciiEqCI(tk, a2);
            };
            if (!isOneOf(t[5], "U", "G") || !isOneOf(t[6], "N", "M")) continue;
            if (t.size() >= 5) Num(t[4], rot);
            const bool bottom = t.size() >= 7 && (t[6] == "M" || t[6] == "m");
            float altF = -1.0f, labelsF = 0.0f;
            const int alt = (t.size() >= 8 && Num(t[7], altF)) ? static_cast<int>(altF) : -1;
            if (t.size() >= 12 && Num(t.back(), labelsF)) skipLines = std::clamp(static_cast<int>(labelsF), 0, 64) * entryLines();

            std::string_view tType = t[1];
            const size_t atPos = tType.find('@');
            std::string_view valSv = (atPos == std::string_view::npos) ? tType : tType.substr(0, atPos);
            std::string decalKey;
            if (atPos != std::string_view::npos) {
                decalKey = ReaderText::ToUpperAscii(tType.substr(atPos + 1));
            } else {
                auto pt = partTypeDecals.find(ReaderText::ToUpperAscii(tType));
                if (pt != partTypeDecals.end() && !pt->second.empty())
                    decalKey = pt->second[(alt >= 0 && static_cast<size_t>(alt) < pt->second.size()) ? static_cast<size_t>(alt) : 0];
                else
                    decalKey = ReaderText::ToUpperAscii(tType);
            }

            EdaComponent3D comp;
            comp.refDes = PathUtils::Utf8ToWide(t[0]);
            comp.value = PathUtils::Utf8ToWide(valSv);
            comp.footprint = PathUtils::Utf8ToWide(decalKey);
            comp.x = x * scaleMm;
            comp.y = y * scaleMm;
            comp.rotDeg = rot;
            comp.bottomSide = bottom;

            const float rad = rot * (3.1415926535f / 180.0f);
            const float cs = std::cos(rad), sn = std::sin(rad);
            auto place = [&](float lx, float ly, float& wx, float& wy) {
                if (bottom) lx = -lx;
                wx = comp.x + lx * cs - ly * sn;
                wy = comp.y + lx * sn + ly * cs;
            };
            auto flipSide = [&](EdaLayerId l) {
                if (!bottom) return l;
                if (l == EdaLayerId::TopCopper) return EdaLayerId::BottomCopper;
                if (l == EdaLayerId::BottomCopper) return EdaLayerId::TopCopper;
                if (l == EdaLayerId::TopSilk) return EdaLayerId::BottomSilk;
                if (l == EdaLayerId::BottomSilk) return EdaLayerId::TopSilk;
                return l;
            };
            auto dit = decals.find(decalKey);
            if (dit != decals.end() && !dit->second.pins.empty()) {
                comp.pinCount = static_cast<int>(dit->second.pins.size());
                float minX = 1e30f, minY = 1e30f, maxX = -1e30f, maxY = -1e30f;
                for (const auto& dp : dit->second.pins) {
                    // a finger's centre sits its offset away from the terminal, along its orientation
                    const float orad = dp.rotDeg * 3.1415926535f / 180.0f;
                    const float lx = dp.rx + dp.offMm * std::cos(orad), ly = dp.ry + dp.offMm * std::sin(orad);
                    EdaPadPrim pad;
                    place(lx, ly, pad.x, pad.y);
                    pad.w = dp.wMm;
                    pad.h = dp.hMm;
                    pad.rotDeg = rot + (bottom ? -dp.rotDeg : dp.rotDeg);
                    pad.drill = dp.drillMm;
                    pad.shape = dp.shape;
                    pad.layer = (dp.drillMm > 0.0f) ? EdaLayerId::PadsThrough : (bottom ? EdaLayerId::BottomCopper : EdaLayerId::TopCopper);
                    pad.pinName = dp.pinNum;
                    minX = std::min(minX, lx - dp.wMm * 0.5f); maxX = std::max(maxX, lx + dp.wMm * 0.5f);
                    minY = std::min(minY, ly - dp.hMm * 0.5f); maxY = std::max(maxY, ly + dp.hMm * 0.5f);
                    out.pads.push_back(std::move(pad));
                }
                for (const auto& s : dit->second.outline) {
                    if (out.traces.size() >= 200000) break;
                    EdaTraceSeg ws = s;
                    place(s.x1, s.y1, ws.x1, ws.y1);
                    place(s.x2, s.y2, ws.x2, ws.y2);
                    ws.layer = flipSide(s.layer);
                    out.traces.push_back(ws);
                }
                for (const auto& c : dit->second.circles) {
                    EdaCirclePrim wc = c;
                    place(c.cx, c.cy, wc.cx, wc.cy);
                    wc.layer = flipSide(c.layer);
                    out.circles.push_back(wc);
                }
                if (minX < maxX && minY < maxY) {
                    comp.widthMm = maxX - minX;
                    comp.lengthMm = maxY - minY;
                }
            } else {
                const float dx = comp.widthMm * 0.35f;
                for (int s : { -1, 1 }) {
                    EdaPadPrim pad;
                    pad.x = comp.x + s * dx;
                    pad.y = comp.y;
                    pad.w = 0.9f; pad.h = 1.1f;
                    pad.shape = 1;
                    pad.layer = bottom ? EdaLayerId::BottomCopper : EdaLayerId::TopCopper;
                    out.pads.push_back(std::move(pad));
                }
            }
            comp.category = ClassifyComponent(comp.refDes, comp.footprint, comp.widthMm, comp.lengthMm, comp.heightMm, comp.pinCount);
            out.labels.push_back({ comp.x, comp.y + comp.lengthMm * 0.6f, 0.9f,
                                   bottom ? EdaLayerId::BottomSilk : EdaLayerId::TopSilk, comp.refDes });
            out.components.push_back(std::move(comp));
        } else if (sec == Sec::Lines) {
            if (pieceCornersLeft > 0) {
                --pieceCornersLeft;
                AppendPieceCorner(t, scaleMm, itemX, itemY, piecePts);
                if (pieceCornersLeft == 0) flushPiece(out.traces, &out.circles);
                continue;
            }
            if (itemPiecesLeft > 0) {
                --itemPiecesLeft;
                if (startPiece(t, scaleMm, false) && pieceCornersLeft == 0) flushPiece(out.traces, &out.circles);
                continue;
            }
            if (itemTextLeft > 0) {
                // "x y ori level height width mirrored hjust vjust ...", font line (V9+), the text
                --itemTextLeft;
                float tx = 0.0f, ty = 0.0f;
                const bool havePos = t.size() >= 2 && Num(t[0], tx) && Num(t[1], ty);
                // read ahead the entry's remaining lines: the last one is the text itself
                std::string_view textLine;
                for (int k = 1; k < entryLines(); ++k) {
                    std::string_view nxt;
                    if (!ReaderText::NextLineSv(sv, pos, nxt)) break;
                    textLine = ReaderText::TrimSv(nxt);
                }
                if (havePos && !textLine.empty() && itemType != "BOARD" && out.labels.size() < 8000)
                    out.labels.push_back({ itemX + tx * scaleMm, itemY + ty * scaleMm, 0.9f, EdaLayerId::TopSilk, PathUtils::Utf8ToWide(textLine) });
                continue;
            }
            // Item header: NAME TYPE XLOC YLOC PIECES FLAGS [TEXT [SIGSTR]]
            float ix = 0.0f, iy = 0.0f, np = 0.0f, ntx = 0.0f;
            if (t.size() >= 5 && !IsNumberToken(t[1]) && Num(t[2], ix) && Num(t[3], iy) && Num(t[4], np)) {
                itemType = ReaderText::ToUpperAscii(t[1]);
                itemX = ix * scaleMm;
                itemY = iy * scaleMm;
                itemPiecesLeft = std::clamp(static_cast<int>(np), 0, 4096);
                itemTextLeft = (t.size() >= 7 && Num(t[6], ntx)) ? std::clamp(static_cast<int>(ntx), 0, 256) : 0;
                if (itemType == "KEEPOUT") itemType = "KPT"; // drawn by nobody
            } else if (ReaderText::StartsWithCI(t[0], ".REUSE.")) {
                continue;
            }
        } else if (sec == Sec::Route) {
            // a line that does not start with a number is a pin pair ("U1.1 R1.2"): a new track starts after it
            if (!IsNumberToken(t[0])) {
                havePrev = false;
                pendingArc = false;
                continue;
            }
            float x = 0, y = 0, lyrF = 0, wRaw = 0;
            if (t.size() < 4 || !Num(t[0], x) || !Num(t[1], y) || !Num(t[2], lyrF) || !Num(t[3], wRaw)) continue;
            const Corner c{ x * scaleMm, y * scaleMm, static_cast<int>(lyrF), std::clamp(wRaw * scaleMm, 0.05f, 5.0f) };
            bool isCentre = false, cw = false;
            std::string viaTok;
            for (size_t k = 5; k < t.size(); ++k) {
                if (ReaderText::AsciiEqCI(t[k], "CW")) { isCentre = true; cw = true; }
                else if (ReaderText::AsciiEqCI(t[k], "CCW")) { isCentre = true; cw = false; }
                else if (ReaderText::AsciiEqCI(t[k], "TEARDROP") || ReaderText::AsciiEqCI(t[k], "JUMPER") || ReaderText::AsciiEqCI(t[k], "REUSE")) break;
                else if (!IsNumberToken(t[k])) {
                    const std::string up = ReaderText::ToUpperAscii(t[k]);
                    if (vias.count(up)) viaTok = up;
                }
            }
            if (isCentre) {
                // not a corner of the track: the centre of the arc from the last corner to the next one
                pendingArc = true;
                arcCx = c.x; arcCy = c.y; arcCw = cw;
                continue;
            }
            const bool samePoint = havePrev && std::fabs(prev.x - c.x) < 1e-6f && std::fabs(prev.y - c.y) < 1e-6f && !pendingArc;
            if (havePrev && !samePoint && prev.layer != 0 && prev.layer != 65 && out.traces.size() < 200000) {
                const EdaLayerId lid = MapPadsLayer(prev.layer);
                if (pendingArc) {
                    const float r = std::hypot(prev.x - arcCx, prev.y - arcCy);
                    const float a0 = std::atan2(prev.y - arcCy, prev.x - arcCx);
                    const float a1 = std::atan2(c.y - arcCy, c.x - arcCx);
                    float sweep = a1 - a0;
                    if (arcCw) { while (sweep >= 0.0f) sweep -= 6.2831853f; }
                    else { while (sweep <= 0.0f) sweep += 6.2831853f; }
                    std::vector<std::pair<float, float>> pts{ { prev.x, prev.y } };
                    ArcPoints(arcCx, arcCy, r, a0, sweep, pts);
                    pts.back() = { c.x, c.y };
                    for (size_t i = 0; i + 1 < pts.size(); ++i)
                        out.traces.push_back({ pts[i].first, pts[i].second, pts[i + 1].first, pts[i + 1].second, prev.w, lid, curNetId });
                } else {
                    out.traces.push_back({ prev.x, prev.y, c.x, c.y, prev.w, lid, curNetId });
                }
            }
            pendingArc = false;
            if (!viaTok.empty() && out.vias.size() < 100000) {
                const PadsVia& v = vias[viaTok];
                const float dia = (v.diaMm > 0.0f) ? v.diaMm : std::max(0.6f, c.w * 2.2f);
                out.vias.push_back({ c.x, c.y, dia, (v.drillMm > 0.0f && v.drillMm < dia) ? v.drillMm : dia * 0.5f, curNetId });
            }
            prev = c;
            havePrev = true;
        }
    }

    if (out.traces.empty() && out.pads.empty() && out.components.empty()) return false;
    out.kind = EdaDocKind::KiCadPcb;
    out.netCount = netNames.size();
    wchar_t title[128] = {};
    swprintf_s(title, L"Mentor PADS ASCII PCB (%zu parts, %zu pads, %zu nets)",
               out.components.size(), out.pads.size(), out.netCount);
    out.formatTitle = title;
    return true;
}

} // namespace Formats
