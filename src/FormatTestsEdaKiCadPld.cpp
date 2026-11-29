// FormatTestsEdaKiCadPld.cpp — Stage 15 self-tests for upgraded KiCad PCB / Footprint
// (arcs, circles, polygons, texts, rotated footprint primitives) and JEDEC JESD3-C PLD (.jed) readers (#49-#50).
#include "SelfTestCommon.h"
#include "TestBytes.h"
#include "EdaViewer.h"
#include "ReaderGuard.h"
#include "PathUtils.h"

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

    const uint64_t guardAfter = ReaderGuard::StoppedCount();
    tc.Record(guardAfter == guardBefore, L"Stage15.EDA.KiCadPld_ZeroReaderFaults");

    for (const auto& f : createdFiles) DeleteFileW(f.c_str());
    RemoveDirectoryW(workDir.c_str());
    RunFormatTestsEdaPldRfVlsi(tc);
}

} // namespace Explorer2::SelfTestSuite
