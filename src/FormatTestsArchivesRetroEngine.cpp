// FormatTestsArchivesRetroEngine.cpp — Stage 15 self-tests for upgraded retro & engine archives
// (WinACE v2 64-bit, Godot PCK v3 & embedded exe, Quake PAK, Build Engine GRP, BioWare RIM & ERF/SAV).
#include "Crc32.h"
#include "SelfTestCommon.h"
#include "TestBytes.h"
#include "ArchiveReaders.h"
#include "ReaderGuard.h"
#include "PathUtils.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace Explorer2::SelfTestSuite {

void RunFormatTestsArchivesPkgMiddleware(TestCounter& tc);

namespace {

using namespace ::Explorer2::TestBytes;

inline const ArchiveItemEntry* FindArcEntry(const ArchiveSummaryInfo& info, std::wstring_view pathCI) {
    for (const auto& e : info.entries) {
        if (_wcsicmp(e.pathInArchive.c_str(), std::wstring(pathCI).c_str()) == 0) return &e;
    }
    return nullptr;
}

inline std::vector<uint8_t> BuildWinAceV2Large64Stored(std::string_view innerPath, std::string_view content) {
    std::vector<uint8_t> arc;
    // 1. Main Header (hdrType = 0): [crc16:2][hdrSz:2][type=0:1][flags=0:2]["**ACE**":7][verExtr=20:1][verCr=20:1][host=2:1][vol=0:1][time:4][res:8]
    std::vector<uint8_t> mainBody;
    mainBody.push_back(0u); // hdrType = 0 (MAIN)
    AppendU16LE(mainBody, 0u);
    const char* aceSig = "**ACE**";
    mainBody.insert(mainBody.end(), aceSig, aceSig + 7);
    mainBody.push_back(20u); // verExtr = 2.0
    mainBody.push_back(20u); // verCreated = 2.0
    mainBody.push_back(2u);  // Win32
    mainBody.push_back(0u);
    AppendU32LE(mainBody, 0x54211020u);
    mainBody.insert(mainBody.end(), 8u, 0u);

    const uint16_t mainCrc16 = static_cast<uint16_t>(~Checksum::Crc32(mainBody.data(), mainBody.size()));
    AppendU16LE(arc, mainCrc16);
    AppendU16LE(arc, static_cast<uint16_t>(mainBody.size()));
    arc.insert(arc.end(), mainBody.begin(), mainBody.end());

    // 2. File Header (hdrType = 1, hdrFlgs = 0x4001 = ADDSIZE | LARGE_64BIT)
    std::vector<uint8_t> fileBody;
    fileBody.push_back(1u); // hdrType = 1 (FILE)
    AppendU16LE(fileBody, 0x4001u);
    AppendU64LE(fileBody, static_cast<uint64_t>(content.size())); // packSz (64-bit)
    AppendU64LE(fileBody, static_cast<uint64_t>(content.size())); // origSz (64-bit)
    AppendU32LE(fileBody, 0x54211020u);                           // dosTime
    AppendU32LE(fileBody, 0x20u);                                 // attr (ARCHIVE)
    const uint32_t aceFileCrc = ~Checksum::Crc32(reinterpret_cast<const uint8_t*>(content.data()), content.size());
    AppendU32LE(fileBody, aceFileCrc);
    fileBody.push_back(0u);                                       // compTp = 0 (Stored)
    fileBody.push_back(0u);                                       // compQual
    AppendU16LE(fileBody, 0u);                                    // params
    AppendU16LE(fileBody, 0u);                                    // reserved
    AppendU16LE(fileBody, static_cast<uint16_t>(innerPath.size()));
    fileBody.insert(fileBody.end(), innerPath.begin(), innerPath.end());

    const uint16_t fileCrc16 = static_cast<uint16_t>(~Checksum::Crc32(fileBody.data(), fileBody.size()));
    AppendU16LE(arc, fileCrc16);
    AppendU16LE(arc, static_cast<uint16_t>(fileBody.size()));
    arc.insert(arc.end(), fileBody.begin(), fileBody.end());
    arc.insert(arc.end(), content.begin(), content.end());
    return arc;
}

inline std::vector<uint8_t> BuildGodotPckV3WithTombstoneAndExeStub(
    bool withExeStub,
    std::string_view livePath,
    std::string_view livePayload)
{
    std::vector<uint8_t> out;
    if (withExeStub) {
        const char* stub = "MZ_FAKE_GODOT_SELF_CONTAINED_BINARY_STUB____";
        out.insert(out.end(), stub, stub + std::strlen(stub));
    }
    const size_t packStart = out.size();

    // PCK v3 header (Godot 4.3): "GDPC" + packVer(3) + maj(4) + min(3) + patch(0) + flags(2=REL_FILEBASE) + fileBase(u64) + res[16]
    const char* magic = "GDPC";
    out.insert(out.end(), magic, magic + 4);
    AppendU32LE(out, 3u); // packVer = 3
    AppendU32LE(out, 4u); // Godot 4.3.0
    AppendU32LE(out, 3u);
    AppendU32LE(out, 0u);
    AppendU32LE(out, 2u); // PACK_REL_FILEBASE
    const size_t fileBasePatch = out.size();
    AppendU64LE(out, 0ULL); // patched below (relative to packStart!)
    for (int i = 0; i < 16; ++i) AppendU32LE(out, 0u);

    AppendU32LE(out, 2u); // 2 directory entries: 1 live + 1 PACK_FILE_REMOVAL tombstone!

    auto writeEntry = [&](std::string_view p, uint64_t relOff, uint64_t sz, uint32_t flags) {
        std::string full = "res://" + std::string(p);
        while ((full.size() % 4u) != 0u) full.push_back('\0');
        AppendU32LE(out, static_cast<uint32_t>(full.size()));
        out.insert(out.end(), full.begin(), full.end());
        AppendU64LE(out, relOff);
        AppendU64LE(out, sz);
        out.insert(out.end(), 16u, 0u); // MD5
        AppendU32LE(out, flags);
    };

    writeEntry("old/deleted_scene.tscn", 0xDEADBEEFULL, 999999ULL, 2u); // PACK_FILE_REMOVAL (must be skipped!)
    writeEntry(livePath, 0ULL, livePayload.size(), 0u);

    const uint64_t relFileBase = static_cast<uint64_t>(out.size() - packStart);
    PutU64LE(out.data() + fileBasePatch, relFileBase);

    out.insert(out.end(), livePayload.begin(), livePayload.end());

    if (withExeStub) {
        const uint64_t embPckSize = static_cast<uint64_t>(out.size() - packStart);
        AppendU64LE(out, embPckSize);
        out.insert(out.end(), magic, magic + 4);
    }
    return out;
}

} // namespace

void RunFormatTestsArchivesRetroEngine(TestCounter& tc) {
    const std::wstring workDir = ScratchTestDir() + L"\\fmt_arc_retro_eng";
    CreateDirectoryW(workDir.c_str(), nullptr);
    std::vector<std::wstring> createdFiles;

    auto writeBytes = [&](const wchar_t* name, const std::vector<uint8_t>& b) -> std::wstring {
        std::wstring p = workDir + L"\\" + name;
        PathUtils::WriteFileBytes(p, b.data(), b.size());
        createdFiles.push_back(p);
        return p;
    };

    const uint64_t guardBefore = ReaderGuard::StoppedCount();

    // 1. WinACE 2.0 64-bit LARGE header + CRC16 validation + stored extraction (#32)
    {
        const std::string aceData = "WinACE_v2_64bit_Stored_Payload_OK!";
        auto aceGood = BuildWinAceV2Large64Stored("docs/manual.txt", aceData);
        const std::wstring pGood = writeBytes(L"v2_large.ace", aceGood);

        ArchiveSummaryInfo info;
        std::vector<uint8_t> extracted;
        const bool okInsp = ArchiveReaders::InspectArchiveFile(pGood, info);
        const bool okExtr = ArchiveReaders::ExtractSingleEntryToMemory(pGood, L"docs/manual.txt", extracted);
        tc.Record(okInsp && info.valid && info.totalFiles == 1 &&
                  info.totalUncompressedBytes == aceData.size() &&
                  FindArcEntry(info, L"docs/manual.txt") != nullptr &&
                  okExtr && std::string_view(reinterpret_cast<const char*>(extracted.data()), extracted.size()) == aceData,
                  L"Stage15.Archives.WinACE_V2Large64InspectAndExtract");

        // Corrupt main header CRC16 -> rejected
        auto aceBadCrc = aceGood;
        aceBadCrc[0] ^= 0xFFu;
        ArchiveSummaryInfo badInfo;
        tc.Record(!ArchiveReaders::InspectArchiveFile(writeBytes(L"bad_crc.ace", aceBadCrc), badInfo),
                  L"Stage15.Archives.WinACE_RejectCorruptHeaderCrc16");

        // Corrupt file payload byte -> stored extraction fails CRC32 check!
        auto aceBadPay = aceGood;
        aceBadPay.back() ^= 0x55u;
        std::vector<uint8_t> badExtr;
        tc.Record(!ArchiveReaders::ExtractSingleEntryToMemory(writeBytes(L"bad_pay.ace", aceBadPay), L"docs/manual.txt", badExtr),
                  L"Stage15.Archives.WinACE_RejectCorruptStoredFileCrc32");
    }

    // 2. Godot Engine PCK v3 relative fileBase + PACK_FILE_REMOVAL tombstone + self-contained executable trailer (#33)
    {
        const std::string gdScript = "extends Node2D\nfunc _ready(): pass\n";
        auto pckStandalone = BuildGodotPckV3WithTombstoneAndExeStub(false, "scripts/player.gd", gdScript);
        auto pckEmbedded   = BuildGodotPckV3WithTombstoneAndExeStub(true,  "scripts/boss.gd",   gdScript);

        ArchiveSummaryInfo sInfo, eInfo;
        std::vector<uint8_t> sExt, eExt;
        const std::wstring pS = writeBytes(L"godot4.pck", pckStandalone);
        const std::wstring pE = writeBytes(L"embedded_game.pck", pckEmbedded);

        const bool okS = ArchiveReaders::InspectArchiveFile(pS, sInfo) &&
                         ArchiveReaders::ExtractSingleEntryToMemory(pS, L"scripts/player.gd", sExt);
        const bool okE = ArchiveReaders::InspectArchiveFile(pE, eInfo) &&
                         ArchiveReaders::ExtractSingleEntryToMemory(pE, L"scripts/boss.gd", eExt);

        tc.Record(okS && sInfo.totalFiles == 1 &&
                  FindArcEntry(sInfo, L"old/deleted_scene.tscn") == nullptr &&
                  std::string_view(reinterpret_cast<const char*>(sExt.data()), sExt.size()) == gdScript &&
                  okE && eInfo.totalFiles == 1 &&
                  std::string_view(reinterpret_cast<const char*>(eExt.data()), eExt.size()) == gdScript,
                  L"Stage15.Archives.GodotPck_V3RelFileBaseTombstoneAndEmbeddedExe");

        // Encrypted directory flag (bit 0) -> rejected cleanly
        auto pckEnc = pckStandalone;
        pckEnc[20] = 1u; // PACK_DIR_ENCRYPTED
        ArchiveSummaryInfo badPck;
        tc.Record(!ArchiveReaders::InspectArchiveFile(writeBytes(L"enc.pck", pckEnc), badPck),
                  L"Stage15.Archives.GodotPck_RejectEncryptedDirectory");
    }

    // 3. Quake PAK printable ASCII & lump bounds validation + extraction (#34)
    {
        std::vector<uint8_t> pak;
        const char* pakMagic = "PACK";
        pak.insert(pak.end(), pakMagic, pakMagic + 4);
        AppendU32LE(pak, 20u); // dirOff = 20
        AppendU32LE(pak, 64u); // dirLen = 64 (1 entry)
        const std::string lump = "map e1m1\n"; // 8 bytes @ offset 12..19 (pad to 8 bytes)
        pak.insert(pak.end(), lump.begin(), lump.begin() + 8); // bytes 12..19
        std::vector<uint8_t> rec(64, 0u);
        std::memcpy(rec.data(), "quake.rc", 8);
        PutU32LE(rec.data() + 56, 12u);
        PutU32LE(rec.data() + 60, 8u);
        pak.insert(pak.end(), rec.begin(), rec.end());

        const std::wstring pakPath = writeBytes(L"id1.pak", pak);
        ArchiveSummaryInfo pakInfo;
        std::vector<uint8_t> pakExt;
        tc.Record(ArchiveReaders::InspectArchiveFile(pakPath, pakInfo) && pakInfo.totalFiles == 1 &&
                  pakInfo.totalUncompressedBytes == 8u &&
                  ArchiveReaders::ExtractSingleEntryToMemory(pakPath, L"quake.rc", pakExt) && pakExt.size() == 8u,
                  L"Stage15.Archives.QuakePak_ValidInspectAndExtract");

        // Non-printable control char in filename -> rejected
        auto badPakName = pak;
        badPakName[20] = 0x03u;
        ArchiveSummaryInfo badInfo1, badInfo2;
        tc.Record(!ArchiveReaders::InspectArchiveFile(writeBytes(L"bad_name.pak", badPakName), badInfo1),
                  L"Stage15.Archives.QuakePak_RejectBinaryFilenameGarbage");

        // Lump offset+size past EOF -> rejected
        auto badPakLump = pak;
        PutU32LE(badPakLump.data() + 20 + 60, 9999u);
        tc.Record(!ArchiveReaders::InspectArchiveFile(writeBytes(L"bad_lump.pak", badPakLump), badInfo2),
                  L"Stage15.Archives.QuakePak_RejectTruncatedLump");
    }

    // 4. Build Engine GRP sequential lump bounds + printable 8.3 check (#35)
    {
        std::vector<uint8_t> grp;
        const char* grpMagic = "KenSilverman";
        grp.insert(grp.end(), grpMagic, grpMagic + 12);
        AppendU32LE(grp, 1u); // 1 file
        std::vector<uint8_t> ent(16, 0u);
        std::memcpy(ent.data(), "USER.CON", 8);
        PutU32LE(ent.data() + 12, 6u);
        grp.insert(grp.end(), ent.begin(), ent.end());
        const char* con = "//CON\n";
        grp.insert(grp.end(), con, con + 6);

        const std::wstring grpPath = writeBytes(L"duke3d.grp", grp);
        ArchiveSummaryInfo grpInfo;
        std::vector<uint8_t> grpExt;
        tc.Record(ArchiveReaders::InspectArchiveFile(grpPath, grpInfo) && grpInfo.totalFiles == 1 &&
                  grpInfo.totalUncompressedBytes == 6u &&
                  ArchiveReaders::ExtractSingleEntryToMemory(grpPath, L"USER.CON", grpExt) && grpExt.size() == 6u,
                  L"Stage15.Archives.BuildGrp_ValidInspectAndExtract");

        auto grpTrunc = grp;
        grpTrunc.pop_back(); // 1 byte short of sequential lump size!
        ArchiveSummaryInfo badGrp;
        tc.Record(!ArchiveReaders::InspectArchiveFile(writeBytes(L"trunc.grp", grpTrunc), badGrp),
                  L"Stage15.Archives.BuildGrp_RejectTruncatedSequentialLump");
    }

    // 5. BioWare RIM & ERF (.sav) duplicate ResRef+Type disambiguation & extraction (#36, #37)
    {
        // RIM V1.0 with 2 entries sharing identical stem+type ("dup" + resType 2009 = .nss)
        std::vector<uint8_t> rim(120, 0u);
        std::memcpy(rim.data(), "RIM V1.0", 8);
        PutU32LE(rim.data() + 12, 2u);
        PutU32LE(rim.data() + 16, 120u);
        const uint32_t dOff0 = 120u + 64u;
        const uint32_t dOff1 = dOff0 + 4u;
        for (int i = 0; i < 2; ++i) {
            std::vector<uint8_t> e(32, 0u);
            std::memcpy(e.data(), "dup", 3);
            PutU16LE(e.data() + 16, 2009u); // .nss
            PutU32LE(e.data() + 24, (i == 0) ? dOff0 : dOff1);
            PutU32LE(e.data() + 28, 4u);
            rim.insert(rim.end(), e.begin(), e.end());
        }
        rim.insert(rim.end(), { 'A','A','A','A','B','B','B','B' });

        const std::wstring rimPath = writeBytes(L"dup_test.rim", rim);
        ArchiveSummaryInfo rimInfo;
        std::vector<uint8_t> rimA, rimB;
        tc.Record(ArchiveReaders::InspectArchiveFile(rimPath, rimInfo) && rimInfo.totalFiles == 2 &&
                  FindArcEntry(rimInfo, L"dup.nss") != nullptr &&
                  FindArcEntry(rimInfo, L"dup_1.nss") != nullptr &&
                  ArchiveReaders::ExtractSingleEntryToMemory(rimPath, L"dup.nss", rimA) &&
                  ArchiveReaders::ExtractSingleEntryToMemory(rimPath, L"dup_1.nss", rimB) &&
                  rimA != rimB,
                  L"Stage15.Archives.BioWareRim_DuplicateResRefDisambiguation");

        // SAV V1.0 (.sav) with 2 entries sharing identical stem+type ("save" + resType 2032 = .utc)
        std::vector<uint8_t> sav(160, 0u);
        std::memcpy(sav.data(), "SAV V1.0", 8);
        PutU32LE(sav.data() + 16, 2u);   // entryCount = 2
        PutU32LE(sav.data() + 24, 160u); // offKeyList = 160 (2 * 24 = 48B)
        PutU32LE(sav.data() + 28, 208u); // offResList = 208 (2 * 8 = 16B -> data @ 224)
        for (int i = 0; i < 2; ++i) {
            std::vector<uint8_t> k(24, 0u);
            std::memcpy(k.data(), "hero", 4);
            PutU32LE(k.data() + 16, static_cast<uint32_t>(i));
            PutU16LE(k.data() + 20, 2027u); // .utc
            sav.insert(sav.end(), k.begin(), k.end());
        }
        AppendU32LE(sav, 224u); AppendU32LE(sav, 3u);
        AppendU32LE(sav, 227u); AppendU32LE(sav, 3u);
        sav.insert(sav.end(), { '1','1','1','2','2','2' });

        const std::wstring savPath = writeBytes(L"quicksave.sav", sav);
        ArchiveSummaryInfo savInfo;
        std::vector<uint8_t> savA, savB;
        tc.Record(ArchiveReaders::InspectArchiveFile(savPath, savInfo) &&
                  savInfo.formatName.find(L".sav") != std::wstring::npos &&
                  FindArcEntry(savInfo, L"hero.utc") != nullptr &&
                  FindArcEntry(savInfo, L"hero_1.utc") != nullptr &&
                  ArchiveReaders::ExtractSingleEntryToMemory(savPath, L"hero_1.utc", savB) &&
                  savB.size() == 3u && savB[0] == '2',
                  L"Stage15.Archives.BioWareErf_SavMagicAndDuplicateDisambiguation");
    }

    const uint64_t guardAfter = ReaderGuard::StoppedCount();
    tc.Record(guardAfter == guardBefore, L"Stage15.Archives.RetroEngine_ZeroReaderFaults");

    for (const auto& f : createdFiles) DeleteFileW(f.c_str());
    RemoveDirectoryW(workDir.c_str());
    RunFormatTestsArchivesPkgMiddleware(tc);
}

} // namespace Explorer2::SelfTestSuite
