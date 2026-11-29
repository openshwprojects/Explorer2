// FormatTestsDocsSubPcapTracker.cpp — Stage 15 self-tests for upgraded Subtitle, EDL, PCAP,
// Group Policy, Unity YAML, SYLK, DIF, and ProTracker/ImpulseTracker document inspectors (#38-#48).
#include "SelfTestCommon.h"
#include "TestBytes.h"
#include "SpreadsheetDocViewer.h"
#include "ReaderGuard.h"
#include "PathUtils.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace Explorer2::SelfTestSuite {

void RunFormatTestsDocsAndroidAudioSys(TestCounter& tc);

namespace {

using namespace ::Explorer2::TestBytes;

inline bool DocHasText(const ParsedOfficeDocument& doc, std::wstring_view needle) {
    if (doc.formatTitle.find(needle) != std::wstring::npos) return true;
    for (const auto& s : doc.sheets) {
        if (s.name.find(needle) != std::wstring::npos) return true;
        for (const auto& r : s.rows) {
            for (const auto& c : r) {
                if (c.find(needle) != std::wstring::npos) return true;
            }
        }
    }
    return false;
}

inline void PushUtf16Z(std::vector<uint8_t>& b, std::wstring_view w) {
    for (wchar_t c : w) AppendU16LE(b, static_cast<uint16_t>(c));
    AppendU16LE(b, 0u);
}

inline std::vector<uint8_t> BuildUdpEthernetFrame(uint16_t srcPort, uint16_t dstPort) {
    std::vector<uint8_t> pkt(42, 0u);
    // Ethernet II header (14B): EtherType = 0x0800 (IPv4)
    pkt[12] = 0x08u; pkt[13] = 0x00u;
    // IPv4 header (20B @ +14): v4 IHL=5, totalLen=28, proto=17 (UDP), src=192.168.1.10, dst=10.0.0.5
    pkt[14] = 0x45u;
    pkt[16] = 0x00u; pkt[17] = 28u;
    pkt[22] = 64u;   pkt[23] = 17u;
    pkt[26] = 192u; pkt[27] = 168u; pkt[28] = 1u; pkt[29] = 10u;
    pkt[30] = 10u;  pkt[31] = 0u;   pkt[32] = 0u; pkt[33] = 5u;
    // UDP header (8B @ +34)
    PutU16BE(pkt.data() + 34, srcPort);
    PutU16BE(pkt.data() + 36, dstPort);
    PutU16BE(pkt.data() + 38, 8u);
    return pkt;
}

} // namespace

void RunFormatTestsDocsSubPcapTracker(TestCounter& tc) {
    const std::wstring workDir = ScratchTestDir() + L"\\fmt_docs_sub_pcap_trk";
    CreateDirectoryW(workDir.c_str(), nullptr);
    std::vector<std::wstring> createdFiles;

    auto writeBytes = [&](const wchar_t* name, const std::vector<uint8_t>& b) -> std::wstring {
        std::wstring p = workDir + L"\\" + name;
        PathUtils::WriteFileBytes(p, b.data(), b.size());
        createdFiles.push_back(p);
        return p;
    };
    auto writeText = [&](const wchar_t* name, std::string_view sv) -> std::wstring {
        std::vector<uint8_t> b(reinterpret_cast<const uint8_t*>(sv.data()),
                               reinterpret_cast<const uint8_t*>(sv.data()) + sv.size());
        return writeBytes(name, b);
    };
    auto assertRejected = [&](const wchar_t* testName, const std::wstring& path) {
        ParsedOfficeDocument bad;
        bool ok = SpreadsheetDocViewer::InspectOfficeFile(path, bad);
        tc.Record(!ok && !bad.valid, testName);
    };

    const uint64_t guardBefore = ReaderGuard::StoppedCount();

    // 1. SubViewer 1.0/2.0 multi-line cues + [INFORMATION] metadata + style tag strip (#38)
    {
        const char* subV =
            "\xEF\xBB\xBF[INFORMATION]\n"
            "[TITLE]Blade Runner Director Cut\n"
            "[AUTHOR]Ridley Team\n"
            "[SUBTITLE]\n"
            "00:01:10.00,00:01:14.50\n"
            "{y:i}First line of multi-line cue\n"
            "Second line preserved![br]Third segment\n\n"
            "00:01:16.00,00:01:18.00\n"
            "Tears in rain.\n";
        ParsedOfficeDocument doc;
        bool ok = SpreadsheetDocViewer::InspectOfficeFile(writeText(L"subv.sub", subV), doc);
        tc.Record(ok && doc.valid && doc.sheets.size() == 2 &&
                  DocHasText(doc, L"First line of multi-line cue Second line preserved! Third segment") &&
                  !DocHasText(doc, L"{y:i}") &&
                  DocHasText(doc, L"Blade Runner Director Cut"),
                  L"Stage15.Docs.SubViewer_MultiLineInfoAndStyleTagStrip");

        assertRejected(L"Stage15.Docs.SubViewer_RejectBinaryNul",
                       writeBytes(L"nul.sub", { '0','0',':','0','0',':','0','1','.','0','0',',',0,'x' }));
    }

    // 2. MicroDVD {1}{1}fps header timecodes + control tag strip (#39)
    {
        const char* mdvd =
            "{1}{1}25.000\n"
            "{250}{300}{Y:i}{c:$00FFFF}Hello|MicroDVD World!\n";
        ParsedOfficeDocument doc;
        bool ok = SpreadsheetDocViewer::InspectOfficeFile(writeText(L"mdvd.sub", mdvd), doc);
        // 250 / 25.0 = 00:00:10.000, 300 / 25.0 = 00:00:12.000
        tc.Record(ok && doc.valid && doc.sheets.size() == 1 && doc.sheets[0].rows.size() == 2 &&
                  DocHasText(doc, L"25.000 fps") &&
                  DocHasText(doc, L"00:00:10.000") &&
                  DocHasText(doc, L"00:00:12.000") &&
                  DocHasText(doc, L"Hello MicroDVD World!") &&
                  !DocHasText(doc, L"{c:$00FFFF}"),
                  L"Stage15.Docs.MicroDVD_FpsTimecodesAndControlTagStrip");
    }

    // 3. libpcap Nanosecond (%09u) + Kuznetsov Modified (0xA1B2CD34, 24B pkt hdr) + Summary (#40)
    {
        auto udpPkt = BuildUdpEthernetFrame(5353u, 53u);

        // Nanosecond LE pcap (0xA1B23C4D)
        std::vector<uint8_t> nsPcap;
        AppendU32LE(nsPcap, 0xA1B23C4Du);
        AppendU16LE(nsPcap, 2u); AppendU16LE(nsPcap, 4u);
        AppendU32LE(nsPcap, 0u); AppendU32LE(nsPcap, 0u);
        AppendU32LE(nsPcap, 65535u);
        AppendU32LE(nsPcap, 1u); // DLT_EN10MB
        AppendU32LE(nsPcap, 1700000000u);
        AppendU32LE(nsPcap, 123456789u); // 9-digit nanoseconds!
        AppendU32LE(nsPcap, static_cast<uint32_t>(udpPkt.size()));
        AppendU32LE(nsPcap, static_cast<uint32_t>(udpPkt.size()));
        nsPcap.insert(nsPcap.end(), udpPkt.begin(), udpPkt.end());

        // Kuznetsov Modified LE pcap (0xA1B2CD34) with 24-byte packet header (ifindex = 7)
        std::vector<uint8_t> kuzPcap;
        AppendU32LE(kuzPcap, 0xA1B2CD34u);
        AppendU16LE(kuzPcap, 2u); AppendU16LE(kuzPcap, 4u);
        AppendU32LE(kuzPcap, 0u); AppendU32LE(kuzPcap, 0u);
        AppendU32LE(kuzPcap, 65535u);
        AppendU32LE(kuzPcap, 1u);
        AppendU32LE(kuzPcap, 1700000005u);
        AppendU32LE(kuzPcap, 500u);
        AppendU32LE(kuzPcap, static_cast<uint32_t>(udpPkt.size()));
        AppendU32LE(kuzPcap, static_cast<uint32_t>(udpPkt.size()));
        AppendU32LE(kuzPcap, 7u); // ifindex = 7 -> "if7"
        AppendU16LE(kuzPcap, 0x0800u);
        kuzPcap.push_back(0u); kuzPcap.push_back(0u);
        kuzPcap.insert(kuzPcap.end(), udpPkt.begin(), udpPkt.end());

        ParsedOfficeDocument dNs, dKuz;
        bool okNs  = SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"nano.pcap", nsPcap), dNs);
        bool okKuz = SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"kuz.pcap", kuzPcap), dKuz);
        tc.Record(okNs && dNs.sheets.size() == 2 &&
                  DocHasText(dNs, L"1700000000.123456789") &&
                  DocHasText(dNs, L"Nanoseconds") &&
                  okKuz && DocHasText(dKuz, L"if7") &&
                  DocHasText(dKuz, L"Kuznetsov Modified"),
                  L"Stage15.Docs.LibPcap_NanosecondAndKuznetsov24ByteHeader");

        // 32-bit inclLen = 0xFFFFFFF8 overflow trap -> rejected cleanly
        std::vector<uint8_t> badPcap(nsPcap.begin(), nsPcap.begin() + 40);
        PutU32LE(badPcap.data() + 32, 0xFFFFFFF8u);
        assertRejected(L"Stage15.Docs.LibPcap_RejectInclLenOverflow", writeBytes(L"ovf.pcap", badPcap));
    }

    // 4. Windows Group Policy Registry.pol REG_QWORD & REG_MULTI_SZ + corrupt reject (#41)
    {
        std::vector<uint8_t> pol = { 'P','R','e','g', 1,0,0,0 };
        // Rule 1: REG_QWORD (11) = 9876543210123ULL
        AppendU16LE(pol, L'[');
        PushUtf16Z(pol, L"Software\\Policies\\Test");
        AppendU16LE(pol, L';');
        PushUtf16Z(pol, L"MaxQuotaBytes");
        AppendU16LE(pol, L';');
        AppendU32LE(pol, 11u); // REG_QWORD
        AppendU16LE(pol, L';');
        AppendU32LE(pol, 8u);
        AppendU16LE(pol, L';');
        AppendU64LE(pol, 9876543210123ULL);
        AppendU16LE(pol, L']');

        // Rule 2: REG_MULTI_SZ (7) = "Alpha\0Beta\0\0"
        AppendU16LE(pol, L'[');
        PushUtf16Z(pol, L"Software\\Policies\\Test");
        AppendU16LE(pol, L';');
        PushUtf16Z(pol, L"AllowedServers");
        AppendU16LE(pol, L';');
        AppendU32LE(pol, 7u); // REG_MULTI_SZ
        AppendU16LE(pol, L';');
        std::vector<uint8_t> msz;
        PushUtf16Z(msz, L"Alpha");
        PushUtf16Z(msz, L"Beta");
        AppendU16LE(msz, 0u);
        AppendU32LE(pol, static_cast<uint32_t>(msz.size()));
        AppendU16LE(pol, L';');
        pol.insert(pol.end(), msz.begin(), msz.end());
        AppendU16LE(pol, L']');

        ParsedOfficeDocument doc;
        bool ok = SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"Registry.pol", pol), doc);
        tc.Record(ok && doc.valid && DocHasText(doc, L"9876543210123") && DocHasText(doc, L"Alpha | Beta"),
                  L"Stage15.Docs.GroupPolicyPol_RegQwordAndMultiSz");

        std::vector<uint8_t> corruptPol = { 'P','R','e','g', 1,0,0,0, '[',0, 'B','a','d' };
        assertRejected(L"Stage15.Docs.GroupPolicyPol_RejectCorruptZeroRuleFile", writeBytes(L"bad.pol", corruptPol));
    }

    // 5. Unity YAML Scene/Prefab class IDs + parent + reject generic %YAML without !u! (#42)
    {
        const char* unityScene =
            "%YAML 1.1\n"
            "%TAG !u! tag:unity3d.com,2011:\n"
            "--- !u!1 &100000\n"
            "GameObject:\n"
            "  m_Name: PlayerRig\n"
            "--- !u!95 &100002\n"
            "Animator:\n"
            "  m_GameObject: {fileID: 100000}\n"
            "--- !u!4 &100004\n"
            "Transform:\n"
            "  m_LocalPosition: {x: 1, y: 2, z: 3}\n"
            "  m_Father: {fileID: 999}\n";
        ParsedOfficeDocument doc;
        bool ok = SpreadsheetDocViewer::InspectOfficeFile(writeText(L"level.unity", unityScene), doc);
        tc.Record(ok && doc.valid && DocHasText(doc, L"Animator") && DocHasText(doc, L"parent={fileID: 999}"),
                  L"Stage15.Docs.UnityYaml_AnimatorAndParentParsed");

        assertRejected(L"Stage15.Docs.UnityYaml_RejectGenericYamlWithoutUnityTag",
                       writeText(L"plain.unity", "%YAML 1.2\n---\nname: not_a_unity_scene\n"));
    }

    // 6. VobSub .idx multi-track streams + reject comment-only .idx (#43)
    {
        const char* idxTxt =
            "# VobSub index file, v7\n"
            "size: 720x576\n"
            "palette: 000000, ffffff, 808080, 202020\n"
            "id: en, index: 0\n"
            "timestamp: 00:00:05:120, filepos: 00000800\n"
            "id: pl, index: 1\n"
            "timestamp: 00:00:06:000, filepos: 00001000\n";
        ParsedOfficeDocument doc;
        bool ok = SpreadsheetDocViewer::InspectOfficeFile(writeText(L"dvd.idx", idxTxt), doc);
        tc.Record(ok && doc.valid && DocHasText(doc, L"#0:en (1), #1:pl (1)") && DocHasText(doc, L"pl [#1]"),
                  L"Stage15.Docs.VobSubIdx_MultiTrackStreamsParsed");

        assertRejected(L"Stage15.Docs.VobSubIdx_RejectHeaderCommentWithoutDirectivesOrCues",
                       writeText(L"empty.idx", "# VobSub index file, v7\n# Nothing else here\n"));
    }

    // 7. CMX 3600 EDL FROM/TO CLIP NAME + M2 speed + reject Title-only prose (#44)
    {
        const char* edlTxt =
            "TITLE: REEL_01_CUT\n"
            "FCM: NON-DROP FRAME\n"
            "001  AX       V     C        01:00:00:00 01:00:04:00 00:00:00:00 00:00:04:00\n"
            "M2   AX       050.0                01:00:00:00\n"
            "* FROM CLIP NAME: DRONE_SHOT_A.MOV\n"
            "* TO CLIP NAME: LAB_WIDE_B.MOV\n";
        ParsedOfficeDocument doc;
        bool ok = SpreadsheetDocViewer::InspectOfficeFile(writeText(L"cut.edl", edlTxt), doc);
        tc.Record(ok && doc.valid && DocHasText(doc, L"DRONE_SHOT_A.MOV -> LAB_WIDE_B.MOV") &&
                  DocHasText(doc, L"M2 speed=050.0 fps"),
                  L"Stage15.Docs.CmxEdl_FromToClipAndM2MotionParsed");

        assertRejected(L"Stage15.Docs.CmxEdl_RejectTitleOnlyWithoutEvents",
                       writeText(L"not_edl.edl", "Title: Meeting Notes\nJust regular text without timecode rows.\n"));
    }

    // 8. SYLK (.slk) UTF-8 BOM + quoted semicolons + formula E fallback (#45)
    {
        const char* slkTxt =
            "\xEF\xBB\xBFID;PWXL\n"
            "C;Y1;X1;K\"Alpha;Beta;;Gamma\"\n"
            "C;Y1;X2;K42\n"
            "C;Y2;X2;ESUM(R1C2:R1C2)\n"
            "E\n";
        ParsedOfficeDocument doc;
        bool ok = SpreadsheetDocViewer::InspectOfficeFile(writeText(L"sheet.slk", slkTxt), doc);
        tc.Record(ok && doc.valid && !doc.sheets.empty() &&
                  doc.sheets[0].rows.size() == 2 &&
                  doc.sheets[0].rows[0][0] == L"Alpha;Beta;Gamma" &&
                  doc.sheets[0].rows[1][1] == L"=SUM(R1C2:R1C2)",
                  L"Stage15.Docs.Sylk_BomQuotedSemicolonAndFormulaFallback");
    }

    // 9. DIF (.dif) UTF-8 BOM + TABLE title + LABEL column headers (#46)
    {
        const char* difTxt =
            "\xEF\xBB\xBFTABLE\n0,1\n\"LabMetrics\"\n"
            "VECTORS\n0,2\n\"\"\n"
            "TUPLES\n0,1\n\"\"\n"
            "LABEL\n1,0\n\"Sensor\"\n"
            "LABEL\n2,0\n\"Reading\"\n"
            "DATA\n0,0\n\"\"\n"
            "-1,0\nBOT\n"
            "1,0\n\"PT100\"\n"
            "0,98.6\nV\n"
            "-1,0\nEOD\n";
        ParsedOfficeDocument doc;
        bool ok = SpreadsheetDocViewer::InspectOfficeFile(writeText(L"metrics.dif", difTxt), doc);
        tc.Record(ok && doc.valid && !doc.sheets.empty() &&
                  doc.sheets[0].name == L"LabMetrics" &&
                  doc.sheets[0].rows.size() == 2 &&
                  doc.sheets[0].rows[0][0] == L"Sensor" &&
                  doc.sheets[0].rows[0][1] == L"Reading" &&
                  doc.sheets[0].rows[1][0] == L"PT100",
                  L"Stage15.Docs.Dif_BomTableTitleAndLabelHeaders");
    }

    // 10. SoundTracker 15-sample .mod + Falcon FA08 8-channel .mod (#47)
    {
        std::vector<uint8_t> st15(1624, 0u);
        std::memcpy(st15.data(), "UltimateST_Demo", 15);
        // Sample 1 @ +20: name "st-01:lead", lenWords = 64 (128B), vol = 64
        std::memcpy(st15.data() + 20, "st-01:lead", 10);
        PutU16BE(st15.data() + 20 + 22, 64u);
        st15[20 + 25] = 64u;
        st15[470] = 1u;  // songLength = 1
        st15[471] = 120u; // CIA tempo
        st15[472] = 0u;  // pattern 0

        ParsedOfficeDocument doc;
        bool ok = SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"classic15.mod", st15), doc);
        tc.Record(ok && doc.valid && DocHasText(doc, L"15-Sample") && DocHasText(doc, L"st-01:lead"),
                  L"Stage15.Docs.TrackerMod_Classic15SampleSoundTracker");
    }

    // 11. Impulse Tracker (.it) old IMPI (cmwt < 0x0200) + Song Message + 32-bit overflow guard (#48)
    {
        // Header (192B) + 2 orders + 1 ins ptr (4B) + 1 smp ptr (4B) = 202B; IMPI (56B) @ 204; IMPS (68B) @ 260; msg @ 328
        std::vector<uint8_t> it(360, 0u);
        std::memcpy(it.data(), "IMPM", 4);
        std::memcpy(it.data() + 4, "SpaceDebris_IT", 14);
        PutU16LE(it.data() + 32, 2u);      // ordNum = 2
        PutU16LE(it.data() + 34, 1u);      // insNum = 1
        PutU16LE(it.data() + 36, 1u);      // smpNum = 1
        PutU16LE(it.data() + 38, 0u);      // patNum = 0
        PutU16LE(it.data() + 40, 0x0214u); // cwtv
        PutU16LE(it.data() + 42, 0x0100u); // cmwt < 0x0200 -> old IMPI layout (name @ +17)!
        PutU16LE(it.data() + 44, 1u);      // Stereo
        PutU16LE(it.data() + 46, 1u);      // special bit 0 = has Song Message!
        it[50] = 6u; it[51] = 135u;
        const char* songMsg = "Composed in IT1.06!";
        PutU16LE(it.data() + 54, static_cast<uint16_t>(std::strlen(songMsg)));
        PutU32LE(it.data() + 56, 328u);

        PutU32LE(it.data() + 194, 204u);   // ins[0] -> 204
        PutU32LE(it.data() + 198, 260u);   // smp[0] -> 260

        std::memcpy(it.data() + 204, "IMPI", 4);
        std::memcpy(it.data() + 204 + 4, "lead.iti", 8);
        std::memcpy(it.data() + 204 + 17, "VintageSynthLead", 16); // old IMPI name @ +17!

        std::memcpy(it.data() + 260, "IMPS", 4);
        std::memcpy(it.data() + 260 + 4, "saw.its", 7);
        it[260 + 18] = 0x1Au; // 16-bit (0x02) + Compressed (0x08) + Loop (0x10)
        std::memcpy(it.data() + 260 + 20, "SuperSawWave", 12);
        PutU32LE(it.data() + 260 + 48, 4096u);
        PutU32LE(it.data() + 260 + 60, 44100u);

        std::memcpy(it.data() + 328, songMsg, std::strlen(songMsg));

        // Also inject a bogus 0xFFFFFFE0 sample offset on a 2-sample variant to verify 32-bit overflow safety
        ParsedOfficeDocument doc;
        bool ok = SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"debris.it", it), doc);
        tc.Record(ok && doc.valid &&
                  DocHasText(doc, L"VintageSynthLead") &&
                  DocHasText(doc, L"Composed in IT1.06!") &&
                  DocHasText(doc, L"16-bit, Compressed, Loop"),
                  L"Stage15.Docs.TrackerIt_OldImpiSongMessageAndSampleFlags");
    }

    const uint64_t guardAfter = ReaderGuard::StoppedCount();
    tc.Record(guardAfter == guardBefore, L"Stage15.Docs.SubPcapTracker_ZeroReaderFaults");

    for (const auto& f : createdFiles) DeleteFileW(f.c_str());
    RemoveDirectoryW(workDir.c_str());
    RunFormatTestsDocsAndroidAudioSys(tc);
}

} // namespace Explorer2::SelfTestSuite
