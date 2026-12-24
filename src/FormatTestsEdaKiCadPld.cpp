// FormatTestsEdaKiCadPld.cpp — Stage 15 self-tests for upgraded KiCad PCB / Footprint
// (arcs, circles, polygons, texts, rotated footprint primitives) and JEDEC JESD3-C PLD (.jed) readers (#49-#50).
#include "SelfTestCommon.h"
#include "TestBytes.h"
#include "EdaViewer.h"
#include "ReaderGuard.h"
#include "PathUtils.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Explorer2::SelfTestSuite {

void RunFormatTestsEdaPldRfVlsi(TestCounter& tc);

namespace {

inline bool BoardHasLabel(const ParsedEdaBoard& b, std::wstring_view needle) {
    for (const auto& l : b.labels) {
        if (l.text.find(needle) != std::wstring::npos) return true;
    }
    return false;
}

} // namespace

void RunFormatTestsEdaKiCadPld(TestCounter& tc) {
    const std::wstring workDir = ScratchTestDir() + L"\\fmt_eda_kicad_pld";
    CreateDirectoryW(workDir.c_str(), nullptr);
    std::vector<std::wstring> createdFiles;

    auto writeText = [&](const wchar_t* name, std::string_view sv) -> std::wstring {
        std::wstring p = workDir + L"\\" + name;
        PathUtils::WriteFileBytes(p, sv.data(), sv.size());
        createdFiles.push_back(p);
        return p;
    };
    auto writeBytes = [&](const wchar_t* name, const std::vector<uint8_t>& b) -> std::wstring {
        std::wstring p = workDir + L"\\" + name;
        PathUtils::WriteFileBytes(p, b.data(), b.size());
        createdFiles.push_back(p);
        return p;
    };

    const uint64_t guardBefore = ReaderGuard::StoppedCount();

    // 1. KiCad PCB (.kicad_pcb) circular Edge.Cuts outline + 3-point copper arc + gr_poly + gr_text (#49)
    {
        const char* circularPcb =
            "(kicad_pcb (version 20221018) (generator pcbnew)\n"
            "  (net 0 \"\")\n"
            "  (net 1 \"RF_OUT\")\n"
            "  (gr_circle (center 50 50) (end 75 50) (stroke (width 0.2)) (layer \"Edge.Cuts\"))\n"
            "  (arc (start 40 50) (mid 50 40) (end 60 50) (width 0.35) (layer \"F.Cu\") (net 1))\n"
            "  (gr_poly (pts (xy 45 55) (xy 55 55) (xy 50 62)) (stroke (width 0.2)) (layer \"F.SilkS\"))\n"
            "  (gr_text \"REV_B_RF\" (at 50 48) (layer \"F.SilkS\"))\n"
            "  (footprint \"Package_TO_SOT_SMD:SOT-23\" (layer \"F.Cu\") (at 50 50 90)\n"
            "    (property \"Reference\" \"Q1\")\n"
            "    (property \"Value\" \"BFG540\")\n"
            "    (fp_rect (start -1.5 -0.9) (end 1.5 0.9) (stroke (width 0.15)) (layer \"F.SilkS\"))\n"
            "    (fp_circle (center -1.0 -0.5) (end -0.8 -0.5) (stroke (width 0.15)) (layer \"F.SilkS\"))\n"
            "    (pad \"1\" smd rect (at -0.95 1.1 90) (size 0.6 0.7) (layers \"F.Cu\"))\n"
            "    (pad \"2\" smd rect (at 0.95 1.1 90) (size 0.6 0.7) (layers \"F.Cu\"))\n"
            "    (pad \"3\" smd rect (at 0.0 -1.1 90) (size 0.6 0.7) (layers \"F.Cu\"))\n"
            "  )\n"
            ")\n";

        ParsedEdaBoard pcb;
        bool ok = EdaViewer::InspectEdaFile(writeText(L"rf_disc.kicad_pcb", circularPcb), pcb);
        // Edge.Cuts circle radius = 25 -> board span X and Y should be ~50.0 mm!
        const float spanX = pcb.maxX - pcb.minX;
        tc.Record(ok && pcb.valid &&
                  pcb.circles.size() == 2 &&
                  pcb.components.size() == 1 &&
                  pcb.pads.size() == 3 &&
                  pcb.traces.size() >= 10 && // arc (>=4 segs) + poly (3 segs) + fp_rect (4 segs)
                  BoardHasLabel(pcb, L"REV_B_RF") &&
                  BoardHasLabel(pcb, L"Q1") &&
                  std::fabs(spanX - 50.0f) < 1.0f,
                  L"Stage15.EDA.KiCadPcb_CircleOutlineArcPolyTextAndFootprintRect");

        // Binary NUL inside .kicad_pcb -> rejected
        std::vector<uint8_t> nulPcb = { '(','k','i','c','a','d','_','p','c','b',' ', 0u, ')' };
        ParsedEdaBoard badPcb;
        tc.Record(!EdaViewer::InspectEdaFile(writeBytes(L"bad_nul.kicad_pcb", nulPcb), badPcb),
                  L"Stage15.EDA.KiCadPcb_RejectBinaryNul");
    }

    // 2. KiCad Footprint (.kicad_mod) with fp_arc, fp_circle, fp_poly & Legacy KiCad 5 (module ... (fp_arc ... (angle 90))) (#49)
    {
        const char* modV7 =
            "(footprint \"Connector_Coaxial:SMA_Edge\"\n"
            "  (layer \"F.Cu\")\n"
            "  (fp_text reference \"J1\" (at 0 -4) (layer \"F.SilkS\"))\n"
            "  (fp_arc (start -2 0) (mid 0 -2) (end 2 0) (stroke (width 0.15)) (layer \"F.SilkS\"))\n"
            "  (fp_circle (center 0 0) (end 0.8 0) (stroke (width 0.15)) (layer \"F.Fab\"))\n"
            "  (pad \"1\" smd rect (at 0 0) (size 1.2 1.2) (layers \"F.Cu\"))\n"
            ")\n";
        const char* modV5CircleOnly =
            "(module \"Fiducial:Fiducial_1mm\" (layer F.Cu)\n"
            "  (fp_circle (center 0 0) (end 1.0 0) (layer F.SilkS) (width 0.15))\n"
            "  (fp_arc (start 0 0) (end 1.5 0) (angle 90) (layer F.SilkS) (width 0.15))\n"
            ")\n";

        ParsedEdaBoard m7, m5;
        bool ok7 = EdaViewer::InspectEdaFile(writeText(L"sma.kicad_mod", modV7), m7);
        bool ok5 = EdaViewer::InspectEdaFile(writeText(L"fiducial.kicad_mod", modV5CircleOnly), m5);
        tc.Record(ok7 && m7.valid && !m7.circles.empty() && m7.traces.size() >= 4 && m7.pads.size() == 1 &&
                  ok5 && m5.valid && !m5.circles.empty() && m5.traces.size() >= 4,
                  L"Stage15.EDA.KiCadFootprint_V7ArcCircleAndLegacyV5AngleArc");
    }

    // 3. JEDEC JESD3-C PLD (.jed) STX/ETX framing, QF/QP/F/G/U/C headers & multi-line L records (#50)
    {
        const std::string jed =
            "\x02" "GAL16V8B Programmer Output*\n"
            "QP20* QF2194* QV0* F0*\n"
            "G1* UAPLD_REV4*\n"
            "L0000\n"
            "01011010 11001100\n"
            "00110011 10100101*\n"
            "L0032 1111000011110000*\n"
            "C3A7F*\x03\n";

        ParsedEdaBoard jb;
        bool ok = EdaViewer::InspectEdaFile(writeText(L"gal16v8.jed", jed), jb);
        tc.Record(ok && jb.valid &&
                  !jb.circles.empty() &&
                  jb.traces.size() >= 20 &&
                  BoardHasLabel(jb, L"QF=2194") &&
                  BoardHasLabel(jb, L"QP=20") &&
                  BoardHasLabel(jb, L"C=3A7F") &&
                  BoardHasLabel(jb, L"UES=PLD_REV4") &&
                  BoardHasLabel(jb, L"[SEC]"),
                  L"Stage15.EDA.JedecPld_StxEtxHeadersMultiLineFuseMatrixAndSummary");

        // Reject non-JEDEC text and NUL bytes
        ParsedEdaBoard badJed1, badJed2;
        tc.Record(!EdaViewer::InspectEdaFile(writeText(L"plain.jed", "Hello world without any JEDEC records\n"), badJed1) &&
                  !EdaViewer::InspectEdaFile(writeBytes(L"nul.jed", { 'Q','F','3','2','*', 0u, 'L','0',' ','0','1','*' }), badJed2),
                  L"Stage15.EDA.JedecPld_RejectPlainTextAndBinaryNul");
    }

    // 4. AutoCAD DXF in the 2D view: Y up, blocks / inserts, bulges, R12 POLYLINE, partial ELLIPSE, OCS-mirrored
    //    CIRCLE, MTEXT codes, $DWGCODEPAGE text, frozen layer and paper space left out
    {
        std::string dxf;
        auto g = [&](int code, std::string_view val) { dxf += std::to_string(code); dxf += '\n'; dxf.append(val); dxf += '\n'; };
        g(0, "SECTION"); g(2, "HEADER");
        g(9, "$ACADVER"); g(1, "AC1015");
        g(9, "$DWGCODEPAGE"); g(3, "ANSI_1251"); // not the default of the machines this runs on (1250, 1252)
        g(0, "ENDSEC");
        g(0, "SECTION"); g(2, "TABLES");
        g(0, "TABLE"); g(2, "LAYER"); g(70, "2");
        g(0, "LAYER"); g(2, "WALLS"); g(70, "0"); g(62, "7");
        g(0, "LAYER"); g(2, "HIDDEN"); g(70, "1"); g(62, "1");
        g(0, "ENDTAB");
        g(0, "ENDSEC");
        g(0, "SECTION"); g(2, "BLOCKS");
        g(0, "BLOCK"); g(8, "0"); g(2, "PEG"); g(70, "0"); g(10, "5.0"); g(20, "5.0"); g(30, "0.0");
        g(0, "CIRCLE"); g(8, "0"); g(10, "5.0"); g(20, "5.0"); g(40, "1.0");
        g(0, "LINE"); g(8, "0"); g(10, "5.0"); g(20, "5.0"); g(11, "7.0"); g(21, "5.0");
        g(0, "ENDBLK"); g(8, "0");
        g(0, "ENDSEC");
        g(0, "SECTION"); g(2, "ENTITIES");
        // square with a bulge 1 (half circle, CCW) on its first side: dips to y = -5 below (5, 0)
        g(0, "LWPOLYLINE"); g(8, "WALLS"); g(90, "4"); g(70, "1");
        g(10, "0.0"); g(20, "0.0"); g(42, "1.0");
        g(10, "10.0"); g(20, "0.0");
        g(10, "10.0"); g(20, "10.0");
        g(10, "0.0"); g(20, "10.0");
        // R12 polyline: its own 10/20 is a dummy (0, 0), and each VERTEX's 70 must not reset the closed flag
        g(0, "POLYLINE"); g(8, "WALLS"); g(66, "1"); g(10, "0.0"); g(20, "0.0"); g(30, "0.0"); g(70, "1");
        g(0, "VERTEX"); g(8, "WALLS"); g(10, "20.0"); g(20, "20.0"); g(70, "0");
        g(0, "VERTEX"); g(8, "WALLS"); g(10, "30.0"); g(20, "20.0"); g(70, "0");
        g(0, "VERTEX"); g(8, "WALLS"); g(10, "30.0"); g(20, "30.0"); g(70, "0");
        g(0, "SEQEND"); g(8, "WALLS");
        // the block at (50, 50), twice the size, turned 90 degrees: circle r = 2 at (50, 50), line up to (50, 54)
        g(0, "INSERT"); g(8, "WALLS"); g(2, "PEG"); g(10, "50.0"); g(20, "50.0"); g(41, "2.0"); g(42, "2.0"); g(50, "90.0");
        // upper half of an ellipse around (100, 0): 10 wide, 5 high
        g(0, "ELLIPSE"); g(8, "WALLS"); g(10, "100.0"); g(20, "0.0"); g(11, "10.0"); g(21, "0.0"); g(40, "0.5"); g(41, "0.0"); g(42, "3.14159265358979");
        // extrusion 0,0,-1: OCS x = 10 is world x = -10
        g(0, "CIRCLE"); g(8, "WALLS"); g(10, "10.0"); g(20, "0.0"); g(40, "1.5"); g(210, "0.0"); g(220, "0.0"); g(230, "-1.0");
        g(0, "LINE"); g(8, "HIDDEN"); g(10, "1000.0"); g(20, "1000.0"); g(11, "1001.0"); g(21, "1000.0");
        g(0, "LINE"); g(8, "WALLS"); g(67, "1"); g(10, "-1000.0"); g(20, "0.0"); g(11, "-999.0"); g(21, "0.0");
        g(0, "TEXT"); g(8, "WALLS"); g(10, "0.0"); g(20, "40.0"); g(40, "2.5"); g(1, "\xCF\xEB\xE0\xED %%c8");
        g(0, "TEXT"); g(8, "WALLS"); g(10, "0.0"); g(20, "50.0"); g(40, "2.5"); g(1, "Gr\xC3\xB6\xC3\x9F" "e"); // UTF-8 all the same
        g(0, "MTEXT"); g(8, "WALLS"); g(10, "0.0"); g(20, "60.0"); g(40, "2.0"); g(1, "{\\fArial|b1|i0;FIRST}\\PSECOND");
        g(0, "ENDSEC");
        g(0, "EOF");

        ParsedEdaBoard dx;
        const bool parsed = EdaViewer::InspectEdaFile(writeText(L"plan.dxf", dxf), dx) && dx.valid;
        auto close2 = [](float a, float b) { return std::fabs(a - b) < 0.02f; };
        bool dip = false, upperEllipse = false, lowerEllipse = false, dummySeg = false, closingSeg = false, blockLine = false;
        for (const auto& t : dx.traces) {
            for (const auto& [x, y] : { std::make_pair(t.x1, t.y1), std::make_pair(t.x2, t.y2) }) {
                if (std::fabs(x - 5.0f) < 0.3f && y < -4.9f) dip = true;
                if (std::fabs(x - 100.0f) < 0.3f && y > 4.9f) upperEllipse = true;
                if (std::fabs(x - 100.0f) < 0.3f && y < -0.1f) lowerEllipse = true;
            }
            auto is = [&](float ax, float ay, float bx, float by) {
                return (close2(t.x1, ax) && close2(t.y1, ay) && close2(t.x2, bx) && close2(t.y2, by)) ||
                       (close2(t.x1, bx) && close2(t.y1, by) && close2(t.x2, ax) && close2(t.y2, ay));
            };
            if (is(0, 0, 20, 20)) dummySeg = true;
            if (is(30, 30, 20, 20)) closingSeg = true;
            if (is(50, 50, 50, 54)) blockLine = true;
        }
        bool blockCircle = false, mirroredCircle = false;
        for (const auto& c : dx.circles) {
            if (close2(c.cx, 50) && close2(c.cy, 50) && close2(c.radius, 2)) blockCircle = true;
            if (close2(c.cx, -10) && close2(c.cy, 0) && close2(c.radius, 1.5f)) mirroredCircle = true;
        }
        const bool textOk = BoardHasLabel(dx, L"План ⌀8") && BoardHasLabel(dx, L"Größe") &&
                            BoardHasLabel(dx, L"FIRST") && dx.formatTitle.find(L"AutoCAD 2000 ") == 0 &&
                            BoardHasLabel(dx, L"SECOND") && !BoardHasLabel(dx, L"Arial");
        const bool leftOut = dx.maxX < 500.0f && dx.minX > -500.0f;
        std::wstring labelText = L" " + dx.formatTitle;
        for (const auto& l : dx.labels) labelText += L" [" + l.text + L"]";
        const bool shapes = dip && upperEllipse && !lowerEllipse && !dummySeg && closingSeg;
        const bool blocks = blockLine && blockCircle && mirroredCircle;
        tc.Record(parsed && shapes && blocks && textOk && leftOut, L"Stage15.EDA.AutoCadDxf2D_BlocksBulgesOcsTextAndHiddenLayers",
                  L"parsed=" + std::to_wstring(parsed) + L" dip=" + std::to_wstring(dip) + L" ellipse=" + std::to_wstring(upperEllipse) +
                  std::to_wstring(lowerEllipse) + L" dummy=" + std::to_wstring(dummySeg) + L" closing=" + std::to_wstring(closingSeg) +
                  L" blockLine=" + std::to_wstring(blockLine) + L" blockCircle=" + std::to_wstring(blockCircle) +
                  L" ocs=" + std::to_wstring(mirroredCircle) + L" text=" + std::to_wstring(textOk) + L" leftOut=" + std::to_wstring(leftOut) + labelText);

        ParsedEdaBoard badDxf;
        tc.Record(!EdaViewer::InspectEdaFile(writeText(L"notes.dxf", "This is not a drawing\nat all\n"), badDxf),
                  L"Stage15.EDA.AutoCadDxf2D_RejectPlainText");

        // A sheet with a bit of everything: colours, line types, text, hatches, blocks
        ParsedEdaBoard sheet;
        const bool read = EdaViewer::InspectEdaFile(TestDataDir() + L"\\eda\\autocad_drawing_sheet.dxf", sheet) && sheet.valid;
        const auto color = [](uint32_t c) { return c & 0xFFFFFFu; };
        // the blue axis, a centre line from 0 to 20: parts of dashes at both ends, gaps between
        double drawnLength = 0.0, first = 1e9, last2 = -1e9;
        size_t axisParts = 0, hatchLines = 0, hatchInHole = 0, hatchOutside = 0, dimmed = 0;
        double left = 1e9, right = -1e9, foot = 1e9, top = -1e9;
        for (const auto& t : sheet.traces) {
            const uint32_t c = color(t.color);
            if (c == 0x0000FFu && t.y1 == 0.0f && t.y2 == 0.0f) {
                ++axisParts; drawnLength += t.x2 - t.x1; first = std::min<double>(first, t.x1); last2 = std::max<double>(last2, t.x2);
            }
            if (c == 0x00FF00u && t.x1 >= 17.99f && t.x1 <= 32.01f && t.y1 >= -60.01f && t.y1 <= -45.99f) {
                ++hatchLines;
                const double mx = (t.x1 + t.x2) / 2.0 - 25.0, my = (t.y1 + t.y2) / 2.0 + 53.0;
                hatchInHole += std::hypot(mx, my) < 2.9;
                hatchOutside += std::fabs((t.y2 - t.y1) - (t.x2 - t.x1)) > 0.01f || t.x2 > 32.01f || t.y2 > -45.99f;
            }
            if (c == 0x00FFFFu && t.y1 > -18.01f && t.y1 < -15.0f && t.x1 > 60.0f && t.x1 < 86.0f) {      // the word "centre"
                left = std::min<double>(left, std::min(t.x1, t.x2)); right = std::max<double>(right, std::max(t.x1, t.x2));
                foot = std::min<double>(foot, std::min(t.y1, t.y2)); top = std::max<double>(top, std::max(t.y1, t.y2));
            }
            dimmed += t.color == 0u;
        }
        const bool dashes = axisParts >= 10u && drawnLength > 10.0 && drawnLength < 18.5 && std::fabs(first) < 0.001 && std::fabs(last2 - 20.0) < 0.001;
        const bool hatch = hatchLines >= 20u && hatchInHole == 0u && hatchOutside == 0u;
        const bool centred = std::fabs((left + right) / 2.0 - 75.0) < 0.6 && std::fabs(foot + 18.0) < 0.06 && top < -15.9 && top > -16.9;
        bool redWithHole = false, blockCircles = false;
        for (const auto& f : sheet.fills) redWithHole = redWithHole || (color(f.color) == 0xFF0000u && f.ends.size() == 2u && f.points.size() == f.ends.back());
        size_t valves = 0, notDrawn = 0;
        for (const auto& c : sheet.circles) valves += color(c.color) == 0xFF0000u && c.cy < -80.0f;
        blockCircles = valves == 8u;                        // one, one turned and six in rows; the squeezed one is an ellipse
        for (const auto& l : sheet.labels) notDrawn += !l.drawn;
        tc.Record(read && dashes && hatch && centred && redWithHole && blockCircles && notDrawn == 1u && dimmed == 0u && std::wstring_view(sheet.unit) == L"mm",
                  L"Stage15.EDA.AutoCadDxf2D_ColoursLineTypesTextAndHatches",
                  L"read=" + std::to_wstring(read) + L" axis=" + std::to_wstring(axisParts) + L"/" + std::to_wstring(drawnLength) + L" hatch=" + std::to_wstring(hatchLines) +
                  L"," + std::to_wstring(hatchInHole) + L"," + std::to_wstring(hatchOutside) + L" centred=" + std::to_wstring(centred) + L" fill=" + std::to_wstring(redWithHole) +
                  L" blocks=" + std::to_wstring(valves) + L" labels=" + std::to_wstring(notDrawn));

        // Coordinates of a national grid: moved next to zero, or the board's floats would melt the shapes
        const std::string grid = "0\nSECTION\n2\nENTITIES\n0\nLINE\n8\n0\n10\n5712345.25\n20\n6543210.5\n11\n5712345.75\n21\n6543211.0\n"
                                 "0\nTEXT\n8\n0\n10\n5712346.0\n20\n6543210.0\n40\n0.5\n1\n142.37\n0\nENDSEC\n0\nEOF\n";
        ParsedEdaBoard far_;
        const bool gridOk = EdaViewer::InspectEdaFile(writeText(L"grid.dxf", grid), far_) && far_.traces.size() > 5u &&
                            std::fabs(far_.traces[0].x2 - far_.traces[0].x1 - 0.5f) < 1e-5f && std::fabs(far_.traces[0].y2 - far_.traces[0].y1 - 0.5f) < 1e-5f && far_.maxX < 10.0f;
        tc.Record(gridOk, L"Stage15.EDA.AutoCadDxf2D_GridCoordinates");
    }

    // 6. KiCad zones: a filled pour on B.Cu (hatched on the bottom copper), an unfilled one (outline only); roundrect
    //    and oval pads keep their shapes; B.Mask graphics land on the bottom side; zone (net N) are not extra nets
    {
        const char* zonePcb =
            "(kicad_pcb (version 20221018) (generator pcbnew)\n"
            "  (net 0 \"\")\n"
            "  (net 1 \"GND\")\n"
            "  (gr_rect (start 0 0) (end 40 30) (stroke (width 0.1)) (layer \"Edge.Cuts\"))\n"
            "  (zone (net 1) (net_name \"GND\") (layer \"B.Cu\") (uuid \"a1\") (hatch edge 0.5)\n"
            "    (connect_pads (clearance 0.5)) (min_thickness 0.25)\n"
            "    (fill yes (thermal_gap 0.5) (thermal_bridge_width 0.5))\n"
            "    (polygon (pts (xy 1 1) (xy 39 1) (xy 39 29) (xy 1 29)))\n"
            "    (filled_polygon (layer \"B.Cu\") (pts (xy 1.5 1.5) (xy 38.5 1.5) (xy 38.5 28.5) (xy 1.5 28.5)))\n"
            "  )\n"
            "  (zone (net 1) (net_name \"GND\") (layer \"F.Cu\") (polygon (pts (xy 5 5) (xy 10 5) (xy 10 10))))\n"
            "  (footprint \"R_0603\" (layer \"F.Cu\") (at 20 15)\n"
            "    (property \"Reference\" \"R7\")\n"
            "    (pad \"1\" smd roundrect (at -0.8 0) (size 0.9 1.0) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (roundrect_rratio 0.25))\n"
            "    (pad \"2\" thru_hole oval (at 0.8 0) (size 1.2 2.0) (drill 0.6) (layers \"*.Cu\" \"*.Mask\"))\n"
            "  )\n"
            "  (gr_line (start 2 2) (end 5 2) (stroke (width 0.1)) (layer \"B.Mask\"))\n"
            ")\n";
        ParsedEdaBoard zb;
        const bool okZ = EdaViewer::InspectEdaFile(writeText(L"pour.kicad_pcb", zonePcb), zb) && zb.valid;
        size_t bottomHatch = 0;
        bool unfilledOutline = false, maskOnBottom = false;
        for (const auto& t : zb.traces) {
            if (t.layer == EdaLayerId::BottomCopper && std::fabs(t.y1 - t.y2) < 1e-4f && t.x2 - t.x1 > 30.0f) ++bottomHatch;
            if (t.layer == EdaLayerId::TopCopper && std::fabs(t.x1 - 5.0f) < 1e-3f && std::fabs(t.y1 + 5.0f) < 1e-3f &&
                std::fabs(t.x2 - 10.0f) < 1e-3f) unfilledOutline = true;
            if (t.layer == EdaLayerId::BottomSilk && std::fabs(t.y1 + 2.0f) < 1e-3f) maskOnBottom = true;
        }
        bool roundRect = false, oval = false;
        for (const auto& p : zb.pads) {
            if (p.shape == 2) roundRect = true;
            if (p.shape == 3) oval = true;
        }
        tc.Record(okZ && bottomHatch >= 10 && unfilledOutline && maskOnBottom && roundRect && oval && zb.netCount == 2,
                  L"Stage15.EDA.KiCadPcb_ZonesPadShapesAndBackLayers",
                  L"hatch=" + std::to_wstring(bottomHatch) + L" outline=" + std::to_wstring(unfilledOutline) +
                  L" mask=" + std::to_wstring(maskOnBottom) + L" rr=" + std::to_wstring(roundRect) + L" oval=" + std::to_wstring(oval) +
                  L" nets=" + std::to_wstring(zb.netCount));
    }

    // The 2D view paints a pad at its own angle: measured on the picture as the box around its pixels and how much of
    // that box they fill (a 4 x 1 mm bar: upright 4:1 and full, at 45 degrees a square a third full)
    {
        using Microsoft::WRL::ComPtr;
        ComPtr<ID2D1Factory> d2d;
        ComPtr<IDWriteFactory> dwrite;
        ComPtr<IWICImagingFactory> wic;
        ComPtr<IDWriteTextFormat> font;
        const bool ready =
            SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf())) &&
            SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dwrite.GetAddressOf()))) &&
            SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
            SUCCEEDED(dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.0f, L"en-us", &font));
        constexpr UINT kW = 900, kH = 700;
        struct Look { float w = 0.0f, h = 0.0f, filled = 0.0f; };
        auto paint = [&](uint8_t shape, float rotDeg, Look& look) -> bool {
            ParsedEdaBoard board;
            board.kind = EdaDocKind::KiCadPcb;
            board.valid = true;
            board.minX = board.minY = -3.0f;
            board.maxX = board.maxY = 3.0f;
            EdaPadPrim pad;
            pad.w = 4.0f;
            pad.h = 1.0f;
            pad.rotDeg = rotDeg;
            pad.shape = shape;
            pad.layer = EdaLayerId::TopCopper;
            board.pads.push_back(pad);
            EdaViewer viewer;
            viewer.Initialize(nullptr, d2d.Get(), dwrite.Get());
            viewer.ShowLoadedBoard(L"pads.kicad_pcb", std::move(board));
            ComPtr<IWICBitmap> bitmap;
            ComPtr<ID2D1RenderTarget> rt;
            ComPtr<ID2D1SolidColorBrush> brush;
            if (FAILED(wic->CreateBitmap(kW, kH, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &bitmap)) ||
                FAILED(d2d->CreateWicBitmapRenderTarget(bitmap.Get(), D2D1::RenderTargetProperties(), &rt)) ||
                FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(0x000000), &brush))) {
                return false;
            }
            rt->BeginDraw();
            rt->Clear(D2D1::ColorF(D2D1::ColorF::White));
            viewer.Draw(rt.Get(), brush.Get(), font.Get(), font.Get(), font.Get(), D2D1::RectF(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH)), Lang::EN, D2D1::Point2F(-1.0f, -1.0f));
            if (FAILED(rt->EndDraw())) return false;
            std::vector<uint8_t> px(static_cast<size_t>(kW) * kH * 4u);
            if (FAILED(bitmap->CopyPixels(nullptr, kW * 4u, static_cast<UINT>(px.size()), px.data()))) return false;
            UINT x0 = kW, y0 = kH, x1 = 0, y1 = 0;
            size_t count = 0;
            for (UINT y = 34; y + 30 < kH; ++y) for (UINT x = 0; x < kW; ++x) {
                const uint8_t* q = &px[(static_cast<size_t>(y) * kW + x) * 4u]; // B G R of the top copper pad colour
                if (std::abs(q[2] - 0xF5) > 12 || std::abs(q[1] - 0x9E) > 12 || std::abs(q[0] - 0x0B) > 12) continue;
                x0 = std::min(x0, x); x1 = std::max(x1, x);
                y0 = std::min(y0, y); y1 = std::max(y1, y);
                ++count;
            }
            if (count == 0) return true;
            look.w = static_cast<float>(x1 - x0 + 1);
            look.h = static_cast<float>(y1 - y0 + 1);
            look.filled = static_cast<float>(count) / (look.w * look.h);
            return true;
        };
        Look flat, upright, slanted, oval;
        const bool painted = ready && paint(1, 0.0f, flat) && paint(1, 90.0f, upright) && paint(1, 45.0f, slanted) && paint(3, 45.0f, oval);
        auto about = [](float a, float b, float tol) { return std::fabs(a - b) <= tol; };
        const float mmPx = flat.w / 4.0f;
        const bool looksRight = mmPx > 10.0f && about(flat.h, mmPx, 3.0f) && flat.filled > 0.95f &&
                                about(upright.w, mmPx, 3.0f) && about(upright.h, 4.0f * mmPx, 3.0f) &&
                                about(slanted.w, 5.0f * 0.70711f * mmPx, 4.0f) && about(slanted.h, slanted.w, 3.0f) && about(slanted.filled, 0.32f, 0.03f) &&
                                about(oval.w, (3.0f * 0.70711f + 1.0f) * mmPx, 4.0f) && about(oval.h, oval.w, 3.0f);
#ifdef _WIN32
        const bool canPaint = true;
#else
        const bool canPaint = painted; // no bitmap target without the drawing layer's imaging part
#endif
        if (canPaint) {
            tc.Record(painted && looksRight, L"Stage15.EDA.Viewer2D_PadsPaintedAtTheirAngle",
                      L"flat=" + std::to_wstring(flat.w) + L"x" + std::to_wstring(flat.h) + L" upright=" + std::to_wstring(upright.w) + L"x" + std::to_wstring(upright.h) +
                      L" slanted=" + std::to_wstring(slanted.w) + L"x" + std::to_wstring(slanted.h) + L"@" + std::to_wstring(slanted.filled) + L" oval=" + std::to_wstring(oval.w) + L"x" + std::to_wstring(oval.h));
        }
    }

    // 8. KiCad schematic: a hierarchical sheet (box, name, file, pin), a no-connect cross and a bus entry
    {
        const char* sch =
            "(kicad_sch (version 20230121) (generator eeschema)\n"
            "  (lib_symbols)\n"
            "  (sheet (at 20 30) (size 40 25) (fields_autoplaced)\n"
            "    (stroke (width 0.1524) (type solid)) (fill (color 0 0 0 0.0000)) (uuid \"a1\")\n"
            "    (property \"Sheetname\" \"Power Supply\" (at 20 29.3 0))\n"
            "    (property \"Sheetfile\" \"power.kicad_sch\" (at 20 55.6 0))\n"
            "    (pin \"VBUS\" input (at 20 40 180) (uuid \"b2\"))\n"
            "  )\n"
            "  (no_connect (at 100 50) (uuid \"c3\"))\n"
            "  (bus_entry (at 120 60) (size 2.54 2.54) (stroke (width 0)) (uuid \"d4\"))\n"
            "  (wire (pts (xy 0 0) (xy 10 0)) (stroke (width 0)) (uuid \"e5\"))\n"
            ")\n";
        ParsedEdaBoard sb;
        const bool okS = EdaViewer::InspectEdaFile(writeText(L"root.kicad_sch", sch), sb) && sb.valid;
        auto hasSeg = [&](float ax, float ay, float bx, float by) {
            for (const auto& t : sb.traces) {
                if (std::fabs(t.x1 - ax) < 0.01f && std::fabs(t.y1 - ay) < 0.01f && std::fabs(t.x2 - bx) < 0.01f && std::fabs(t.y2 - by) < 0.01f) return true;
            }
            return false;
        };
        const bool sheetOk = hasSeg(20, -30, 60, -30) && BoardHasLabel(sb, L"Power Supply") && BoardHasLabel(sb, L"power.kicad_sch") &&
                             BoardHasLabel(sb, L"VBUS");
        const bool ncOk = hasSeg(99.35f, -50.65f, 100.65f, -49.35f);
        const bool busOk = hasSeg(120, -60, 122.54f, -62.54f);
        tc.Record(okS && sheetOk && ncOk && busOk, L"Stage15.EDA.KiCadSch_HierarchicalSheetNoConnectBusEntry",
                  L"sheet=" + std::to_wstring(sheetOk) + L" nc=" + std::to_wstring(ncOk) + L" bus=" + std::to_wstring(busOk));
    }

    // 9. gEDA PCB ElementArc of 90 degrees is an arc on the silk, not a full circle
    {
        const char* geda =
            "FileVersion[20091103]\n"
            "PCB[\"arc test\" 50.0mm 40.0mm]\n"
            "Element[\"\" \"SOT23\" \"Q1\" \"BC847\" 10.0mm 10.0mm 0.0mm 0.0mm 0 100 \"\"]\n"
            "(\n"
            "\tPad[-1.0mm 0.0mm -1.0mm 0.0mm 0.6mm 0.2mm 0.8mm \"1\" \"1\" \"square\"]\n"
            "\tElementArc[0.0mm 0.0mm 1.5mm 1.5mm 0 90 0.2mm]\n"
            ")\n";
        ParsedEdaBoard gb;
        const bool okG = EdaViewer::InspectEdaFile(writeText(L"arc_test.pcb", geda), gb) && gb.valid;
        size_t silkSegs = 0;
        for (const auto& t : gb.traces) if (t.layer == EdaLayerId::TopSilk) ++silkSegs;
        tc.Record(okG && gb.circles.empty() && silkSegs >= 7, L"Stage15.EDA.GedaPcb_ElementArcIsAnArc",
                  L"ok=" + std::to_wstring(okG) + L" circles=" + std::to_wstring(gb.circles.size()) + L" segs=" + std::to_wstring(silkSegs));
    }

    // 7. VCD past the events kept per signal: a clock with 20000 changes ends the time axis where its first change was
    //    left out (and says so), instead of drawing it flat over the rest of the simulation
    {
        std::string vcd = "$timescale 1ns $end\n$scope module top $end\n$var wire 1 ! clk $end\n$var wire 1 \" done $end\n"
                          "$upscope $end\n$enddefinitions $end\n";
        for (int t = 0; t < 20000; ++t) {
            vcd += "#" + std::to_string(t) + "\n" + ((t & 1) ? "1!\n" : "0!\n");
            if (t == 0) vcd += "0\"\n";
        }
        vcd += "#19999\n1\"\n";
        ParsedEdaBoard vb;
        const bool okV = EdaViewer::InspectEdaFile(writeText(L"long_clock.vcd", vcd), vb) && vb.valid;
        tc.Record(okV && vb.formatTitle.find(L"shown up to #16384 of #19999") != std::wstring::npos,
                  L"Stage15.EDA.Vcd_TimeAxisEndsWhereEventsWereLeftOut", vb.formatTitle);
    }

    // 5. Excellon zero suppression: ",TZ" keeps trailing zeros (EAGLE: METRIC,TZ 3.3, X7620 = 7.620 mm), ",LZ"
    //    keeps leading zeros (INCH,LZ 2.4, X0125 = 01.2500 in = 31.75 mm)
    {
        ParsedEdaBoard tz, lz;
        const bool okTz = EdaViewer::InspectEdaFile(writeText(L"eagle_tz.drl",
            "M48\nMETRIC,TZ,000.000\nT1C0.800\n%\nG90\nT1\nX7620Y5080\nX12700Y254\nM30\n"), tz);
        const bool okLz = EdaViewer::InspectEdaFile(writeText(L"inch_lz.drl",
            "M48\nINCH,LZ\nT1C0.032\n%\nG90\nT1\nX0125Y025\nM30\n"), lz);
        auto hasHit = [](const ParsedEdaBoard& b, float x, float y) {
            for (const auto& v : b.vias) if (std::fabs(v.x - x) < 0.01f && std::fabs(v.y - y) < 0.01f) return true;
            return false;
        };
        const bool tzOk = okTz && tz.vias.size() == 2 && hasHit(tz, 7.62f, 5.08f) && hasHit(tz, 12.7f, 0.254f);
        const bool lzOk = okLz && lz.vias.size() == 1 && hasHit(lz, 31.75f, 63.5f);
        tc.Record(tzOk && lzOk, L"Stage15.EDA.ExcellonDrill_TzKeepsTrailingLzKeepsLeadingZeros",
                  L"tz=" + std::to_wstring(tzOk) + L" lz=" + std::to_wstring(lzOk) +
                  (tz.vias.empty() ? std::wstring() : L" tz0=" + std::to_wstring(tz.vias[0].x) + L"," + std::to_wstring(tz.vias[0].y)) +
                  (lz.vias.empty() ? std::wstring() : L" lz0=" + std::to_wstring(lz.vias[0].x) + L"," + std::to_wstring(lz.vias[0].y)));
    }

    const uint64_t guardAfter = ReaderGuard::StoppedCount();
    tc.Record(guardAfter == guardBefore, L"Stage15.EDA.KiCadPld_ZeroReaderFaults");

    for (const auto& f : createdFiles) DeleteFileW(f.c_str());
    RemoveDirectoryW(workDir.c_str());
    RunFormatTestsEdaPldRfVlsi(tc);
}

} // namespace Explorer2::SelfTestSuite
