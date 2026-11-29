#pragma once
// AllianceVlsiLayoutAp.h — LIP6 Alliance CAD VLSI Symbolic Physical Layout (.ap) Reader
// Parses Alliance `.ap` physical cell layouts (`V ALLIANCE : <ver>`, `H <cell>,P,<date>,<scale>`,
// `A <x1>,<y1>,<x2>,<y2>` abutment box, `S <x1>,<y1>,<x2>,<y2>,<w>,<name>,<dir>,<layer>` segments,
// `V <x>,<y>,<via_type>[,<name>]` contacts/vias, `C <x>,<y>,<w>,<name>,<orient>,<layer>` connectors,
// `I <x>,<y>,<fig>,<ins>,<sym>` subcell instances, and `EOF`).
// NOTE: Included inside `namespace Explorer2`. Do NOT add `#include` directives here.

namespace Formats {

namespace DetailAllianceAp {

inline void SplitCommaFields(std::string_view sv, std::vector<std::string_view>& out) {
    out.clear();
    size_t p = 0u;
    while (p <= sv.size()) {
        const size_t cm = sv.find(',', p);
        if (cm == std::string_view::npos) {
            out.push_back(ReaderText::TrimSv(sv.substr(p)));
            break;
        }
        out.push_back(ReaderText::TrimSv(sv.substr(p, cm - p)));
        p = cm + 1u;
    }
}

inline EdaLayerId MapAllianceLayer(std::string_view raw, bool& outIsTransistor) {
    outIsTransistor = false;
    const std::string up = ReaderText::ToUpperAscii(raw);
    if (up.find("TRANS") != std::string::npos) {
        outIsTransistor = true;
        return EdaLayerId::BottomCopper;
    }
    if (up == "POLY" || up == "TPOLY") return EdaLayerId::BottomCopper;
    if (up.find("ALU1") != std::string::npos) return EdaLayerId::TopCopper;
    if (up.find("ALU2") != std::string::npos) return EdaLayerId::SchWire;
    if (up.find("ALU")  != std::string::npos) return EdaLayerId::InnerCopper;
    if (up == "NDIF" || up == "NTIE") return EdaLayerId::InnerCopper;
    if (up == "PDIF" || up == "PTIE") return EdaLayerId::SchSymbol;
    if (up == "NWELL" || up == "PWELL") return EdaLayerId::BottomSilk;
    return EdaLayerId::TopSilk;
}

} // namespace DetailAllianceAp

inline bool ParseAllianceVlsiLayoutAp(
    const uint8_t* data,
    size_t size,
    ParsedEdaBoard& outBoard)
{
    using namespace DetailAllianceAp;

    std::string_view sv;
    if (!FormatPrologue::PrepareUtf8TextNoNul(data, size, sv, 20u, (32u << 20))) return false;

    bool sawAllianceHdr = false;
    std::string allianceVer;
    std::string cellName = "cell";
    double scaleDiv = 100.0; // Alliance `.ap` coordinates are typically `lambda * 100`
    constexpr float kLambdaToMm = 0.45f;

    outBoard = ParsedEdaBoard{};
    outBoard.kind = EdaDocKind::KiCadPcb;

    size_t segCount = 0u;
    size_t transistorCount = 0u;
    size_t connCount = 0u;
    std::set<std::string> netSet;
    std::vector<std::string_view> flds;

    auto toMm = [&](double rawCoord) -> float {
        return static_cast<float>((rawCoord / std::max(1.0, scaleDiv)) * static_cast<double>(kLambdaToMm));
    };

    size_t pos = 0u;
    std::string_view rawLine;
    while (ReaderText::NextLineSv(sv, pos, rawLine)) {
        std::string_view line = ReaderText::TrimSv(rawLine);
        if (line.empty() || line.front() == '#') continue;

        if (ReaderText::StartsWithCI(line, "V ALLIANCE")) {
            const size_t col = line.find(':');
            if (col == std::string_view::npos) return false;
            allianceVer = std::string(ReaderText::TrimSv(line.substr(col + 1u)));
            sawAllianceHdr = true;
            continue;
        }

        if (!sawAllianceHdr) return false; // `.ap` MUST start with `V ALLIANCE : <ver>`

        if (ReaderText::AsciiEqCI(line, "EOF")) break;

        if (line.size() < 2u || (line[1] != ' ' && line[1] != '\t')) return false;
        const char rec = static_cast<char>(std::toupper(static_cast<unsigned char>(line[0])));
        std::string_view rest = ReaderText::TrimSv(line.substr(2u));
        SplitCommaFields(rest, flds);

        if (rec == 'H') {
            // `H <cellname>,P,<date>,<scale>`
            if (flds.size() < 2u || flds[0].empty()) return false;
            cellName = std::string(flds[0]);
            if (flds.size() >= 4u) {
                double sc = 100.0;
                if (ReaderText::ParseDoubleSv(flds[3], sc) && sc > 0.0) scaleDiv = sc;
            }
        } else if (rec == 'A') {
            // `A <x1>,<y1>,<x2>,<y2>` abutment box
            double x1 = 0, y1 = 0, x2 = 0, y2 = 0;
            if (flds.size() < 4u ||
                !ReaderText::ParseDoubleSv(flds[0], x1) || !ReaderText::ParseDoubleSv(flds[1], y1) ||
                !ReaderText::ParseDoubleSv(flds[2], x2) || !ReaderText::ParseDoubleSv(flds[3], y2)) {
                return false;
            }
            DrawEdaBoxRect(outBoard, toMm(x1), toMm(y1), toMm(x2), toMm(y2), 0.30f, EdaLayerId::EdgeCuts, 0);
        } else if (rec == 'S') {
            // `S <x1>,<y1>,<x2>,<y2>,<w>,<name>,<dir>,<layer>`
            double x1 = 0, y1 = 0, x2 = 0, y2 = 0, w = 100.0;
            if (flds.size() < 8u ||
                !ReaderText::ParseDoubleSv(flds[0], x1) || !ReaderText::ParseDoubleSv(flds[1], y1) ||
                !ReaderText::ParseDoubleSv(flds[2], x2) || !ReaderText::ParseDoubleSv(flds[3], y2) ||
                !ReaderText::ParseDoubleSv(flds[4], w)) {
                return false;
            }
            bool isTrans = false;
            const EdaLayerId lid = MapAllianceLayer(flds[7], isTrans);
            if (isTrans) ++transistorCount;
            if (!flds[5].empty() && flds[5] != "*") netSet.emplace(flds[5]);

            const float mx1 = toMm(x1), my1 = toMm(y1);
            const float mx2 = toMm(x2), my2 = toMm(y2);
            const float mw  = std::clamp(toMm(std::max(w, scaleDiv * 0.5)), 0.16f, 6.0f);
            if (std::hypot(mx2 - mx1, my2 - my1) < 0.02f) {
                DrawEdaBoxRect(outBoard, mx1 - mw * 0.5f, my1 - mw * 0.5f, mx1 + mw * 0.5f, my1 + mw * 0.5f, 0.20f, lid, 0);
            } else if (outBoard.traces.size() < 100000u) {
                outBoard.traces.push_back({ mx1, my1, mx2, my2, mw, lid, 0 });
            }
            ++segCount;
        } else if (rec == 'V') {
            // `V <x>,<y>,<via_type>[,<name>]`
            double vx = 0, vy = 0;
            if (flds.size() < 3u ||
                !ReaderText::ParseDoubleSv(flds[0], vx) || !ReaderText::ParseDoubleSv(flds[1], vy)) {
                return false;
            }
            if (flds.size() >= 4u && !flds[3].empty() && flds[3] != "*") netSet.emplace(flds[3]);
            if (outBoard.vias.size() < 65536u) {
                EdaViaPrim vp{};
                vp.x = toMm(vx);
                vp.y = toMm(vy);
                vp.drill = 0.35f;
                vp.diameter = 0.75f;
                outBoard.vias.push_back(vp);
            }
        } else if (rec == 'C') {
            // `C <x>,<y>,<w>,<name>,<orient>,<layer>`
            double cx = 0, cy = 0, cw = 100.0;
            if (flds.size() < 6u ||
                !ReaderText::ParseDoubleSv(flds[0], cx) || !ReaderText::ParseDoubleSv(flds[1], cy) ||
                !ReaderText::ParseDoubleSv(flds[2], cw)) {
                return false;
            }
            bool dummy = false;
            const EdaLayerId lid = MapAllianceLayer(flds[5], dummy);
            const std::string cName(flds[3]);
            if (!cName.empty() && cName != "*") netSet.insert(cName);
            const float px = toMm(cx), py = toMm(cy);
            const float pw = std::clamp(toMm(std::max(cw, scaleDiv)), 0.45f, 4.0f);
            outBoard.pads.push_back({
                px, py, pw, pw, 0.0f, 0.0f, 1, lid,
                PathUtils::Utf8ToWide(cName), PathUtils::Utf8ToWide(cName)
            });
            if (!cName.empty() && outBoard.labels.size() < 2048u) {
                outBoard.labels.push_back({ px + pw * 0.6f, py, 0.85f, EdaLayerId::SchLabel, PathUtils::Utf8ToWide(cName) });
            }
            ++connCount;
        } else if (rec == 'I') {
            // `I <x>,<y>,<fig_name>,<ins_name>,<sym>`
            double ix = 0, iy = 0;
            if (flds.size() < 5u ||
                !ReaderText::ParseDoubleSv(flds[0], ix) || !ReaderText::ParseDoubleSv(flds[1], iy)) {
                return false;
            }
            const float bx = toMm(ix), by = toMm(iy);
            DrawEdaBoxRect(outBoard, bx, by, bx + 6.0f, by + 6.0f, 0.24f, EdaLayerId::TopSilk, 0);
            EdaComponent3D inst{};
            inst.refDes = PathUtils::Utf8ToWide(flds[3]);
            inst.value = PathUtils::Utf8ToWide(flds[2]);
            inst.footprint = L"ALLIANCE_CELL";
            inst.x = bx + 3.0f;
            inst.y = by + 3.0f;
            inst.widthMm = 6.0f;
            inst.lengthMm = 6.0f;
            inst.heightMm = 0.8f;
            inst.category = EdaPartCategory::IC_Package;
            outBoard.components.push_back(std::move(inst));
            outBoard.labels.push_back({ bx + 0.5f, by + 3.0f, 0.80f, EdaLayerId::TopSilk,
                                        PathUtils::Utf8ToWide(flds[3]) + L":" + PathUtils::Utf8ToWide(flds[2]) });
        } else if (rec == 'R') {
            // `R <x>,<y>,<ref_type>,<name>` reference marker
            double rx = 0, ry = 0;
            if (flds.size() >= 4u && ReaderText::ParseDoubleSv(flds[0], rx) && ReaderText::ParseDoubleSv(flds[1], ry)) {
                outBoard.circles.push_back({ toMm(rx), toMm(ry), 0.40f, 0.18f, false, EdaLayerId::TopSilk });
            }
        }
    }

    if (!sawAllianceHdr || (segCount == 0u && connCount == 0u && outBoard.components.empty())) {
        outBoard = ParsedEdaBoard{};
        return false;
    }

    outBoard.netCount = std::max<size_t>(1u, netSet.size());
    wchar_t titleBuf[240] = {};
    swprintf_s(titleBuf, L"Alliance VLSI Symbolic Layout (.ap [%.48hs] v%.16hs — %zu segs, %zu FETs, %zu pins, %zu vias)",
               cellName.c_str(), allianceVer.c_str(), segCount, transistorCount, connCount, outBoard.vias.size());
    outBoard.formatTitle = titleBuf;
    FinalizeBoardBounds(outBoard);
    outBoard.valid = true;
    return true;
}

} // namespace Formats
