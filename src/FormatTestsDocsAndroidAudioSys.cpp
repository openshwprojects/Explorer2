// FormatTestsDocsAndroidAudioSys.cpp — Stage 15 self-tests for Android AXML (.axml), Android ARSC (.arsc),
// Apple System Log (.asl), systemd Journal (.journal), PuTTY Key (.ppk), MaxMind GeoIP (.mmdb),
// RRDtool Database (.rrd), Sound Blaster VOC (.voc), Sun/NeXT AU (.au), and Sony Wave64 (.w64).
#include "SelfTestCommon.h"
#include "TestBytes.h"
#include "SpreadsheetDocViewer.h"
#include "PathUtils.h"
#include "ReaderGuard.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace Explorer2::SelfTestSuite {

namespace {

bool DocContains(const ParsedOfficeDocument& doc, std::wstring_view needle) {
    if (doc.formatTitle.find(needle) != std::wstring::npos) return true;
    for (const auto& s : doc.sheets) {
        for (const auto& r : s.rows) {
            for (const auto& c : r) {
                if (c.find(needle) != std::wstring::npos) return true;
            }
        }
    }
    return false;
}

std::vector<uint8_t> BuildUtf8ResStringPool(const std::vector<std::string>& strs) {
    using namespace TestBytes;
    const uint32_t cnt = static_cast<uint32_t>(strs.size());
    std::vector<uint32_t> offs;
    std::vector<uint8_t> dataBlob;
    for (const auto& s : strs) {
        offs.push_back(static_cast<uint32_t>(dataBlob.size()));
        dataBlob.push_back(static_cast<uint8_t>(s.size()));
        dataBlob.push_back(static_cast<uint8_t>(s.size()));
        AppendStr(dataBlob, s);
        dataBlob.push_back(0u);
    }
    while ((dataBlob.size() & 3u) != 0u) dataBlob.push_back(0u);

    const uint32_t stringsOff = 28u + cnt * 4u;
    const uint32_t totSz      = stringsOff + static_cast<uint32_t>(dataBlob.size());
    std::vector<uint8_t> chunk;
    AppendU16LE(chunk, 0x0001u);
    AppendU16LE(chunk, 28u);
    AppendU32LE(chunk, totSz);
    AppendU32LE(chunk, cnt);
    AppendU32LE(chunk, 0u);          // styleCount
    AppendU32LE(chunk, 1u << 8);     // UTF8_FLAG
    AppendU32LE(chunk, stringsOff);
    AppendU32LE(chunk, 0u);          // stylesOff
    for (uint32_t o : offs) AppendU32LE(chunk, o);
    chunk.insert(chunk.end(), dataBlob.begin(), dataBlob.end());
    return chunk;
}

} // namespace

void RunFormatTestsDocsAndroidAudioSys(TestCounter& tc) {
    using namespace TestBytes;
    const std::wstring workDir = ScratchTestDir() + L"\\fmt_docs_android_audio";
    CreateDirectoryW(workDir.c_str(), nullptr);
    std::vector<std::wstring> createdFiles;

    auto writeBytes = [&](const wchar_t* name, const std::vector<uint8_t>& b) -> std::wstring {
        std::wstring p = workDir + L"\\" + name;
        PathUtils::WriteFileBytes(p, b.data(), b.size());
        createdFiles.push_back(p);
        return p;
    };
    auto writeText = [&](const wchar_t* name, std::string_view sv) -> std::wstring {
        std::wstring p = workDir + L"\\" + name;
        PathUtils::WriteFileBytes(p, sv.data(), sv.size());
        createdFiles.push_back(p);
        return p;
    };

    const uint64_t guardBefore = ReaderGuard::StoppedCount();

    // 31. Android Compiled Binary XML (.axml)
    {
        const auto pool = BuildUtf8ResStringPool({ "manifest", "package", "com.example.explorer2" });
        // RES_XML_START_ELEMENT_TYPE (0x0102): 36B header + 1 * 20B attribute = 56 bytes
        std::vector<uint8_t> startElem(56u, 0u);
        PutU16LE(startElem.data() + 0, 0x0102u);
        PutU16LE(startElem.data() + 2, 16u);
        PutU32LE(startElem.data() + 4, 56u);
        PutU32LE(startElem.data() + 8, 2u);            // lineNo = 2
        PutU32LE(startElem.data() + 12, 0xFFFFFFFFu);
        PutU32LE(startElem.data() + 16, 0xFFFFFFFFu);  // ns
        PutU32LE(startElem.data() + 20, 0u);           // nameIdx = 0 ("manifest")
        PutU16LE(startElem.data() + 24, 20u);          // attrStart = 20 (-> +36)
        PutU16LE(startElem.data() + 26, 20u);          // attrSize = 20
        PutU16LE(startElem.data() + 28, 1u);           // attrCnt = 1
        // Attribute 0 @ +36: [ns:4][name=1("package"):4][rawStr=2:4][sz=8:2][0:1][type=0x03:1][data=2:4]
        PutU32LE(startElem.data() + 36, 0xFFFFFFFFu);
        PutU32LE(startElem.data() + 40, 1u);
        PutU32LE(startElem.data() + 44, 2u);
        PutU16LE(startElem.data() + 48, 8u);
        startElem[51] = 0x03u;
        PutU32LE(startElem.data() + 52, 2u);

        const uint32_t totSz = static_cast<uint32_t>(8u + pool.size() + startElem.size());
        std::vector<uint8_t> axml;
        AppendU16LE(axml, 0x0003u);
        AppendU16LE(axml, 8u);
        AppendU32LE(axml, totSz);
        axml.insert(axml.end(), pool.begin(), pool.end());
        axml.insert(axml.end(), startElem.begin(), startElem.end());

        ParsedOfficeDocument doc;
        tc.Record(SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".axml") &&
                  SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"AndroidManifest.axml", axml), doc) &&
                  doc.valid && DocContains(doc, L"manifest") && DocContains(doc, L"com.example.explorer2"),
                  L"Stage15.Docs.AndroidAxml_ValidManifestElement");

        auto bad = axml;
        PutU32LE(bad.data() + 4, 99999u); // rootTotSz > file size
        ParsedOfficeDocument badDoc;
        tc.Record(!SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"bad.axml", bad), badDoc),
                  L"Stage15.Docs.AndroidAxml_RejectTruncatedRootChunk");
    }

    // 32. Android Compiled Resource Table (.arsc)
    {
        const auto globalPool = BuildUtf8ResStringPool({ "Hello Explorer2" });
        const auto typePool   = BuildUtf8ResStringPool({ "string" });
        const auto keyPool    = BuildUtf8ResStringPool({ "app_name" });

        // RES_TABLE_TYPE_TYPE (0x0201):
        //   shdrSz = 56 (20B + 36B ResTable_config), entryCnt = 1, entStart = 60 (56 + 4B offset table)
        //   entry 0 @ +60: ResTable_entry(8B: sz=8, flags=0, keyIdx=0) + Res_value(8B: sz=8, 0, type=0x03, data=0) -> ssz = 76
        std::vector<uint8_t> typeChunk(76u, 0u);
        PutU16LE(typeChunk.data() + 0, 0x0201u);
        PutU16LE(typeChunk.data() + 2, 56u);
        PutU32LE(typeChunk.data() + 4, 76u);
        typeChunk[8] = 1u; // typeId = 1 ("string")
        PutU32LE(typeChunk.data() + 12, 1u);  // entryCnt = 1
        PutU32LE(typeChunk.data() + 16, 60u); // entStart = 60
        PutU32LE(typeChunk.data() + 56, 0u);  // entry[0] relOffset = 0
        PutU16LE(typeChunk.data() + 60, 8u);  // eSz = 8
        PutU16LE(typeChunk.data() + 62, 0u);  // eFlags = 0
        PutU32LE(typeChunk.data() + 64, 0u);  // keyIdx = 0 ("app_name")
        PutU16LE(typeChunk.data() + 68, 8u);  // Res_value size
        typeChunk[71] = 0x03u;                // TYPE_STRING
        PutU32LE(typeChunk.data() + 72, 0u);  // globalPool[0] = "Hello Explorer2"

        // Package header = 288 bytes, followed by typePool, keyPool, typeChunk
        const uint32_t typeStrOff = 288u;
        const uint32_t keyStrOff  = typeStrOff + static_cast<uint32_t>(typePool.size());
        const uint32_t pkgSize    = keyStrOff + static_cast<uint32_t>(keyPool.size() + typeChunk.size());
        std::vector<uint8_t> pkg(288u, 0u);
        PutU16LE(pkg.data() + 0, 0x0200u);
        PutU16LE(pkg.data() + 2, 288u);
        PutU32LE(pkg.data() + 4, pkgSize);
        PutU32LE(pkg.data() + 8, 0x7Fu); // pkgId = 0x7F
        const char* pnm = "com.app";
        for (size_t i = 0; pnm[i]; ++i) PutU16LE(pkg.data() + 12u + i * 2u, static_cast<uint8_t>(pnm[i]));
        PutU32LE(pkg.data() + 268, typeStrOff);
        PutU32LE(pkg.data() + 276, keyStrOff);
        pkg.insert(pkg.end(), typePool.begin(), typePool.end());
        pkg.insert(pkg.end(), keyPool.begin(), keyPool.end());
        pkg.insert(pkg.end(), typeChunk.begin(), typeChunk.end());
        // Note: subPos starts at cHdrSz (288), skipping non-0x0201 chunks (typePool & keyPool are 0x0001) until typeChunk (0x0201)!

        const uint32_t rootSz = static_cast<uint32_t>(12u + globalPool.size() + pkg.size());
        std::vector<uint8_t> arsc;
        AppendU16LE(arsc, 0x0002u);
        AppendU16LE(arsc, 12u);
        AppendU32LE(arsc, rootSz);
        AppendU32LE(arsc, 1u); // pkgCount = 1
        arsc.insert(arsc.end(), globalPool.begin(), globalPool.end());
        arsc.insert(arsc.end(), pkg.begin(), pkg.end());

        ParsedOfficeDocument doc;
        tc.Record(SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".arsc") &&
                  SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"resources.arsc", arsc), doc) &&
                  doc.valid && DocContains(doc, L"0x7F010000") && DocContains(doc, L"app_name") &&
                  DocContains(doc, L"Hello Explorer2"),
                  L"Stage15.Docs.AndroidArsc_ResolvePackageTypeKeyAndString");

        auto bad = arsc;
        PutU32LE(bad.data() + 8, 0u); // pkgCount == 0 invalid
        ParsedOfficeDocument badDoc;
        tc.Record(!SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"bad.arsc", bad), badDoc),
                  L"Stage15.Docs.AndroidArsc_RejectZeroPackages");
    }

    // 33. Apple System Log (.asl)
    {
        // Header (80 bytes), then one message record laid out as asl_file.c writes it: 122 fixed bytes plus one
        // key / value pair (2 x 8 bytes), then a string record holding the message
        std::vector<uint8_t> asl(80u + 138u, 0u);
        std::memcpy(asl.data(), "ASL DB\0\0\0\0\0\0", 12);
        PutU32BE(asl.data() + 12, 2u);     // version = 2
        PutU64BE(asl.data() + 16, 80ULL);  // firstOff = 80
        PutU64BE(asl.data() + 24, 1700000000ULL);
        uint8_t* rec = asl.data() + 80u;
        PutU16BE(rec + 0, 0u);
        PutU32BE(rec + 2, 138u - 6u);  // length of what follows the length field
        PutU64BE(rec + 14, 42ULL);
        PutU64BE(rec + 22, 1700000100ULL);
        PutU16BE(rec + 34, 4u);   // WARNING
        PutU32BE(rec + 38, 501u); // PID 501
        PutU32BE(rec + 42, 77u);  // UID 77
        PutU32BE(rec + 62, 2u);   // two key / value strings
        // Inline string: top byte 0x80 | length, then the characters
        auto inl = [](const char* sz) {
            uint64_t v = (1ULL << 63) | (static_cast<uint64_t>(std::strlen(sz)) << 56);
            for (size_t i = 0; sz[i] && i < 7; ++i) v |= static_cast<uint64_t>(static_cast<uint8_t>(sz[i])) << (8u * (6u - i));
            return v;
        };
        PutU64BE(rec + 66, inl("mbp"));     // host
        PutU64BE(rec + 74, inl("sshd"));    // sender
        PutU64BE(rec + 82, inl("auth"));    // facility
        PutU64BE(rec + 90, 80ULL + 138ULL); // message: the string record after this record
        PutU64BE(rec + 114, inl("Sess"));
        PutU64BE(rec + 122, inl("x42"));
        const char* msgText = "Accepted publickey for admin";
        AppendU16BE(asl, 1u);
        AppendU32BE(asl, static_cast<uint32_t>(std::strlen(msgText) + 1));
        AppendBytes(asl, msgText, std::strlen(msgText) + 1);

        ParsedOfficeDocument doc;
        tc.Record(SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".asl") &&
                  SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"system.asl", asl), doc) &&
                  doc.valid && DocContains(doc, L"sshd [501]") && DocContains(doc, L"WARNING") && DocContains(doc, L"mbp") &&
                  DocContains(doc, L"auth") && DocContains(doc, L"Accepted publickey for admin") && DocContains(doc, L"Sess=x42"),
                  L"Stage15.Docs.AppleAsl_InlineStringAndEventRecord");

        auto bad = asl;
        PutU32BE(bad.data() + 12, 99u); // unsupported ASL version
        ParsedOfficeDocument badDoc;
        tc.Record(!SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"bad.asl", bad), badDoc),
                  L"Stage15.Docs.AppleAsl_RejectBadVersion");
    }

    // 34. Linux systemd Binary Journal (.journal)
    {
        // Header (240 bytes) + OBJECT_DATA @ 240 (80 bytes: 64B hdr + "MESSAGE=Boot OK!") + OBJECT_ENTRY @ 320 (80 bytes: 64B hdr + 1*16B item)
        std::vector<uint8_t> jnl(400u, 0u);
        std::memcpy(jnl.data(), "LPKSHHRH", 8);
        jnl[16] = 1u; // ONLINE
        PutU64LE(jnl.data() + 88,  240ULL); // headerSize
        PutU64LE(jnl.data() + 96,  160ULL); // arenaSize
        PutU64LE(jnl.data() + 144, 2ULL);   // nObjects
        PutU64LE(jnl.data() + 152, 1ULL);   // nEntries
        // OBJECT_DATA (type=1) @ +240
        jnl[240] = 1u;
        PutU64LE(jnl.data() + 248, 80ULL);
        std::memcpy(jnl.data() + 240 + 64, "MESSAGE=Boot OK!", 16);
        // OBJECT_ENTRY (type=3) @ +320
        jnl[320] = 3u;
        PutU64LE(jnl.data() + 328, 80ULL);
        PutU64LE(jnl.data() + 336, 7ULL);              // seqnum = 7
        PutU64LE(jnl.data() + 344, 1700000000000000ULL);
        PutU64LE(jnl.data() + 384, 240ULL);            // item[0].object_offset -> 240

        ParsedOfficeDocument doc;
        tc.Record(SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".journal") &&
                  SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"system.journal", jnl), doc) &&
                  doc.valid && DocContains(doc, L"Boot OK!"),
                  L"Stage15.Docs.SystemdJournal_EntryAndDataObjects");

        auto bad = jnl;
        PutU64LE(bad.data() + 88, 243ULL); // unaligned headerSize
        ParsedOfficeDocument badDoc;
        tc.Record(!SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"bad.journal", bad), badDoc),
                  L"Stage15.Docs.SystemdJournal_RejectUnalignedHeader");

        // Compact journal (systemd 252+): DATA payloads at +72, 4-byte entry items, one DATA object LZ4-compressed
        // (le64 size, then a raw LZ4 block: here one literal run of 21 bytes, token 0xF0 + 6)
        std::vector<uint8_t> jc(512u, 0u);
        std::memcpy(jc.data(), "LPKSHHRH", 8);
        PutU32LE(jc.data() + 12, 16u | 2u); // HEADER_INCOMPATIBLE_COMPACT | COMPRESSED_LZ4
        jc[16] = 1u;
        PutU64LE(jc.data() + 88, 240ULL);
        PutU64LE(jc.data() + 96, 264ULL);
        PutU64LE(jc.data() + 144, 3ULL);
        PutU64LE(jc.data() + 152, 1ULL);
        jc[240] = 1u;
        PutU64LE(jc.data() + 248, 82ULL);
        std::memcpy(jc.data() + 240 + 72, "_COMM=sshd", 10);
        jc[328] = 1u;
        jc[329] = 2u; // OBJECT_COMPRESSED_LZ4
        PutU64LE(jc.data() + 336, 103ULL);
        PutU64LE(jc.data() + 328 + 72, 21ULL);
        jc[328 + 80] = 0xF0u;
        jc[328 + 81] = 6u;
        std::memcpy(jc.data() + 328 + 82, "MESSAGE=Packed by LZ4", 21);
        jc[432] = 3u;
        PutU64LE(jc.data() + 440, 72ULL);
        PutU64LE(jc.data() + 448, 9ULL);
        PutU64LE(jc.data() + 456, 1700000000000000ULL);
        PutU32LE(jc.data() + 432 + 64, 240u);
        PutU32LE(jc.data() + 432 + 68, 328u);
        ParsedOfficeDocument docC;
        tc.Record(SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"compact.journal", jc), docC) &&
                  docC.valid && DocContains(docC, L"Packed by LZ4") && DocContains(docC, L"sshd"),
                  L"Stage15.Docs.SystemdJournal_CompactLayoutAndLz4Data");
    }

    // 35. PuTTY Private Key v3 (.ppk)
    {
        // Base64 of [0,0,0,11,"ssh-ed25519", 0,0,0,4,"TEST"] = "\x00\x00\x00\x0bssh-ed25519\x00\x00\x00\x04TEST"
        // Exact 23 bytes -> "AAAAC3NzaC1lZDI1NTE5AAAABFRFU1Q="
        const char* ppk =
            "PuTTY-User-Key-File-3: ssh-ed25519\n"
            "Encryption: aes256-cbc\n"
            "Comment: build-server-key\n"
            "Public-Lines: 1\n"
            "AAAAC3NzaC1lZDI1NTE5AAAABFRFU1Q=\n"
            "Key-Derivation: Argon2id\n"
            "Argon2-Memory: 8192\n"
            "Argon2-Passes: 13\n"
            "Argon2-Parallelism: 1\n"
            "Argon2-Salt: 0123456789abcdef\n"
            "Private-Lines: 1\n"
            "AAAA\n"
            "Private-MAC: deadbeef\n";

        ParsedOfficeDocument doc;
        tc.Record(SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".ppk") &&
                  SpreadsheetDocViewer::InspectOfficeFile(writeText(L"id_ed25519.ppk", ppk), doc) &&
                  doc.valid && DocContains(doc, L"Ed25519") && DocContains(doc, L"Argon2id") &&
                  DocContains(doc, L"build-server-key"),
                  L"Stage15.Docs.PuTTYPpk_V3Ed25519Argon2Audit");

        ParsedOfficeDocument badDoc;
        tc.Record(!SpreadsheetDocViewer::InspectOfficeFile(
                      writeText(L"bad.ppk", "PuTTY-User-Key-File-3: ssh-ed25519\nEncryption: none\nPublic-Lines: 5\nAAA=\n"), badDoc),
                  L"Stage15.Docs.PuTTYPpk_RejectTruncatedPublicLines");
    }

    // 36. MaxMind GeoIP2 Binary Database (.mmdb)
    {
        // Minimal 1-node 24-bit tree (6 bytes: left=1, right=1 -> empty leaves) + 16B separator + "\xAB\xCD\xEFMaxMind.com" + Map(3)
        std::vector<uint8_t> mmdb = { 0x00u, 0x00u, 0x10u, 0x00u, 0x00u, 0x01u };
        mmdb.insert(mmdb.end(), 16u, 0u);
        const uint8_t marker[14] = { 0xABu, 0xCDu, 0xEFu, 'M','a','x','M','i','n','d','.','c','o','m' };
        mmdb.insert(mmdb.end(), marker, marker + 14);
        // MMDB Map with 3 entries: ctrl = (7 << 5) | 3 = 0xE3 (wait: Map is extended type! Type 7 in ctrl(5..7) is Map! Let's check: (7<<5)|3 = 0xE3!)
        auto pushMmdbStr = [&](std::string_view s) {
            mmdb.push_back(static_cast<uint8_t>((2u << 5) | s.size())); // type 2 = UTF-8 string (len < 29)
            AppendStr(mmdb, s);
        };
        auto pushMmdbU16 = [&](uint8_t v) {
            mmdb.push_back(static_cast<uint8_t>((5u << 5) | 1u)); // type 5 = uint16, 1 byte
            mmdb.push_back(v);
        };
        mmdb.push_back(static_cast<uint8_t>((7u << 5) | 3u)); // Map of 3 k/v pairs
        pushMmdbStr("database_type"); pushMmdbStr("GeoLite2-Country");
        pushMmdbStr("node_count");    pushMmdbU16(1u);
        pushMmdbStr("record_size");   pushMmdbU16(24u);

        ParsedOfficeDocument doc;
        tc.Record(SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".mmdb") &&
                  SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"GeoLite2.mmdb", mmdb), doc) &&
                  doc.valid && DocContains(doc, L"GeoLite2-Country"),
                  L"Stage15.Docs.MaxMindMmdb_ValidTreeAndMetadataMap");

        auto bad = mmdb;
        bad.back() = 0u; // record_size == 0 -> invalid!
        ParsedOfficeDocument badDoc;
        tc.Record(!SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"bad.mmdb", bad), badDoc),
                  L"Stage15.Docs.MaxMindMmdb_RejectZeroRecordSize");
    }

    // 37. RRDtool Round Robin Database (.rrd)
    {
        // 64-bit LE RRD v0003:
        //   0..3: "RRD\0", 4..8: "0003\0", 16..23: float_cookie 0x5B2F2B5454DF432B
        //   24..31: ds_cnt=1, 32..39: rra_cnt=1, 40..47: pdp_step=300, 48..127: par[10] (statHdrEnd = 128)
        //   128..247: ds_def[0] (120B: "eth0_rx", "COUNTER", hb=600 @ +40)
        //   248..363: rra_def[0] (120B: "AVERAGE", pad4, rows=288 @ +24, pdpPer=1 @ +32, xff=0.5 @ +40)
        std::vector<uint8_t> rrd(368u, 0u);
        std::memcpy(rrd.data() + 0, "RRD\0", 4);
        std::memcpy(rrd.data() + 4, "0003\0", 5);
        PutU64LE(rrd.data() + 16, 0x5B2F2B5454DF432BULL);
        PutU64LE(rrd.data() + 24, 1ULL);
        PutU64LE(rrd.data() + 32, 1ULL);
        PutU64LE(rrd.data() + 40, 300ULL);
        std::memcpy(rrd.data() + 128, "eth0_rx", 7);
        std::memcpy(rrd.data() + 148, "COUNTER", 7);
        PutU64LE(rrd.data() + 128 + 40, 600ULL);
        std::memcpy(rrd.data() + 248, "AVERAGE", 7);
        PutU64LE(rrd.data() + 248 + 24, 288ULL);
        PutU64LE(rrd.data() + 248 + 32, 1ULL);
        PutF64LE(rrd.data() + 248 + 40, 0.5);

        ParsedOfficeDocument doc;
        tc.Record(SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".rrd") &&
                  SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"net.rrd", rrd), doc) &&
                  doc.valid && DocContains(doc, L"eth0_rx") && DocContains(doc, L"COUNTER") && DocContains(doc, L"AVERAGE"),
                  L"Stage15.Docs.RrdTool_Valid64BitDsAndRra");

        auto bad = rrd;
        PutU64LE(bad.data() + 16, 0x1122334455667788ULL); // invalid IEEE float cookie
        ParsedOfficeDocument badDoc;
        tc.Record(!SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"bad.rrd", bad), badDoc),
                  L"Stage15.Docs.RrdTool_RejectBadFloatCookie");
    }

    // 38. Sound Blaster Creative Voice (.voc)
    {
        std::vector<uint8_t> voc(26u, 0u);
        std::memcpy(voc.data(), "Creative Voice File\x1A", 20);
        PutU16LE(voc.data() + 20, 26u);
        const uint16_t ver = 0x010Au;
        const uint16_t chk = static_cast<uint16_t>((~uint32_t(ver) + 0x1234u) & 0xFFFFu);
        PutU16LE(voc.data() + 22, ver);
        PutU16LE(voc.data() + 24, chk);
        // Block 1 (Sound Data): size = 6 (freqDiv=165 -> ~10989 Hz, codec=0 8-bit PCM + 4 samples), then Block 0 terminator
        voc.insert(voc.end(), { 1u, 6u, 0u, 0u, 165u, 0u, 128u, 140u, 128u, 116u, 0u });

        ParsedOfficeDocument doc;
        tc.Record(SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".voc") &&
                  SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"laser.voc", voc), doc) &&
                  doc.valid && DocContains(doc, L"8-bit Unsigned PCM"),
                  L"Stage15.Docs.CreativeVoc_ValidHeaderChecksumAndSoundBlock");

        auto bad = voc;
        PutU16LE(bad.data() + 24, 0x0000u); // broken VOC (~ver + 0x1234) checksum
        ParsedOfficeDocument badDoc;
        tc.Record(!SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"bad.voc", bad), badDoc),
                  L"Stage15.Docs.CreativeVoc_RejectBrokenChecksum");
    }

    // 39. Sun / NeXT Audio (.au)
    {
        std::vector<uint8_t> au;
        AppendStr(au, ".snd");
        AppendU32BE(au, 32u);    // dataOff = 32 (8B annotation)
        AppendU32BE(au, 16u);    // dataSize = 16
        AppendU32BE(au, 3u);     // 16-bit Big-Endian PCM
        AppendU32BE(au, 44100u); // sample rate
        AppendU32BE(au, 2u);     // stereo
        AppendStr(au, "SPARC!\0\0");
        au.insert(au.end(), 16u, 0u);

        ParsedOfficeDocument doc;
        tc.Record(SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".au") &&
                  SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"chime.au", au), doc) &&
                  doc.valid && DocContains(doc, L"44100 Hz") && DocContains(doc, L"SPARC!"),
                  L"Stage15.Docs.SunNeXtAu_ValidStereoPcmAndAnnotation");

        auto bad = au;
        PutU32BE(bad.data() + 12, 999u); // unknown encoding
        ParsedOfficeDocument badDoc;
        tc.Record(!SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"bad.au", bad), badDoc),
                  L"Stage15.Docs.SunNeXtAu_RejectInvalidEncoding");
    }

    // 40. Sony Wave64 (.w64)
    {
        static const uint8_t kRiffG[16] = { 'r','i','f','f', 0x2Eu,0x91u,0xCFu,0x11u, 0xA5u,0xD6u,0x28u,0xDBu,0x04u,0xC1u,0x00u,0x00u };
        static const uint8_t kWaveG[16] = { 'w','a','v','e', 0xF3u,0xACu,0xD3u,0x11u, 0x8Cu,0xD1u,0x00u,0xC0u,0x4Fu,0x8Eu,0xDBu,0x8Au };
        static const uint8_t kFmtG[16]  = { 'f','m','t',' ', 0xF3u,0xACu,0xD3u,0x11u, 0x8Cu,0xD1u,0x00u,0xC0u,0x4Fu,0x8Eu,0xDBu,0x8Au };
        static const uint8_t kDataG[16] = { 'd','a','t','a', 0xF3u,0xACu,0xD3u,0x11u, 0x8Cu,0xD1u,0x00u,0xC0u,0x4Fu,0x8Eu,0xDBu,0x8Au };

        std::vector<uint8_t> w64;
        w64.insert(w64.end(), kRiffG, kRiffG + 16);
        AppendU64LE(w64, 112ULL); // 40 + 40(fmt) + 32(data)
        w64.insert(w64.end(), kWaveG, kWaveG + 16);
        // fmt chunk (40 bytes = 24B hdr + 16B PCMFORMATEX)
        w64.insert(w64.end(), kFmtG, kFmtG + 16);
        AppendU64LE(w64, 40ULL);
        AppendU16LE(w64, 1u);       // Linear PCM
        AppendU16LE(w64, 2u);       // 2 ch
        AppendU32LE(w64, 48000u);   // 48000 Hz
        AppendU32LE(w64, 192000u);  // avgBytesPerSec
        AppendU16LE(w64, 4u);       // blockAlign
        AppendU16LE(w64, 16u);      // 16-bit
        // data chunk (32 bytes = 24B hdr + 8B audio)
        w64.insert(w64.end(), kDataG, kDataG + 16);
        AppendU64LE(w64, 32ULL);
        AppendU64LE(w64, 0ULL);

        ParsedOfficeDocument doc;
        tc.Record(SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".w64") &&
                  SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"master.w64", w64), doc) &&
                  doc.valid && DocContains(doc, L"48000 Hz") && DocContains(doc, L"Linear PCM"),
                  L"Stage15.Docs.SonyWave64_ValidGuidFmtAndData");

        std::vector<uint8_t> bad(w64.begin(), w64.begin() + 40); // missing fmt chunk!
        ParsedOfficeDocument badDoc;
        tc.Record(!SpreadsheetDocViewer::InspectOfficeFile(writeBytes(L"bad.w64", bad), badDoc),
                  L"Stage15.Docs.SonyWave64_RejectMissingFmtChunk");
    }

    for (const auto& f : createdFiles) DeleteFileW(f.c_str());
    RemoveDirectoryW(workDir.c_str());

    tc.Record(ReaderGuard::StoppedCount() == guardBefore, L"Stage15.Docs.AndroidAudioSys_ZeroReaderFaults");
}

} // namespace Explorer2::SelfTestSuite
