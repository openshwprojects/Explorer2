// FormatTestsArchivesPkgMiddleware.cpp — Stage 15 self-tests for Mozilla MAR (.mar), Chrome CRX (.crx),
// Nix NAR (.nar), CRI CPK (.cpk), Sony PSARC (.psarc), Total Annihilation HPI (.hpi),
// Heroes II AGG (.agg), Petroglyph MEG (.meg), Relic SGA (.sga), and Sega DIVA FARC (.farc).
#include "Crc32.h"
#include "SelfTestCommon.h"
#include "TestBytes.h"
#include "ArchiveReaders.h"
#include "PathUtils.h"
#include "ReaderGuard.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace Explorer2::SelfTestSuite {

namespace {

std::vector<uint8_t> BuildSingleFileStoredZip(std::string_view name, std::string_view content) {
    using namespace TestBytes;
    const uint32_t crc = Checksum::Crc32(reinterpret_cast<const uint8_t*>(content.data()), content.size());
    const uint32_t sz  = static_cast<uint32_t>(content.size());
    const uint16_t nLen= static_cast<uint16_t>(name.size());

    std::vector<uint8_t> z;
    // Local file header
    AppendU32LE(z, 0x04034B50u);
    AppendU16LE(z, 20u); AppendU16LE(z, 0u); AppendU16LE(z, 0u);
    AppendU16LE(z, 0u);  AppendU16LE(z, 0u);
    AppendU32LE(z, crc); AppendU32LE(z, sz); AppendU32LE(z, sz);
    AppendU16LE(z, nLen); AppendU16LE(z, 0u);
    AppendStr(z, name);
    AppendStr(z, content);

    const uint32_t cdOff = static_cast<uint32_t>(z.size());
    AppendU32LE(z, 0x02014B50u);
    AppendU16LE(z, 20u); AppendU16LE(z, 20u); AppendU16LE(z, 0u); AppendU16LE(z, 0u);
    AppendU16LE(z, 0u);  AppendU16LE(z, 0u);
    AppendU32LE(z, crc); AppendU32LE(z, sz); AppendU32LE(z, sz);
    AppendU16LE(z, nLen); AppendU16LE(z, 0u); AppendU16LE(z, 0u);
    AppendU16LE(z, 0u);  AppendU16LE(z, 0u); AppendU32LE(z, 0u);
    AppendU32LE(z, 0u);  // localHeaderOffset = 0
    AppendStr(z, name);
    const uint32_t cdSz = static_cast<uint32_t>(z.size()) - cdOff;

    AppendU32LE(z, 0x06054B50u);
    AppendU16LE(z, 0u); AppendU16LE(z, 0u);
    AppendU16LE(z, 1u); AppendU16LE(z, 1u);
    AppendU32LE(z, cdSz); AppendU32LE(z, cdOff);
    AppendU16LE(z, 0u);
    return z;
}

void AppendNarToken(std::vector<uint8_t>& b, std::string_view s) {
    TestBytes::AppendU64LE(b, s.size());
    TestBytes::AppendStr(b, s);
    const size_t pad = (8u - (s.size() & 7u)) & 7u;
    b.insert(b.end(), pad, 0u);
}

} // namespace

void RunFormatTestsArchivesPkgMiddleware(TestCounter& tc) {
    using namespace TestBytes;
    const std::wstring workDir = ScratchTestDir() + L"\\fmt_arc_pkg_mw";
    CreateDirectoryW(workDir.c_str(), nullptr);
    std::vector<std::wstring> createdFiles;

    auto writeBytes = [&](const wchar_t* name, const std::vector<uint8_t>& b) -> std::wstring {
        std::wstring p = workDir + L"\\" + name;
        PathUtils::WriteFileBytes(p, b.data(), b.size());
        createdFiles.push_back(p);
        return p;
    };

    const uint64_t guardBefore = ReaderGuard::StoppedCount();

    // 21. Mozilla Update Archive (.mar)
    {
        std::vector<uint8_t> mar;
        AppendStr(mar, "MAR1");
        AppendU32BE(mar, 16u); // indexOff = 16
        AppendStr(mar, "FIREFOX!"); // 8B payload @ +8
        const std::string fn = "update.manifest";
        const uint32_t idxSz = static_cast<uint32_t>(12u + fn.size() + 1u);
        AppendU32BE(mar, idxSz);
        AppendU32BE(mar, 8u);   // fOff = 8
        AppendU32BE(mar, 8u);   // fLen = 8
        AppendU32BE(mar, 0644u);// flags
        AppendStr(mar, fn);
        mar.push_back(0u);

        const std::wstring p = writeBytes(L"patch.mar", mar);
        ArchiveSummaryInfo info;
        std::vector<uint8_t> ext;
        tc.Record(ArchiveReaders::IsArchiveExtension(L".mar") &&
                  ArchiveReaders::InspectArchiveFile(p, info) && info.totalFiles == 1 &&
                  ArchiveReaders::ExtractSingleEntryToMemory(p, L"update.manifest", ext) &&
                  std::string_view(reinterpret_cast<const char*>(ext.data()), ext.size()) == "FIREFOX!",
                  L"Stage15.Archives.MozillaMar_InspectAndExtract");

        auto bad = mar;
        PutU32BE(bad.data() + 20, 9999u); // fOff out of bounds
        ArchiveSummaryInfo badInfo;
        tc.Record(!ArchiveReaders::InspectArchiveFile(writeBytes(L"bad.mar", bad), badInfo),
                  L"Stage15.Archives.MozillaMar_RejectOobOffset");
    }

    // 22. Chrome Extension Signed Package (.crx v3)
    {
        const auto innerZip = BuildSingleFileStoredZip("manifest.json", "{\"manifest_version\":3}");
        std::vector<uint8_t> crx;
        AppendStr(crx, "Cr24");
        AppendU32LE(crx, 3u);  // CRX3
        AppendU32LE(crx, 8u);  // 8-byte protobuf header stub
        crx.insert(crx.end(), 8u, 0x0Au);
        crx.insert(crx.end(), innerZip.begin(), innerZip.end());

        const std::wstring p = writeBytes(L"ext.crx", crx);
        ArchiveSummaryInfo info;
        std::vector<uint8_t> ext;
        tc.Record(ArchiveReaders::IsArchiveExtension(L".crx") &&
                  ArchiveReaders::InspectArchiveFile(p, info) && info.totalFiles == 1 &&
                  ArchiveReaders::ExtractSingleEntryToMemory(p, L"manifest.json", ext) &&
                  ext.size() == 22u,
                  L"Stage15.Archives.ChromeCrx_V3InspectAndExtract");

        auto bad = crx;
        PutU32LE(bad.data() + 8, 999999u);
        ArchiveSummaryInfo badInfo;
        tc.Record(!ArchiveReaders::InspectArchiveFile(writeBytes(L"bad.crx", bad), badInfo),
                  L"Stage15.Archives.ChromeCrx_RejectTruncatedHeader");
    }

    // 23. NixOS Deterministic Archive (.nar)
    {
        std::vector<uint8_t> nar;
        for (std::string_view t : {
                std::string_view("nix-archive-1"), std::string_view("("), std::string_view("type"),
                std::string_view("directory"), std::string_view("entry"), std::string_view("("),
                std::string_view("name"), std::string_view("hello.sh"), std::string_view("node"),
                std::string_view("("), std::string_view("type"), std::string_view("regular"),
                std::string_view("executable"), std::string_view(""), std::string_view("contents"),
                std::string_view("#!/bin/sh\n"), std::string_view(")"), std::string_view(")"),
                std::string_view(")") })
        {
            AppendNarToken(nar, t);
        }

        const std::wstring p = writeBytes(L"pkg.nar", nar);
        ArchiveSummaryInfo info;
        std::vector<uint8_t> ext;
        tc.Record(ArchiveReaders::IsArchiveExtension(L".nar") &&
                  ArchiveReaders::InspectArchiveFile(p, info) && info.totalFiles == 1 &&
                  ArchiveReaders::ExtractSingleEntryToMemory(p, L"hello.sh", ext) &&
                  std::string_view(reinterpret_cast<const char*>(ext.data()), ext.size()) == "#!/bin/sh\n",
                  L"Stage15.Archives.NixNar_DirectoryTreeInspectAndExtract");

        auto bad = nar;
        bad[23] = 0xFFu; // non-zero padding byte violates strict NAR canonical format!
        ArchiveSummaryInfo badInfo;
        tc.Record(!ArchiveReaders::InspectArchiveFile(writeBytes(L"bad.nar", bad), badInfo),
                  L"Stage15.Archives.NixNar_RejectDirtyPadding");
    }

    // 24. CRI Middleware CPK (.cpk — "CPK " + "@UTF" header & TOC)
    {
        auto buildUtfTable = [](std::string_view tblName,
                                const std::vector<std::pair<std::string, uint8_t>>& cols,
                                const std::vector<uint8_t>& rowBytes,
                                std::string_view extraStrings,
                                std::vector<uint8_t>& outUtf)
        {
            outUtf.clear();
            std::string strPool;
            strPool.push_back('\0');
            auto addS = [&](std::string_view s) -> uint32_t {
                const uint32_t o = static_cast<uint32_t>(strPool.size());
                strPool.append(s);
                strPool.push_back('\0');
                return o;
            };
            const uint32_t nmOff = addS(tblName);
            std::vector<uint32_t> colNmOffs;
            for (const auto& c : cols) colNmOffs.push_back(addS(c.first));
            strPool.append(extraStrings);

            const uint16_t nCols = static_cast<uint16_t>(cols.size());
            const uint16_t rowsOff = static_cast<uint16_t>(24u + nCols * 5u);
            const uint32_t strOff  = rowsOff + static_cast<uint32_t>(rowBytes.size());
            const uint32_t dataOff = strOff + static_cast<uint32_t>(strPool.size());

            AppendStr(outUtf, "@UTF");
            AppendU32BE(outUtf, dataOff);
            AppendU16BE(outUtf, 0u); // v0
            AppendU16BE(outUtf, rowsOff);
            AppendU32BE(outUtf, strOff);
            AppendU32BE(outUtf, dataOff);
            AppendU32BE(outUtf, nmOff);
            AppendU16BE(outUtf, nCols);
            AppendU16BE(outUtf, static_cast<uint16_t>(rowBytes.size())); // 1 row
            AppendU32BE(outUtf, 1u); // numRows = 1
            for (size_t i = 0; i < nCols; ++i) {
                outUtf.push_back(static_cast<uint8_t>(0x50u | cols[i].second)); // per-row storage
                AppendU32BE(outUtf, colNmOffs[i]);
            }
            outUtf.insert(outUtf.end(), rowBytes.begin(), rowBytes.end());
            AppendStr(outUtf, strPool);
        };

        // Header @UTF: TocOffset(u64=256), ContentOffset(u64=512)
        std::vector<uint8_t> hdrRow;
        AppendU64BE(hdrRow, 256ULL);
        AppendU64BE(hdrRow, 512ULL);
        std::vector<uint8_t> hdrUtf;
        buildUtfTable("CpkHeader", { { "TocOffset", 0x6u }, { "ContentOffset", 0x6u } }, hdrRow, {}, hdrUtf);

        // TOC @UTF: FileName(str=0xA), FileSize(u32=0x4), ExtractSize(u32=0x4), FileOffset(u64=0x6)
        // We'll append "bgm.adx\0" at the end of TOC strPool — compute its offset inside strPool!
        // "\0CpkTocInfo\0FileName\0FileSize\0ExtractSize\0FileOffset\0" = 1 + 11 + 9 + 9 + 12 + 11 = 53!
        std::vector<uint8_t> tocRow;
        AppendU32BE(tocRow, 53u); // "bgm.adx"
        AppendU32BE(tocRow, 6u);
        AppendU32BE(tocRow, 6u);
        AppendU64BE(tocRow, 0ULL);
        std::vector<uint8_t> tocUtf;
        buildUtfTable("CpkTocInfo",
                      { { "FileName", 0xAu }, { "FileSize", 0x4u }, { "ExtractSize", 0x4u }, { "FileOffset", 0x6u } },
                      tocRow, std::string_view("bgm.adx\0", 8u), tocUtf);

        std::vector<uint8_t> cpk(512u + 6u, 0u);
        std::memcpy(cpk.data(), "CPK ", 4);
        std::memcpy(cpk.data() + 16u, hdrUtf.data(), hdrUtf.size());
        std::memcpy(cpk.data() + 256u, "TOC ", 4);
        std::memcpy(cpk.data() + 272u, tocUtf.data(), tocUtf.size());
        std::memcpy(cpk.data() + 512u, "CRIADX", 6);

        const std::wstring p = writeBytes(L"voice.cpk", cpk);
        ArchiveSummaryInfo info;
        std::vector<uint8_t> ext;
        tc.Record(ArchiveReaders::IsArchiveExtension(L".cpk") &&
                  ArchiveReaders::InspectArchiveFile(p, info) && info.totalFiles == 1 &&
                  ArchiveReaders::ExtractSingleEntryToMemory(p, L"bgm.adx", ext) &&
                  std::string_view(reinterpret_cast<const char*>(ext.data()), ext.size()) == "CRIADX",
                  L"Stage15.Archives.CriwareCpk_UtfTocInspectAndExtract");

        auto bad = cpk;
        std::memcpy(bad.data() + 256u, "BAD!", 4);
        ArchiveSummaryInfo badInfo;
        tc.Record(!ArchiveReaders::InspectArchiveFile(writeBytes(L"bad.cpk", bad), badInfo),
                  L"Stage15.Archives.CriwareCpk_RejectInvalidTocMagic");
    }

    // 25. Sony PlayStation PSARC v1.4 (.psarc)
    {
        const std::string manifest = "shaders/main.cg\n";
        const std::string payload  = "void main() {}";
        // Header(32) + 2 entries * 30(60) + 2 blockSizes * 2(4) = 96 bytes TOC!
        std::vector<uint8_t> psarc(96u, 0u);
        std::memcpy(psarc.data(), "PSAR", 4);
        PutU16BE(psarc.data() + 4, 1u);
        PutU16BE(psarc.data() + 6, 4u);
        std::memcpy(psarc.data() + 8, "none", 4);
        PutU32BE(psarc.data() + 12, 96u);   // tocLength
        PutU32BE(psarc.data() + 16, 30u);   // tocEntrySize
        PutU32BE(psarc.data() + 20, 2u);    // numFiles (0=manifest, 1=file)
        PutU32BE(psarc.data() + 24, 65536u);// blockSize -> 2B zLengths

        // Entry 0 (manifest) @ +32: zIdx=0 (@+16), uncomp=16 (@+20 u40be), off=96 (@+25 u40be)
        PutU32BE(psarc.data() + 32 + 16, 0u);
        psarc[32 + 24] = static_cast<uint8_t>(manifest.size());
        psarc[32 + 29] = 96u;

        // Entry 1 (file) @ +62: zIdx=1 (@+16), uncomp=14 (@+20 u40be), off=112 (@+25 u40be)
        PutU32BE(psarc.data() + 62 + 16, 1u);
        psarc[62 + 24] = static_cast<uint8_t>(payload.size());
        psarc[62 + 29] = static_cast<uint8_t>(96u + manifest.size());

        // Block table @ +92: 2 * u16be
        PutU16BE(psarc.data() + 92, static_cast<uint16_t>(manifest.size()));
        PutU16BE(psarc.data() + 94, static_cast<uint16_t>(payload.size()));
        AppendStr(psarc, manifest);
        AppendStr(psarc, payload);

        const std::wstring p = writeBytes(L"data.psarc", psarc);
        ArchiveSummaryInfo info;
        std::vector<uint8_t> ext;
        tc.Record(ArchiveReaders::IsArchiveExtension(L".psarc") &&
                  ArchiveReaders::InspectArchiveFile(p, info) && info.totalFiles == 1 &&
                  ArchiveReaders::ExtractSingleEntryToMemory(p, L"shaders/main.cg", ext) &&
                  std::string_view(reinterpret_cast<const char*>(ext.data()), ext.size()) == payload,
                  L"Stage15.Archives.SonyPsarc_ManifestInspectAndExtract");

        auto bad = psarc;
        PutU32BE(bad.data() + 28, 4u); // encrypted TOC flag -> must reject cleanly
        ArchiveSummaryInfo badInfo;
        tc.Record(!ArchiveReaders::InspectArchiveFile(writeBytes(L"enc.psarc", bad), badInfo),
                  L"Stage15.Archives.SonyPsarc_RejectEncryptedToc");
    }

    // 26. Cavedog Total Annihilation HPI (.hpi)
    {
        // Unencrypted HPI (headerKey == 0):
        // Header(20): "HAPI" + 0x00010000 + dirSize(40) + key(0) + dirStart(20)
        // Root dir @ 20 (8B): count=1, listOff=28
        // Entry 0 @ 28 (9B): nameOff=46, descOff=37, isDir=0
        // File desc @ 37 (9B): fDataOff=55, fSize=7, compFlag=0
        // Name @ 46 (9B): "arm.fbi\0\0"
        // Data @ 55 (7B): "[UNIT]\n"
        std::vector<uint8_t> hpi(62u, 0u);
        std::memcpy(hpi.data(), "HAPI", 4);
        PutU32LE(hpi.data() + 4,  0x00010000u);
        PutU32LE(hpi.data() + 8,  42u);
        PutU32LE(hpi.data() + 12, 0u);
        PutU32LE(hpi.data() + 16, 20u);
        PutU32LE(hpi.data() + 20, 1u);
        PutU32LE(hpi.data() + 24, 28u);
        PutU32LE(hpi.data() + 28, 46u);
        PutU32LE(hpi.data() + 32, 37u);
        hpi[36] = 0u;
        PutU32LE(hpi.data() + 37, 55u);
        PutU32LE(hpi.data() + 41, 7u);
        hpi[45] = 0u;
        std::memcpy(hpi.data() + 46, "arm.fbi", 7);
        std::memcpy(hpi.data() + 55, "[UNIT]\n", 7);

        const std::wstring p = writeBytes(L"totala1.hpi", hpi);
        ArchiveSummaryInfo info;
        std::vector<uint8_t> ext;
        tc.Record(ArchiveReaders::IsArchiveExtension(L".hpi") &&
                  ArchiveReaders::InspectArchiveFile(p, info) && info.totalFiles == 1 &&
                  ArchiveReaders::ExtractSingleEntryToMemory(p, L"arm.fbi", ext) &&
                  std::string_view(reinterpret_cast<const char*>(ext.data()), ext.size()) == "[UNIT]\n",
                  L"Stage15.Archives.TaHpi_InspectAndExtract");

        auto bad = hpi;
        std::memcpy(bad.data() + 46, "../evil", 7); // path traversal segment
        ArchiveSummaryInfo badInfo;
        tc.Record(!ArchiveReaders::InspectArchiveFile(writeBytes(L"bad.hpi", bad), badInfo),
                  L"Stage15.Archives.TaHpi_RejectTraversalSegment");
    }

    // 27. Heroes of Might and Magic II (.agg)
    {
        std::vector<uint8_t> agg;
        AppendU16LE(agg, 1u); // count = 1
        AppendU32LE(agg, 0x1234u);
        AppendU32LE(agg, 14u); // fOff = 2 + 12 = 14
        AppendU32LE(agg, 5u);  // fLen = 5
        AppendStr(agg, "PAL00");
        uint8_t nm[15]{};
        std::memcpy(nm, "KB.PAL", 6);
        agg.insert(agg.end(), nm, nm + 15);

        const std::wstring p = writeBytes(L"heroes2.agg", agg);
        ArchiveSummaryInfo info;
        std::vector<uint8_t> ext;
        tc.Record(ArchiveReaders::IsArchiveExtension(L".agg") &&
                  ArchiveReaders::InspectArchiveFile(p, info) && info.totalFiles == 1 &&
                  ArchiveReaders::ExtractSingleEntryToMemory(p, L"KB.PAL", ext) &&
                  std::string_view(reinterpret_cast<const char*>(ext.data()), ext.size()) == "PAL00",
                  L"Stage15.Archives.Heroes2Agg_InspectAndExtract");

        auto bad = agg;
        PutU32LE(bad.data() + 6, 4u); // overlaps directory table (< 14)!
        ArchiveSummaryInfo badInfo;
        tc.Record(!ArchiveReaders::InspectArchiveFile(writeBytes(L"bad.agg", bad), badInfo),
                  L"Stage15.Archives.Heroes2Agg_RejectOverlappingDirectory");
    }

    // 28. Petroglyph Alamo Engine Mega File (.meg v1)
    {
        const std::string fn = "DATA\\XML\\UNITS.XML";
        const std::string xml = "<Units/>";
        const uint32_t dataOff = static_cast<uint32_t>(8u + 2u + fn.size() + 20u);
        std::vector<uint8_t> meg;
        AppendU32LE(meg, 1u); // numNames = 1
        AppendU32LE(meg, 1u); // numFiles = 1
        AppendU16LE(meg, static_cast<uint16_t>(fn.size()));
        AppendStr(meg, fn);
        AppendU32LE(meg, 0u);                          // crc
        AppendU32LE(meg, 0u);                          // idx
        AppendU32LE(meg, static_cast<uint32_t>(xml.size())); // fSize
        AppendU32LE(meg, dataOff);                     // fStart
        AppendU32LE(meg, 0u);                          // nameIdx
        AppendStr(meg, xml);

        const std::wstring p = writeBytes(L"config.meg", meg);
        ArchiveSummaryInfo info;
        std::vector<uint8_t> ext;
        tc.Record(ArchiveReaders::IsArchiveExtension(L".meg") &&
                  ArchiveReaders::InspectArchiveFile(p, info) && info.totalFiles == 1 &&
                  ArchiveReaders::ExtractSingleEntryToMemory(p, L"DATA/XML/UNITS.XML", ext) &&
                  std::string_view(reinterpret_cast<const char*>(ext.data()), ext.size()) == xml,
                  L"Stage15.Archives.PetroglyphMeg_InspectAndExtract");

        auto bad = meg;
        PutU32LE(bad.data() + 8u + 2u + fn.size() + 16u, 5u); // out-of-range nameIdx
        ArchiveSummaryInfo badInfo;
        tc.Record(!ArchiveReaders::InspectArchiveFile(writeBytes(L"bad.meg", bad), badInfo),
                  L"Stage15.Archives.PetroglyphMeg_RejectBadNameIdx");
    }

    // 29. Relic Essence Engine SGA (.sga v4)
    {
        // TOC layout (66 bytes):
        //   0..23:  TOC header (folderOff=24, folderCnt=1, fileOff=36, fileCnt=1, strOff=58)
        //   24..35: 1 folder (nmRel=0 -> "attrib", subStart=0, subStop=0, fileStart=0, fileStop=1)
        //   36..57: 1 v4 file (nmRel=7 -> "sbps.lua", relDataOff=0, compSz=6, uncompSz=6, ts=0, flags=0)
        //   58..73: "attrib\0sbps.lua\0" (16 bytes -> tocSize = 74, dataOffset = 180 + 74 = 254)
        std::vector<uint8_t> sga(180u + 74u, 0u);
        std::memcpy(sga.data(), "_ARCHIVE", 8);
        PutU32LE(sga.data() + 8,   4u);   // v4
        PutU32LE(sga.data() + 172, 74u);  // tocSize
        PutU32LE(sga.data() + 176, 254u); // dataOffset
        uint8_t* toc = sga.data() + 180u;
        PutU32LE(toc + 6,  24u); // folderOff
        PutU16LE(toc + 10, 1u);  // folderCnt
        PutU32LE(toc + 12, 36u); // fileOff
        PutU16LE(toc + 16, 1u);  // fileCnt
        PutU32LE(toc + 18, 58u); // strOff
        // Folder 0 @ +24
        PutU32LE(toc + 24, 0u);
        PutU16LE(toc + 24 + 8,  0u);
        PutU16LE(toc + 24 + 10, 1u);
        // File 0 @ +36
        PutU32LE(toc + 36 + 0,  7u);
        PutU32LE(toc + 36 + 4,  0u);
        PutU32LE(toc + 36 + 8,  6u);
        PutU32LE(toc + 36 + 12, 6u);
        std::memcpy(toc + 58, "attrib\0sbps.lua\0", 16);
        AppendStr(sga, "--lua\n");

        const std::wstring p = writeBytes(L"attrib.sga", sga);
        ArchiveSummaryInfo info;
        std::vector<uint8_t> ext;
        tc.Record(ArchiveReaders::IsArchiveExtension(L".sga") &&
                  ArchiveReaders::InspectArchiveFile(p, info) && info.totalFiles == 1 &&
                  ArchiveReaders::ExtractSingleEntryToMemory(p, L"attrib/sbps.lua", ext) &&
                  std::string_view(reinterpret_cast<const char*>(ext.data()), ext.size()) == "--lua\n",
                  L"Stage15.Archives.RelicSga_V4InspectAndExtract");

        auto bad = sga;
        PutU32LE(bad.data() + 172, 9999u); // truncated TOC
        ArchiveSummaryInfo badInfo;
        tc.Record(!ArchiveReaders::InspectArchiveFile(writeBytes(L"bad.sga", bad), badInfo),
                  L"Stage15.Archives.RelicSga_RejectTruncatedToc");
    }

    // 30. Sega Project DIVA FARC (.farc — "FArc" stored)
    {
        const std::string fn  = "pv_001.dsc";
        const std::string pay = "PVSC";
        // hdrBody = align(4) + "pv_001.dsc\0"(11) + fOff(4) + size(4) = 23 bytes -> hdrEnd = 8 + 23 = 31
        std::vector<uint8_t> farc;
        AppendStr(farc, "FArc");
        AppendU32BE(farc, 23u);
        AppendU32BE(farc, 16u); // alignment
        AppendStr(farc, fn);
        farc.push_back(0u);
        AppendU32BE(farc, 32u); // fOff = 32 (>= hdrEnd 31)
        AppendU32BE(farc, 4u);  // size = 4
        farc.push_back(0u);     // 1-byte align pad @ 31
        AppendStr(farc, pay);

        const std::wstring p = writeBytes(L"rom.farc", farc);
        ArchiveSummaryInfo info;
        std::vector<uint8_t> ext;
        tc.Record(ArchiveReaders::IsArchiveExtension(L".farc") &&
                  ArchiveReaders::InspectArchiveFile(p, info) && info.totalFiles == 1 &&
                  ArchiveReaders::ExtractSingleEntryToMemory(p, L"pv_001.dsc", ext) &&
                  std::string_view(reinterpret_cast<const char*>(ext.data()), ext.size()) == "PVSC",
                  L"Stage15.Archives.SegaFarc_InspectAndExtract");

        auto bad = farc;
        PutU32BE(bad.data() + 23, 12u); // fOff points inside header (< hdrEnd)!
        ArchiveSummaryInfo badInfo;
        tc.Record(!ArchiveReaders::InspectArchiveFile(writeBytes(L"bad.farc", bad), badInfo),
                  L"Stage15.Archives.SegaFarc_RejectHeaderOverlapOffset");
    }

    for (const auto& f : createdFiles) DeleteFileW(f.c_str());
    RemoveDirectoryW(workDir.c_str());

    tc.Record(ReaderGuard::StoppedCount() == guardBefore, L"Stage15.Archives.PkgMiddleware_ZeroReaderFaults");
}

} // namespace Explorer2::SelfTestSuite
