// FormatTestsEdaPldRfVlsi.cpp — Stage 15 self-tests for Quartus Vector Waveform (.vwf), Keysight ADS MDIF (.mdif),
// IBIS Touchstone 2.0 (.ts2), Sieb & Meyer CNC Drill (.sie), Alliance VLSI Layout (.ap),
// IRSIM Switch Netlist (.sim), Data I/O ABEL (.abl), WinCUPL (.pld), BTOR2 (.btor2), and Cadence CPF (.cpf).
#include "SelfTestCommon.h"
#include "EdaViewer.h"
#include "PathUtils.h"
#include "ReaderGuard.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Explorer2::SelfTestSuite {

namespace {

bool EdaHasLabel(const ParsedEdaBoard& b, std::wstring_view needle) {
    if (b.formatTitle.find(needle) != std::wstring::npos) return true;
    for (const auto& l : b.labels) {
        if (l.text.find(needle) != std::wstring::npos) return true;
    }
    return false;
}

} // namespace

void RunFormatTestsEdaPldRfVlsi(TestCounter& tc) {
    const std::wstring workDir = ScratchTestDir() + L"\\fmt_eda_pld_rf_vlsi";
    CreateDirectoryW(workDir.c_str(), nullptr);
    std::vector<std::wstring> createdFiles;

    auto writeText = [&](const wchar_t* name, std::string_view sv) -> std::wstring {
        std::wstring p = workDir + L"\\" + name;
        PathUtils::WriteFileBytes(p, sv.data(), sv.size());
        createdFiles.push_back(p);
        return p;
    };

    const uint64_t guardBefore = ReaderGuard::StoppedCount();

    // 41. Intel / Altera Quartus Vector Waveform (.vwf)
    {
        const char* vwf =
            "HEADER {\n"
            "  VERSION = 1;\n"
            "  FORMAT = ASCII;\n"
            "}\n"
            "SIGNAL(\"clk\") {\n"
            "  VALUE_TYPE = NINE_LEVEL_BIT;\n"
            "  SIGNAL_TYPE = SINGLE_BIT;\n"
            "  WIDTH = 1;\n"
            "  DIRECTION = INPUT;\n"
            "}\n"
            "SIGNAL(\"dout\") {\n"
            "  VALUE_TYPE = NINE_LEVEL_BIT;\n"
            "  SIGNAL_TYPE = BUS;\n"
            "  WIDTH = 4;\n"
            "  DIRECTION = OUTPUT;\n"
            "}\n"
            "TRANSITION_LIST(\"clk\") {\n"
            "  NODE {\n"
            "    REPEAT = 4;\n"
            "    LEVEL 0 FOR 10.0;\n"
            "    LEVEL 1 FOR 10.0;\n"
            "  }\n"
            "}\n"
            "TRANSITION_LIST(\"dout\") {\n"
            "  NODE {\n"
            "    REPEAT = 1;\n"
            "    LEVEL 5 FOR 40.0;\n"
            "    LEVEL 12 FOR 40.0;\n"
            "  }\n"
            "}\n";
        ParsedEdaBoard b, bad;
        tc.Record(EdaViewer::IsEdaExtension(L".vwf") &&
                  EdaViewer::InspectEdaFile(writeText(L"sim.vwf", vwf), b) &&
                  b.valid && !b.traces.empty() && EdaHasLabel(b, L"clk") && EdaHasLabel(b, L"dout"),
                  L"Stage15.EDA.QuartusVwf_RepeatClockAndBusTransitions");
        tc.Record(!EdaViewer::InspectEdaFile(writeText(L"bad.vwf", "SIGNAL(\"a\") { WIDTH = 1; // unclosed brace"), bad),
                  L"Stage15.EDA.QuartusVwf_RejectUnbalancedBrace");
    }

    // 42. Keysight / Agilent ADS MDIF (.mdif)
    {
        const char* mdif =
            "! Keysight ADS swept S-parameter MDIF\n"
            "VAR Vbias(real) = 3.3\n"
            "BEGIN ACDATA\n"
            "# GHZ S MA R 50\n"
            "% F S[1,1](complex) S[2,1](complex)\n"
            "1.0  0.12 -45.0   3.50  110.0\n"
            "2.0  0.15 -80.0   3.20   75.0\n"
            "3.0  0.22 -120.0  2.80   40.0\n"
            "END\n";
        ParsedEdaBoard b, bad;
        tc.Record(EdaViewer::IsEdaExtension(L".mdif") &&
                  EdaViewer::InspectEdaFile(writeText(L"lna.mdif", mdif), b) &&
                  b.valid && !b.traces.empty() && EdaHasLabel(b, L"Vbias=3.3"),
                  L"Stage15.EDA.KeysightMdif_VarSweepAcdataSParams");
        tc.Record(!EdaViewer::InspectEdaFile(writeText(L"bad.mdif", "BEGIN ACDATA\n% F S11(complex)\n1.0 0.5 0.1\n"), bad),
                  L"Stage15.EDA.KeysightMdif_RejectMissingEnd");

        // Regression test: 65 KB column identifier bulge must never overflow stack swprintf_s buffers
        std::string bulgeMdif = "BEGIN ACDATA\n# GHZ S MA R 50\n% F S[1," + std::string(65536u, 'A') + "](complex)\n"
                                "1.0 0.12 -45.0\n2.0 0.15 -80.0\nEND\n";
        ParsedEdaBoard bulgeBoard;
        tc.Record(EdaViewer::InspectEdaFile(writeText(L"bulge_col.mdif", bulgeMdif), bulgeBoard) && bulgeBoard.valid,
                  L"Stage15.EDA.KeysightMdif_64KBIdentifierNoStackBufferOverrun");
    }

    // 43. IBIS / EIA Touchstone 2.0 (.ts2)
    {
        const char* ts2 =
            "! Touchstone 2.0 2-port differential link\n"
            "[Version] 2.0\n"
            "# GHZ S DB R 50\n"
            "[Number of Ports] 2\n"
            "[Two-Port Data Order] 21_12\n"
            "[Number of Frequencies] 3\n"
            "[Network Data]\n"
            "1.0  -22.0 -15.0  -0.45 -30.0  -0.45 -30.0  -21.5 -16.0\n"
            "5.0  -16.0 -65.0  -1.20 -110.0 -1.20 -110.0 -15.8 -66.0\n"
            "10.0 -11.0 -140.0 -2.80 155.0  -2.80 155.0  -10.9 -142.0\n"
            "[End]\n";
        ParsedEdaBoard b, bad;
        tc.Record(EdaViewer::IsEdaExtension(L".ts2") &&
                  EdaViewer::InspectEdaFile(writeText(L"channel.ts2", ts2), b) &&
                  b.valid && !b.traces.empty() && EdaHasLabel(b, L"S21"),
                  L"Stage15.EDA.Touchstone2Ts2_ValidV2NetworkData");
        // Touchstone 1.0 without `[Version] 2.0` must be rejected by strict `.ts2` loader!
        tc.Record(!EdaViewer::InspectEdaFile(writeText(L"v1.ts2", "# GHZ S MA R 50\n1.0 0.1 0 0.9 0 0.9 0 0.1 0\n2.0 0.1 0 0.9 0 0.9 0 0.1 0\n"), bad),
                  L"Stage15.EDA.Touchstone2Ts2_RejectMissingVersion2Keyword");
    }

    // 44. Sieb & Meyer 3000 CNC Drill & Mill (.sie)
    {
        const char* sie =
            "%%3000\n"
            "$T1 0.80\n"
            "$T2 2.00\n"
            "M71\n"
            "T1\n"
            "X10.000Y12.500\n"
            "X15.000Y12.500\n"
            "T2\n"
            "G00X0.0Y0.0M15\n"
            "G01X30.0Y0.0\n"
            "G01X30.0Y25.0M16\n"
            "M30\n";
        ParsedEdaBoard b, bad;
        tc.Record(EdaViewer::IsEdaExtension(L".sie") &&
                  EdaViewer::InspectEdaFile(writeText(L"panel.sie", sie), b) &&
                  b.valid && b.vias.size() == 2u && b.traces.size() == 2u,
                  L"Stage15.EDA.SiebMeyerSie_DrillsAndMillOutline");
        tc.Record(!EdaViewer::InspectEdaFile(writeText(L"bad.sie", "X10Y20\nM30\n"), bad),
                  L"Stage15.EDA.SiebMeyerSie_RejectMissingSieHeader");
    }

    // 45. LIP6 Alliance VLSI Symbolic Layout (.ap)
    {
        const char* ap =
            "V ALLIANCE : 6\n"
            "H inv_x1,P,26/11/2026,100\n"
            "A 0,0,1200,5000\n"
            "S 600,300,600,4700,200,i,UP,POLY\n"
            "S 300,1200,900,1200,600,*,RIGHT,NTRANS\n"
            "S 300,3800,900,3800,1200,*,RIGHT,PTRANS\n"
            "V 600,2500,CONT_POLY,i\n"
            "C 600,2500,200,i,NORTH,ALU1\n"
            "C 900,2500,200,nq,SOUTH,ALU1\n"
            "EOF\n";
        ParsedEdaBoard b, bad;
        tc.Record(EdaViewer::IsEdaExtension(L".ap") &&
                  EdaViewer::InspectEdaFile(writeText(L"inv_x1.ap", ap), b) &&
                  b.valid && b.vias.size() == 1u && b.pads.size() == 2u && EdaHasLabel(b, L"inv_x1"),
                  L"Stage15.EDA.AllianceAp_ValidSymbolicCellLayout");
        tc.Record(!EdaViewer::InspectEdaFile(writeText(L"bad.ap", "H inv_x1,P,0,100\nEOF\n"), bad),
                  L"Stage15.EDA.AllianceAp_RejectMissingVAllianceMagic");
    }

    // 46. Stanford / Magic VLSI IRSIM Switch-Level Netlist (.sim)
    {
        const char* sim =
            "| units: 100 tech: scmos format: MIT\n"
            "p in Vdd out 2 8 10 40\n"
            "n in out Gnd 2 4 10 10\n"
            "C out Gnd 12.5\n";
        ParsedEdaBoard b, bad;
        tc.Record(EdaViewer::IsEdaExtension(L".sim") &&
                  EdaViewer::InspectEdaFile(writeText(L"cmos_inv.sim", sim), b) &&
                  b.valid && b.components.size() == 2u && !b.circles.empty() && EdaHasLabel(b, L"scmos"),
                  L"Stage15.EDA.IrsimSim_ValidCmosInverterAndCaps");
        tc.Record(!EdaViewer::InspectEdaFile(writeText(L"bad.sim", "| units: 100\np in Vdd out -2 8\n"), bad),
                  L"Stage15.EDA.IrsimSim_RejectNegativeGateLength");
    }

    // 47. Data I/O ABEL PLD HDL (.abl)
    {
        const char* abl =
            "MODULE addr_dec\n"
            "TITLE 'SPI Chip-Select & Sync Register'\n"
            "\" Double-quoted ABEL comment on its own line \"\n"
            "dec DEVICE 'P16V8';\n"
            "CLK, A15, A14, RW PIN 1, 2, 3, 4;\n"
            "CS_N, Q_SYNC PIN 18, 19 ISTYPE 'reg,buffer';\n"
            "EQUATIONS\n"
            "!CS_N = A15 & !A14 & RW;\n"
            "Q_SYNC := A15 $ A14;\n"
            "Q_SYNC.clk = CLK;\n"
            "END addr_dec\n";
        ParsedEdaBoard b, bad;
        tc.Record(EdaViewer::IsEdaExtension(L".abl") &&
                  EdaViewer::InspectEdaFile(writeText(L"addr_dec.abl", abl), b) &&
                  b.valid && !b.traces.empty() && EdaHasLabel(b, L"addr_dec") && EdaHasLabel(b, L"P16V8"),
                  L"Stage15.EDA.DataIoAbel_CombinationalAndRegisteredEquations");
        tc.Record(!EdaViewer::InspectEdaFile(writeText(L"bad.abl", "MODULE broken\nEQUATIONS\nY = A & ;\nEND\n"), bad),
                  L"Stage15.EDA.DataIoAbel_RejectMalformedExpr");
    }

    // 48. Microchip / Atmel WinCUPL PLD Design (.pld)
    {
        const char* pld =
            "Name      GlueDec ;\n"
            "PartNo   001 ;\n"
            "Device   g16v8a ;\n"
            "/* Pin assignments */\n"
            "Pin 1 = CLK ;\n"
            "Pin 2 = EN ;\n"
            "Pin 3 = SEL ;\n"
            "Pin 19 = Y_OUT ;\n"
            "Pin 18 = STATE0 ;\n"
            "$DEFINE ACTIVE (EN & !SEL)\n"
            "Y_OUT = ACTIVE # (EN $ SEL) ;\n"
            "STATE0.d = !STATE0 & EN ;\n";
        ParsedEdaBoard b, bad;
        tc.Record(EdaViewer::IsEdaExtension(L".pld") &&
                  EdaViewer::InspectEdaFile(writeText(L"glue.pld", pld), b) &&
                  b.valid && !b.traces.empty() && EdaHasLabel(b, L"GlueDec") && EdaHasLabel(b, L"g16v8a"),
                  L"Stage15.EDA.WinCuplPld_DefineMacroAndRegisteredDotD");
        tc.Record(!EdaViewer::InspectEdaFile(writeText(L"bad.pld", "/* unterminated comment\nName x;\nY = A;\n"), bad),
                  L"Stage15.EDA.WinCuplPld_RejectUnterminatedComment");
    }

    // 49. BTOR2 Word-Level Hardware Verification Model (.btor2)
    {
        const char* btor2 =
            "; 8-bit wrapping counter safety check\n"
            "1 sort bitvec 1\n"
            "2 sort bitvec 8\n"
            "3 zero 2\n"
            "4 one 2\n"
            "5 input 1 en\n"
            "6 state 2 cnt\n"
            "7 init 2 6 3\n"
            "8 add 2 6 4\n"
            "9 ite 2 5 8 6\n"
            "10 next 2 6 9\n"
            "11 ones 2\n"
            "12 eq 1 6 11\n"
            "13 bad 12 cnt_hit_255\n";
        ParsedEdaBoard b, bad;
        tc.Record(EdaViewer::IsEdaExtension(L".btor2") &&
                  EdaViewer::InspectEdaFile(writeText(L"counter.btor2", btor2), b) &&
                  b.valid && !b.traces.empty() && EdaHasLabel(b, L"BAD:cnt_hit_255"),
                  L"Stage15.EDA.Btor2_StateNextIteAndBadProperty");
        tc.Record(!EdaViewer::InspectEdaFile(writeText(L"bad.btor2", "1 sort bitvec 8\n2 add 1 99 98\n"), bad),
                  L"Stage15.EDA.Btor2_RejectUndefinedOperandNodeId");
    }

    // 50. Si2 / Cadence Common Power Format (.cpf)
    {
        const char* cpf =
            "set_cpf_version 2.0\n"
            "set_design soc_vision\n"
            "create_power_nets -nets {VDD_AON} -voltage 0.85\n"
            "create_power_nets -nets {VDD_NPU} -voltage 0.75\n"
            "create_ground_nets -nets {VSS}\n"
            "create_nominal_condition -name aon_nom -voltage 0.85\n"
            "create_nominal_condition -name npu_off -voltage 0.0\n"
            "create_power_domain -name PD_AON -default\n"
            "update_power_domain -name PD_AON -primary_power_net VDD_AON -primary_ground_net VSS\n"
            "create_power_domain -name PD_NPU -instances {u_npu_core} -shutoff_condition {npu_pso}\n"
            "create_power_switch_rule -name SW_NPU -domain PD_NPU -external_power_net VDD_AON\n"
            "create_isolation_rule -name ISO_NPU -from PD_NPU\n"
            "create_power_mode -name PM_SLEEP -domain_conditions {PD_AON@aon_nom PD_NPU@off} -default\n"
            "end_design\n";
        ParsedEdaBoard b, bad;
        tc.Record(EdaViewer::IsEdaExtension(L".cpf") &&
                  EdaViewer::InspectEdaFile(writeText(L"soc.cpf", cpf), b) &&
                  b.valid && b.components.size() == 2u && EdaHasLabel(b, L"soc_vision") && EdaHasLabel(b, L"PM_SLEEP"),
                  L"Stage15.EDA.CadenceCpf_PowerDomainsSwitchIsoAndModes");
        tc.Record(!EdaViewer::InspectEdaFile(writeText(L"bad.cpf", "puts \"just a normal tcl script\"\n"), bad),
                  L"Stage15.EDA.CadenceCpf_RejectPlainTclScript");
    }

    for (const auto& f : createdFiles) DeleteFileW(f.c_str());
    RemoveDirectoryW(workDir.c_str());

    tc.Record(ReaderGuard::StoppedCount() == guardBefore, L"Stage15.EDA.PldRfVlsi_ZeroReaderFaults");
}

} // namespace Explorer2::SelfTestSuite
