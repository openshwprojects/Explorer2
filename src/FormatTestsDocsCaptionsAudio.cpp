// FormatTestsDocsCaptionsAudio.cpp — Stage 15 self-tests of the lyrics and caption readers (LRC, SBV, TTML/DFXP,
// SAMI) and of the audio inspectors for Monkey's Audio, DSD Stream File, True Audio and AMR / AMR-WB.
#include "SelfTestCommon.h"
#include "TestBytes.h"
#include "Crc32.h"
#include "SpreadsheetDocViewer.h"
#include "ReaderGuard.h"
#include "PathUtils.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Explorer2::SelfTestSuite {

namespace {

using namespace ::Explorer2::TestBytes;
using Bytes = std::vector<uint8_t>;

bool DocHasText(const ParsedOfficeDocument& doc, std::wstring_view needle) {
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

// The value next to a property name in any two-column sheet; empty when the property is not there
std::wstring DocProperty(const ParsedOfficeDocument& doc, std::wstring_view name) {
    for (const auto& s : doc.sheets) {
        for (const auto& r : s.rows) {
            if (r.size() >= 2 && r[0] == name) return r[1];
        }
    }
    return {};
}

// ID3v2.3 tag of Latin-1 text frames
Bytes BuildId3v2Tag(const std::vector<std::pair<const char*, const char*>>& frames) {
    Bytes body;
    for (const auto& [id, text] : frames) {
        AppendStr(body, id);
        AppendU32BE(body, static_cast<uint32_t>(std::strlen(text) + 1));
        AppendU16BE(body, 0);
        AppendU8(body, 0); // Latin-1
        AppendStr(body, text);
    }
    Bytes tag;
    AppendStr(tag, "ID3");
    AppendU8(tag, 3); AppendU8(tag, 0); AppendU8(tag, 0);
    const uint32_t n = static_cast<uint32_t>(body.size());
    AppendU8(tag, (n >> 21) & 0x7Fu); AppendU8(tag, (n >> 14) & 0x7Fu); AppendU8(tag, (n >> 7) & 0x7Fu); AppendU8(tag, n & 0x7Fu);
    tag.insert(tag.end(), body.begin(), body.end());
    return tag;
}

// APEv2 tag (header, text items, footer)
Bytes BuildApeV2Tag(const std::vector<std::pair<const char*, const char*>>& items) {
    Bytes body;
    for (const auto& [key, value] : items) {
        AppendU32LE(body, static_cast<uint32_t>(std::strlen(value)));
        AppendU32LE(body, 0);
        AppendStr(body, key);
        AppendU8(body, 0);
        AppendStr(body, value);
    }
    Bytes tag;
    auto block = [&](uint32_t flags) {
        AppendStr(tag, "APETAGEX");
        AppendU32LE(tag, 2000);
        AppendU32LE(tag, static_cast<uint32_t>(body.size() + 32));
        AppendU32LE(tag, static_cast<uint32_t>(items.size()));
        AppendU32LE(tag, flags);
        AppendU64LE(tag, 0);
    };
    block(0xA0000000u);
    tag.insert(tag.end(), body.begin(), body.end());
    block(0x80000000u);
    return tag;
}

// Monkey's Audio 3.99: 44.1 kHz, 16-bit stereo, three frames, an APEv2 tag
Bytes BuildApe399(uint16_t level) {
    Bytes b;
    AppendStr(b, "MAC ");
    AppendU16LE(b, 3990); AppendU16LE(b, 0);
    AppendU32LE(b, 52);   // descriptor bytes
    AppendU32LE(b, 24);   // header bytes
    AppendU32LE(b, 12);   // seek table bytes
    AppendU32LE(b, 44);   // stored WAV header
    AppendU32LE(b, 300);  // frame data bytes
    AppendU32LE(b, 0);
    AppendU32LE(b, 0);    // terminating bytes
    for (int i = 0; i < 16; ++i) AppendU8(b, static_cast<uint8_t>(0x10 + i)); // MD5
    AppendU16LE(b, level); AppendU16LE(b, 0);
    AppendU32LE(b, 73728u * 4u);  // blocks per frame
    AppendU32LE(b, 51840);        // blocks of the last frame
    AppendU32LE(b, 3);            // frames
    AppendU16LE(b, 16); AppendU16LE(b, 2);
    AppendU32LE(b, 44100);
    b.resize(b.size() + 12 + 44 + 300, 0x5Au);
    const Bytes tag = BuildApeV2Tag({ { "Title", "Glacier Meltwater" }, { "Artist", "Explorer2 Ensemble" } });
    b.insert(b.end(), tag.begin(), tag.end());
    return b;
}

// DSD Stream File: DSD64 stereo, one 4096-byte block per channel, an ID3v2 tag at the end
Bytes BuildDsf(uint32_t bitsPerSample, bool withFmtChunk) {
    const Bytes tag = BuildId3v2Tag({ { "TIT2", "Tide Pools" }, { "TPE1", "Explorer2 Ensemble" } });
    const uint64_t dataBytes = 2u * 4096u;
    const uint64_t metadataAt = 28 + 52 + 12 + dataBytes;
    Bytes b;
    AppendStr(b, "DSD ");
    AppendU64LE(b, 28);
    AppendU64LE(b, metadataAt + tag.size());
    AppendU64LE(b, metadataAt);
    AppendStr(b, withFmtChunk ? "fmt " : "junk");
    AppendU64LE(b, 52);
    AppendU32LE(b, 1);          // format version
    AppendU32LE(b, 0);          // DSD raw
    AppendU32LE(b, 2);          // stereo
    AppendU32LE(b, 2);          // channels
    AppendU32LE(b, 2822400);
    AppendU32LE(b, bitsPerSample);
    AppendU64LE(b, 4096u * 8u); // samples per channel
    AppendU32LE(b, 4096);
    AppendU32LE(b, 0);
    AppendStr(b, "data");
    AppendU64LE(b, 12 + dataBytes);
    b.resize(b.size() + static_cast<size_t>(dataBytes), 0x69u);
    b.insert(b.end(), tag.begin(), tag.end());
    return b;
}

// True Audio: 48 kHz 16-bit stereo, 120000 samples (three frames), APEv2 tag at the end
Bytes BuildTta(const char* magic, bool goodCrc) {
    Bytes b;
    AppendStr(b, magic);
    AppendU16LE(b, 1); AppendU16LE(b, 2); AppendU16LE(b, 16);
    AppendU32LE(b, 48000);
    AppendU32LE(b, 120000);
    AppendU32LE(b, Checksum::Crc32(b.data(), b.size()) ^ (goodCrc ? 0u : 0x00FF00FFu));
    b.resize(b.size() + 16 + 600, 0x3Cu); // seek table of three frames and its CRC, then the frames
    const Bytes tag = BuildApeV2Tag({ { "Title", "Shoreline" }, { "Genre", "Field Recording" } });
    b.insert(b.end(), tag.begin(), tag.end());
    return b;
}

// AMR storage format: frames of the given types, 20 ms each
Bytes BuildAmr(bool wideBand, const std::vector<std::pair<uint8_t, int>>& plan) {
    static const uint8_t kNarrow[16] = { 13, 14, 16, 18, 20, 21, 27, 32, 6, 1, 1, 1, 1, 1, 1, 1 };
    static const uint8_t kWide[16]   = { 18, 24, 33, 37, 41, 47, 51, 59, 61, 6, 1, 1, 1, 1, 1, 1 };
    Bytes b;
    AppendStr(b, wideBand ? "#!AMR-WB\n" : "#!AMR\n");
    for (const auto& [type, count] : plan) {
        const size_t bytes = wideBand ? kWide[type] : kNarrow[type];
        for (int i = 0; i < count; ++i) {
            AppendU8(b, static_cast<uint8_t>((type << 3) | 0x04u));
            b.resize(b.size() + bytes - 1, 0xA5u);
        }
    }
    return b;
}

} // namespace

void RunFormatTestsDocsCaptionsAudio(TestCounter& tc) {
    const std::wstring workDir = ScratchTestDir() + L"\\fmt_docs_captions_audio";
    CreateDirectoryW(workDir.c_str(), nullptr);
    std::vector<std::wstring> createdFiles;

    auto writeBytes = [&](const wchar_t* name, const Bytes& b) -> std::wstring {
        std::wstring p = workDir + L"\\" + name;
        PathUtils::WriteFileBytes(p, b.data(), b.size());
        createdFiles.push_back(p);
        return p;
    };
    auto writeText = [&](const wchar_t* name, std::string_view sv) -> std::wstring {
        return writeBytes(name, Bytes(reinterpret_cast<const uint8_t*>(sv.data()),
                                      reinterpret_cast<const uint8_t*>(sv.data()) + sv.size()));
    };
    auto assertRejected = [&](const wchar_t* testName, const std::wstring& path) {
        ParsedOfficeDocument bad;
        const bool ok = SpreadsheetDocViewer::InspectOfficeFile(path, bad);
        tc.Record(!ok && !bad.valid, testName);
    };
    // Opens the file; the detail of a failed test names what the reader made of it
    auto describe = [](const ParsedOfficeDocument& doc) {
        std::wstring s = L"title=\"" + doc.formatTitle + L"\" sheets=" + std::to_wstring(doc.sheets.size());
        for (const auto& sh : doc.sheets) s += L" " + sh.name + L":" + std::to_wstring(sh.rows.size());
        return s;
    };

    const uint64_t guardBefore = ReaderGuard::StoppedCount();

    // 0. Every extension of these readers opens as a document, and so do those of the tables they joined
    {
        bool allNew = true, allOld = true;
        for (const wchar_t* e : { L".lrc", L".sbv", L".ttml", L".dfxp", L".smi", L".sami", L".ape", L".dsf", L".tta", L".amr", L".awb" }) {
            allNew = allNew && SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(e);
        }
        for (const wchar_t* e : { L".csv", L".xlsx", L".mp3", L".ogg", L".flac", L".sub", L".key", L".eml", L".pst", L".srt", L".ics", L".mid" }) {
            allOld = allOld && SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(e);
        }
        tc.Record(allNew, L"Stage15.Docs.CaptionsAudio_ExtensionsRegistered");
        tc.Record(allOld, L"Stage15.Docs.CaptionsAudio_TableExtensionsStillRegistered");
        tc.Record(!SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".notadoc"), L"Stage15.Docs.CaptionsAudio_UnknownExtensionRefused");
    }

    // 1. LRC lyrics: ID tags, a line sung twice, word times, sorting by time
    {
        const char* lrc =
            "[ti:Northern Lights]\n"
            "[ar:Explorer2 Ensemble]\n"
            "[offset:+250]\n"
            "\n"
            "[00:17.20][00:48.60]Green fire above the snow\n"
            "[00:12.00]The sky begins to glow\n"
            "[00:21.10]<00:21.10>Colours <00:22.00>start <00:22.90>to flow\n"
            "[00:27.345]Silent and slow\n"
            "[01:05.00]\n";
        ParsedOfficeDocument doc;
        const bool ok = SpreadsheetDocViewer::InspectOfficeFile(writeText(L"song.lrc", lrc), doc);
        const bool rowsOk = ok && doc.valid && doc.sheets.size() == 2 && doc.sheets[0].rows.size() == 7 &&
                            doc.sheets[0].rows[1][1] == L"00:00:12.000" && doc.sheets[0].rows[1][2] == L"The sky begins to glow" &&
                            doc.sheets[0].rows[3][2] == L"Colours start to flow" &&
                            doc.sheets[0].rows[4][1] == L"00:00:27.345" &&
                            doc.sheets[0].rows[5][1] == L"00:00:48.600" && doc.sheets[0].rows[5][2] == L"Green fire above the snow";
        tc.Record(rowsOk, L"Stage15.Docs.Lrc_SortedLinesRepeatsAndWordTimes", describe(doc));
        tc.Record(ok && DocProperty(doc, L"Title") == L"Northern Lights" && DocProperty(doc, L"Offset (ms)") == L"+250" &&
                  DocProperty(doc, L"Timed lines") == L"6" && DocProperty(doc, L"Lines with text") == L"5" &&
                  DocProperty(doc, L"Lines sung at several times") == L"1" &&
                  DocProperty(doc, L"Last time tag") == L"00:01:05.000",
                  L"Stage15.Docs.Lrc_IdTagsAndSummary", describe(doc));

        assertRejected(L"Stage15.Docs.Lrc_RejectTextWithoutTimes", writeText(L"prose.lrc", "Just some words\nand a [bracket] here\n"));
        assertRejected(L"Stage15.Docs.Lrc_RejectIdTagsOnly", writeText(L"tags.lrc", "[ti:Nothing sung]\n[ar:Nobody]\n"));
    }

    // 2. YouTube SBV captions
    {
        const char* sbv =
            "0:00:01.000,0:00:03.500\n"
            "Welcome to the channel.\n"
            "\n"
            "0:00:04.200,0:00:07.000\n"
            "Today we look at a file manager\n"
            "that opens a thousand formats.\n"
            "\n"
            "0:01:10.250,0:01:12.000\n"
            "[music]\n";
        ParsedOfficeDocument doc;
        const bool ok = SpreadsheetDocViewer::InspectOfficeFile(writeText(L"captions.sbv", sbv), doc);
        tc.Record(ok && doc.valid && doc.sheets.size() == 2 && doc.sheets[0].rows.size() == 4 &&
                  doc.sheets[0].rows[1][1] == L"00:00:01.000" && doc.sheets[0].rows[1][2] == L"00:00:03.500" &&
                  doc.sheets[0].rows[1][3] == L"2.500" &&
                  DocHasText(doc, L"Today we look at a file manager") && DocHasText(doc, L"that opens a thousand formats.") &&
                  doc.sheets[0].rows[3][1] == L"00:01:10.250" && doc.sheets[0].rows[3][4] == L"[music]" &&
                  DocProperty(doc, L"Cues") == L"3" && DocProperty(doc, L"Running time") == L"00:01:12.000",
                  L"Stage15.Docs.Sbv_CuesTimesAndSummary", describe(doc));

        assertRejected(L"Stage15.Docs.Sbv_RejectSubRipTiming",
                       writeText(L"srt.sbv", "1\n00:00:01,000 --> 00:00:02,000\nNot an SBV file\n"));
        assertRejected(L"Stage15.Docs.Sbv_RejectPlainText", writeText(L"plain.sbv", "hello\nworld\n"));
    }

    // 3. TTML: clock times, frame times, offsets with a duration, <br/>, nested spans, entities
    {
        const char* ttml =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<tt xmlns=\"http://www.w3.org/ns/ttml\" xmlns:ttp=\"http://www.w3.org/ns/ttml#parameter\"\n"
            "    xmlns:tts=\"http://www.w3.org/ns/ttml#styling\" xml:lang=\"en\" ttp:frameRate=\"25\">\n"
            "  <head><metadata><ttm:title xmlns:ttm=\"http://www.w3.org/ns/ttml#metadata\">Harbour Documentary</ttm:title></metadata></head>\n"
            "  <body><div>\n"
            "    <!-- <p begin=\"0s\" end=\"1s\">commented out</p> -->\n"
            "    <p begin=\"00:00:01.000\" end=\"00:00:03.500\">The harbour wakes before dawn.</p>\n"
            "    <p begin=\"00:00:04:00\" end=\"00:00:06:12\">Boats leave<br/>with the <span tts:fontStyle=\"italic\">tide</span>.</p>\n"
            "    <p begin=\"7.5s\" dur=\"2s\">Gulls follow &amp; wait.</p>\n"
            "    <p begin=\"250f\" end=\"300f\">Nets come up full.</p>\n"
            "    <p>No time at all.</p>\n"
            "  </div></body>\n"
            "</tt>\n";
        ParsedOfficeDocument doc;
        const bool ok = SpreadsheetDocViewer::InspectOfficeFile(writeText(L"film.ttml", ttml), doc);
        const bool shape = ok && doc.valid && doc.sheets.size() == 2 && doc.sheets[0].rows.size() == 5;
        tc.Record(shape && doc.sheets[0].rows[1][1] == L"00:00:01.000" && doc.sheets[0].rows[1][2] == L"00:00:03.500" &&
                  doc.sheets[0].rows[1][4] == L"The harbour wakes before dawn." &&
                  doc.sheets[0].rows[2][1] == L"00:00:04.000" && doc.sheets[0].rows[2][2] == L"00:00:06.480" &&
                  doc.sheets[0].rows[2][4] == L"Boats leave / with the tide." &&
                  doc.sheets[0].rows[3][1] == L"00:00:07.500" && doc.sheets[0].rows[3][2] == L"00:00:09.500" &&
                  doc.sheets[0].rows[3][4] == L"Gulls follow & wait." &&
                  doc.sheets[0].rows[4][1] == L"00:00:10.000" && doc.sheets[0].rows[4][2] == L"00:00:12.000" &&
                  !DocHasText(doc, L"commented out"),
                  L"Stage15.Docs.Ttml_ClockFrameAndOffsetTimes", describe(doc));
        tc.Record(shape && doc.formatTitle == L"TTML Timed Text Subtitles (.ttml)" &&
                  DocProperty(doc, L"Title") == L"Harbour Documentary" && DocProperty(doc, L"Language") == L"en" &&
                  DocProperty(doc, L"Frame rate for frame times") == L"25.000" &&
                  DocProperty(doc, L"Cues of several lines") == L"1" &&
                  DocProperty(doc, L"Paragraphs without a begin time (left out)") == L"1",
                  L"Stage15.Docs.Ttml_TitleLanguageAndSummary", describe(doc));

        // DFXP, the older namespace, with tick times
        const char* dfxp =
            "<tt xmlns=\"http://www.w3.org/2006/10/ttaf1\" xmlns:ttp=\"http://www.w3.org/2006/10/ttaf1#parameter\" ttp:tickRate=\"10000000\">\n"
            "<body><div><p begin=\"10000000t\" end=\"35000000t\">Port budzi si\xC4\x99 przed \xC5\x9Bwitem.</p></div></body></tt>\n";
        ParsedOfficeDocument dfxpDoc;
        const bool okDfxp = SpreadsheetDocViewer::InspectOfficeFile(writeText(L"film.dfxp", dfxp), dfxpDoc);
        tc.Record(okDfxp && dfxpDoc.valid && dfxpDoc.formatTitle == L"DFXP Timed Text Subtitles (.dfxp)" &&
                  dfxpDoc.sheets[0].rows.size() == 2 && dfxpDoc.sheets[0].rows[1][1] == L"00:00:01.000" &&
                  dfxpDoc.sheets[0].rows[1][2] == L"00:00:03.500" &&
                  dfxpDoc.sheets[0].rows[1][4] == L"Port budzi si\u0119 przed \u015Bwitem." &&
                  DocProperty(dfxpDoc, L"Tick rate") == L"10000000",
                  L"Stage15.Docs.Dfxp_TickTimesAndUtf8Text", describe(dfxpDoc));

        assertRejected(L"Stage15.Docs.Ttml_RejectOtherRootElement",
                       writeText(L"drawing.ttml", "<?xml version=\"1.0\"?>\n<svg><p begin=\"1s\" end=\"2s\">x</p></svg>\n"));
        assertRejected(L"Stage15.Docs.Ttml_RejectDocumentWithoutCues",
                       writeText(L"empty.ttml", "<tt xmlns=\"http://www.w3.org/ns/ttml\"><body><div></div></body></tt>\n"));
    }

    // 4. SAMI: two language classes, blocks cleared by &nbsp;, <br>, numeric entities
    {
        const char* smi =
            "<SAMI>\n<HEAD>\n<TITLE>Lighthouse Keeper</TITLE>\n"
            "<STYLE TYPE=\"text/css\">\n<!--\nP { color: white; }\n.ENUSCC { Name: English; lang: en-US; }\n.PLPLCC { Name: Polski; lang: pl-PL; }\n-->\n</STYLE>\n"
            "</HEAD>\n<BODY>\n"
            "<SYNC Start=1000><P Class=ENUSCC>The lamp is lit at dusk.<P Class=PLPLCC>Lamp&#281; zapala si&#281; o zmierzchu.\n"
            "<SYNC Start=3500><P Class=ENUSCC>&nbsp;<P Class=PLPLCC>&nbsp;\n"
            "<SYNC Start=5000><P Class=ENUSCC>Ships pass<br>far below.\n"
            "<SYNC Start=8200><P Class=ENUSCC>&nbsp;\n"
            "</BODY>\n</SAMI>\n";
        ParsedOfficeDocument doc;
        const bool ok = SpreadsheetDocViewer::InspectOfficeFile(writeText(L"keeper.smi", smi), doc);
        const bool shape = ok && doc.valid && doc.sheets.size() == 2 && doc.sheets[0].rows.size() == 4;
        tc.Record(shape && doc.sheets[0].rows[1][1] == L"00:00:01.000" && doc.sheets[0].rows[1][2] == L"00:00:03.500" &&
                  doc.sheets[0].rows[1][4] == L"ENUSCC" && doc.sheets[0].rows[1][5] == L"The lamp is lit at dusk." &&
                  doc.sheets[0].rows[2][4] == L"PLPLCC" && doc.sheets[0].rows[2][5] == L"Lamp\u0119 zapala si\u0119 o zmierzchu." &&
                  doc.sheets[0].rows[3][1] == L"00:00:05.000" && doc.sheets[0].rows[3][2] == L"00:00:08.200" &&
                  doc.sheets[0].rows[3][5] == L"Ships pass / far below.",
                  L"Stage15.Docs.Sami_TwoLanguagesAndClearedBlocks", describe(doc));
        tc.Record(shape && doc.formatTitle == L"SAMI Captions (.smi)" && DocProperty(doc, L"Title") == L"Lighthouse Keeper" &&
                  DocProperty(doc, L"Cues") == L"3" && DocProperty(doc, L"Running time") == L"00:00:08.200" &&
                  DocHasText(doc, L"PLPLCC"),
                  L"Stage15.Docs.Sami_TitleAndSummary", describe(doc));

        ParsedOfficeDocument samiExt;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(writeText(L"keeper.sami", smi), samiExt) && samiExt.sheets.size() == 2,
                  L"Stage15.Docs.Sami_SamiExtensionOpensTheSame");

        assertRejected(L"Stage15.Docs.Sami_RejectHtmlWithoutSamiRoot",
                       writeText(L"page.smi", "<HTML><BODY><SYNC Start=100><P>Not SAMI</BODY></HTML>\n"));
        assertRejected(L"Stage15.Docs.Sami_RejectNoSyncBlocks",
                       writeText(L"nosync.smi", "<SAMI><HEAD><TITLE>Nothing</TITLE></HEAD><BODY></BODY></SAMI>\n"));
    }

    // 5. Monkey's Audio: 3.99 (descriptor + header) and 3.97 (single header)
    {
        ParsedOfficeDocument doc;
        const bool ok = SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"track.ape", BuildApe399(2000)), doc);
        tc.Record(ok && doc.valid && doc.sheets.size() == 2 &&
                  DocProperty(doc, L"File Format Version") == L"3.99 (descriptor + header)" &&
                  DocProperty(doc, L"Compression Level") == L"Normal (2000)" &&
                  DocProperty(doc, L"Sample Rate") == L"44100 Hz" && DocProperty(doc, L"Channels") == L"2" &&
                  DocProperty(doc, L"Bits per Sample") == L"16" &&
                  DocProperty(doc, L"Samples per Channel") == L"641664" && // 2 * 294912 + 51840
                  DocProperty(doc, L"Duration") == L"00:14" &&
                  DocProperty(doc, L"MD5 of the File").find(L"10") != std::wstring::npos &&
                  DocProperty(doc, L"Title") == L"Glacier Meltwater" && DocProperty(doc, L"Artist") == L"Explorer2 Ensemble",
                  L"Stage15.Docs.MonkeysAudio_DescriptorHeaderAndApeTag", describe(doc));

        Bytes old;
        AppendStr(old, "MAC ");
        AppendU16LE(old, 3970);
        AppendU16LE(old, 3000);  // compression level
        AppendU16LE(old, 0);     // format flags: 16-bit
        AppendU16LE(old, 2);
        AppendU32LE(old, 48000);
        AppendU32LE(old, 44);    // WAV header bytes
        AppendU32LE(old, 0);
        AppendU32LE(old, 2);     // frames
        AppendU32LE(old, 1000);  // blocks of the last frame
        old.resize(old.size() + 64, 0x11u);
        ParsedOfficeDocument oldDoc;
        const bool okOld = SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"old.ape", old), oldDoc);
        tc.Record(okOld && DocProperty(oldDoc, L"File Format Version") == L"3.97 (single header)" &&
                  DocProperty(oldDoc, L"Compression Level") == L"High (3000)" &&
                  DocProperty(oldDoc, L"Sample Rate") == L"48000 Hz" &&
                  DocProperty(oldDoc, L"Samples per Channel") == L"295912", // 294912 + 1000
                  L"Stage15.Docs.MonkeysAudio_OldSingleHeader", describe(oldDoc));

        Bytes badMagic = BuildApe399(2000);
        badMagic[3] = '!';
        assertRejected(L"Stage15.Docs.MonkeysAudio_RejectBadMagic", writeBytes(L"magic.ape", badMagic));
        assertRejected(L"Stage15.Docs.MonkeysAudio_RejectImpossibleLevel", writeBytes(L"level.ape", BuildApe399(1234)));
    }

    // 6. DSD Stream File
    {
        ParsedOfficeDocument doc;
        const bool ok = SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"track.dsf", BuildDsf(1, true)), doc);
        tc.Record(ok && doc.valid && doc.sheets.size() == 2 &&
                  DocProperty(doc, L"Sampling") == L"DSD64, 2822400 Hz, 1 bit" &&
                  DocProperty(doc, L"Channels").find(L"Stereo") != std::wstring::npos &&
                  DocProperty(doc, L"Samples per Channel") == L"32768" &&
                  DocProperty(doc, L"Duration") == L"00:00.012" && // 32768 / 2822400 s
                  DocProperty(doc, L"Block Size per Channel") == L"4096 bytes" &&
                  DocProperty(doc, L"File Size in the Header").empty() &&
                  DocHasText(doc, L"Tide Pools") && DocHasText(doc, L"Explorer2 Ensemble"),
                  L"Stage15.Docs.DsdStreamDsf_ChunksAndId3Tag", describe(doc));

        assertRejected(L"Stage15.Docs.DsdStreamDsf_RejectMissingFmtChunk", writeBytes(L"nofmt.dsf", BuildDsf(1, false)));
        assertRejected(L"Stage15.Docs.DsdStreamDsf_RejectSixteenBitSamples", writeBytes(L"pcm.dsf", BuildDsf(16, true)));
    }

    // 7. True Audio
    {
        ParsedOfficeDocument doc;
        const bool ok = SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"field.tta", BuildTta("TTA1", true)), doc);
        tc.Record(ok && doc.valid && doc.sheets.size() == 2 &&
                  DocProperty(doc, L"Sample Rate") == L"48000 Hz" && DocProperty(doc, L"Bits per Sample") == L"16" &&
                  DocProperty(doc, L"Samples per Channel") == L"120000" &&
                  DocProperty(doc, L"Frames") == L"3 (50155 samples each)" && // 256 * 48000 / 245
                  DocProperty(doc, L"Seek Table") == L"16 bytes" &&
                  DocProperty(doc, L"Header CRC-32") == L"Correct" &&
                  DocProperty(doc, L"Duration") == L"00:02" &&
                  DocProperty(doc, L"Title") == L"Shoreline" && DocProperty(doc, L"Genre") == L"Field Recording",
                  L"Stage15.Docs.TrueAudio_HeaderCrcFramesAndApeTag", describe(doc));

        // An ID3v2 tag in front, and a header whose CRC does not match: still read, and said so
        Bytes tagged = BuildId3v2Tag({ { "TIT2", "Front Tag Title" } });
        const Bytes body = BuildTta("TTA1", false);
        tagged.insert(tagged.end(), body.begin(), body.end());
        ParsedOfficeDocument taggedDoc;
        const bool okTagged = SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"tagged.tta", tagged), taggedDoc);
        tc.Record(okTagged && DocProperty(taggedDoc, L"Header CRC-32") == L"Does not match the header" &&
                  DocHasText(taggedDoc, L"Front Tag Title") && !DocProperty(taggedDoc, L"ID3v2 Tag").empty(),
                  L"Stage15.Docs.TrueAudio_Id3InFrontAndCrcMismatchReported", describe(taggedDoc));

        assertRejected(L"Stage15.Docs.TrueAudio_RejectTta2Magic", writeBytes(L"tta2.tta", BuildTta("TTA2", true)));
        Bytes noChannels = BuildTta("TTA1", true);
        noChannels[6] = 0; noChannels[7] = 0;
        assertRejected(L"Stage15.Docs.TrueAudio_RejectZeroChannels", writeBytes(L"nochan.tta", noChannels));
    }

    // 8. AMR narrow-band and wide-band
    {
        ParsedOfficeDocument doc;
        const bool ok = SpreadsheetDocViewer::InspectOfficeFile(
            writeBytes(L"memo.amr", BuildAmr(false, { { 7, 60 }, { 4, 30 }, { 8, 4 }, { 15, 6 } })), doc);
        const bool shape = ok && doc.valid && doc.sheets.size() == 2 && doc.sheets[1].rows.size() == 5;
        tc.Record(shape && doc.formatTitle == L"AMR Speech Audio (.amr)" &&
                  DocProperty(doc, L"Sample Rate") == L"8000 Hz" &&
                  DocProperty(doc, L"Frames") == L"100 (20 ms each)" && DocProperty(doc, L"Duration") == L"00:02" &&
                  // (60 * 32 + 30 * 20 + 4 * 6 + 6) bytes in 2 s
                  DocProperty(doc, L"Average Bit Rate") == L"10.20 kbit/s",
                  L"Stage15.Docs.Amr_FramesDurationAndBitRate", describe(doc));
        tc.Record(shape && doc.sheets[1].rows[1][1] == L"7.40 kbit/s" && doc.sheets[1].rows[1][2] == L"30" &&
                  doc.sheets[1].rows[2][1] == L"12.2 kbit/s" && doc.sheets[1].rows[2][2] == L"60" && doc.sheets[1].rows[2][3] == L"60.0 %" &&
                  doc.sheets[1].rows[3][1] == L"Comfort noise (SID)" && doc.sheets[1].rows[4][1] == L"No data",
                  L"Stage15.Docs.Amr_ModeTable", describe(doc));

        ParsedOfficeDocument wide;
        const bool okWide = SpreadsheetDocViewer::InspectOfficeFile(
            writeBytes(L"call.awb", BuildAmr(true, { { 8, 50 }, { 9, 5 } })), wide);
        tc.Record(okWide && wide.formatTitle == L"AMR-WB Speech Audio (.awb)" && DocProperty(wide, L"Sample Rate") == L"16000 Hz" &&
                  DocProperty(wide, L"Frames") == L"55 (20 ms each)" && DocHasText(wide, L"23.85 kbit/s") &&
                  DocHasText(wide, L"Comfort noise (SID)"),
                  L"Stage15.Docs.AmrWb_WidebandModes", describe(wide));

        // a frame cut short at the end of the file is left out, the frames before it are kept
        Bytes cut = BuildAmr(false, { { 7, 10 } });
        cut.resize(cut.size() - 5);
        ParsedOfficeDocument cutDoc;
        const bool okCut = SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"cut.amr", cut), cutDoc);
        tc.Record(okCut && DocProperty(cutDoc, L"Frames") == L"9 (20 ms each)" && DocProperty(cutDoc, L"Bytes after the last frame") == L"27",
                  L"Stage15.Docs.Amr_TruncatedLastFrameLeftOut", describe(cutDoc));

        assertRejected(L"Stage15.Docs.Amr_RejectMagicWithoutFrames", writeText(L"empty.amr", "#!AMR\n"));
        assertRejected(L"Stage15.Docs.Amr_RejectOtherMagic", writeText(L"other.amr", "#!AMX\n<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<"));
    }

    // 9. The samples of testdata open as well (made by tools/generate_samples_captions_audio.py)
    {
        struct Sample { const wchar_t* path; const wchar_t* expect; };
        const Sample samples[] = {
            { L"docs\\karaoke_lyrics.lrc",        L"Green fire above the snow" },
            { L"docs\\video_captions.sbv",        L"Welcome to the channel." },
            { L"docs\\broadcast_captions.ttml",   L"Nets come up full." },
            { L"docs\\player_captions.dfxp",      L"DFXP Timed Text" },
            { L"docs\\bilingual_captions.smi",    L"Lighthouse Keeper" },
            { L"audio\\lossless_album_track.ape", L"Glacier Meltwater" },
            { L"audio\\sacd_stereo_dsd64.dsf",    L"DSD64" },
            { L"audio\\field_recording.tta",      L"Field Recording" },
            { L"audio\\voice_memo.amr",           L"12.2 kbit/s" },
            { L"audio\\wideband_call.awb",        L"23.85 kbit/s" },
        };
        const std::wstring dataDir = TestDataDir();
        for (const Sample& s : samples) {
            const std::wstring path = dataDir + L"\\" + s.path;
            if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) continue; // run without the testdata folder
            ParsedOfficeDocument doc;
            const bool ok = SpreadsheetDocViewer::InspectOfficeFile(path, doc);
            tc.Record(ok && doc.valid && DocHasText(doc, s.expect),
                      (std::wstring(L"Stage15.Docs.CaptionsAudio_Sample_") + (std::wcsrchr(s.path, L'\\') + 1)).c_str(), describe(doc));
        }
    }

    for (const auto& f : createdFiles) DeleteFileW(f.c_str());
    RemoveDirectoryW(workDir.c_str());

    tc.Record(ReaderGuard::StoppedCount() == guardBefore, L"Stage15.Docs.CaptionsAudio_ZeroReaderFaults");

    RunFormatTestsDocsOfficeLegacy(tc);
}

} // namespace Explorer2::SelfTestSuite
