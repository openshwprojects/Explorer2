// FormatTestsImagesHomeCompMobile.cpp — Stage 15 self-tests for Fox Engine FTEX, PlayStation 4 GNF,
// Atari ST NEOchrome, MSX SCREEN 2 SC2, C64 Art Studio OCP, GEM Raster, MacPaint PNTG,
// Symbian EPOC MBM, PalmOS TBMP, and Nokia Logo Manager NLM image decoders.
#include "SelfTestCommon.h"
#include "TestBytes.h"
#include "Types.h"
#include "ImageFormatLoader.h"
#include "ReaderGuard.h"

#include <cstdint>
#include <cstring>
#include <vector>

namespace Explorer2::SelfTestSuite {

namespace {

void AssertImgRejected(TestCounter& tc, const wchar_t* name, const std::vector<uint8_t>& buf, const wchar_t* ext) {
    ExtendedImageInfo bad;
    const bool ok = ImageFormatLoader::DecodeImageMemory(buf.data(), buf.size(), ext, 0, bad);
    tc.Record(!ok && !bad.valid && bad.bgraPixels.empty(), name,
              ok ? L"unexpectedly accepted malformed image" : L"rejected cleanly");
}

} // namespace

void RunFormatTestsImagesHomeCompMobile(TestCounter& tc) {
    using namespace TestBytes;
    const uint64_t guardBefore = ReaderGuard::StoppedCount();

    // 1. Konami Fox Engine Texture (.ftex): 2x2 RGBA8 raw mip + corrupt offset rejection
    {
        std::vector<uint8_t> ftex(80, 0u);
        std::memcpy(ftex.data(), "FTEX", 4);
        PutF32LE(ftex.data() + 4, 2.03f);
        PutU16LE(ftex.data() + 8, 0u);   // pixFmt = 0 (RGBA8)
        PutU16LE(ftex.data() + 10, 2u);  // width = 2
        PutU16LE(ftex.data() + 12, 2u);  // height = 2
        ftex[16] = 1u;                   // mipCount = 1
        PutU32LE(ftex.data() + 64, 80u); // mipOff = 80
        PutU32LE(ftex.data() + 68, 16u); // uncompSz = 16
        PutU32LE(ftex.data() + 72, 16u); // compSz = 16
        PutU16LE(ftex.data() + 78, 0u);  // chunkCnt = 0
        for (int i = 0; i < 4; ++i) {
            ftex.push_back(200u); ftex.push_back(100u); ftex.push_back(50u); ftex.push_back(255u);
        }

        ExtendedImageInfo info;
        bool ok = ImageFormatLoader::DecodeImageMemory(ftex.data(), ftex.size(), L".ftex", 0, info);
        tc.Record(ok && ImageFormatLoader::IsExtendedImageExtension(L".ftex") &&
                  info.valid && info.width == 2 && info.height == 2 &&
                  info.bgraPixels.size() == 16u && info.bgraPixels[2] == 200u,
                  L"Stage15.Images.FoxEngineFtex_ValidRgba8");

        auto bad = ftex;
        PutU32LE(bad.data() + 64, 0xFFFFFFF0u); // out-of-bounds mip offset
        AssertImgRejected(tc, L"Stage15.Images.FoxEngineFtex_RejectOobMipOffset", bad, L".ftex");
    }

    // 2. Sony PlayStation 4 Gnm Texture (.gnf): 8x8 Gnm micro-tiled RGBA8 + bad contentsSize rejection
    {
        std::vector<uint8_t> gnf(8u + 40u, 0u);
        std::memcpy(gnf.data(), "GNF ", 4);
        PutU32LE(gnf.data() + 4, 40u); // contentsSize = 40 -> surface @ +48
        gnf[8] = 2u; // version = 2
        gnf[9] = 1u; // numTextures = 1
        const uint64_t w0 = (uint64_t(0x0Au) << 38); // dataFmt = 0x0A (RGBA8)
        const uint64_t w1 = uint64_t(8u - 1u) | (uint64_t(8u - 1u) << 14) | (uint64_t(13u) << 56); // 8x8 micro-tiled
        const uint64_t w2 = uint64_t(8u - 1u);
        PutU64LE(gnf.data() + 16, w0);
        PutU64LE(gnf.data() + 24, w1);
        PutU64LE(gnf.data() + 32, w2);
        for (int i = 0; i < 64; ++i) {
            gnf.push_back(static_cast<uint8_t>(i * 3u));
            gnf.push_back(120u);
            gnf.push_back(240u);
            gnf.push_back(255u);
        }

        ExtendedImageInfo info;
        bool ok = ImageFormatLoader::DecodeImageMemory(gnf.data(), gnf.size(), L".gnf", 0, info);
        tc.Record(ok && ImageFormatLoader::IsExtendedImageExtension(L".gnf") &&
                  info.valid && info.width == 8 && info.height == 8 && info.bgraPixels.size() == 256u,
                  L"Stage15.Images.Ps4Gnf_MicroTiled8x8Rgba8");

        auto bad = gnf;
        PutU32LE(bad.data() + 4, 50000u);
        AssertImgRejected(tc, L"Stage15.Images.Ps4Gnf_RejectTruncatedContents", bad, L".gnf");
    }

    // 3. Atari ST NEOchrome (.neo): 32,128-byte 320x200 4-bitplane low-res + invalid palette bits rejection
    {
        std::vector<uint8_t> neo(32128u, 0u);
        PutU16BE(neo.data() + 0, 0u);      // flag = 0
        PutU16BE(neo.data() + 2, 0u);      // res = 0 (320x200x4)
        PutU16BE(neo.data() + 4, 0x0700u); // pal[0] = bright red
        PutU16BE(neo.data() + 6, 0x0070u); // pal[1] = bright green
        PutU16BE(neo.data() + 128, 0x8000u); // pixel 0 has plane 0 bit set -> pal[1] green!

        ExtendedImageInfo info;
        bool ok = ImageFormatLoader::DecodeImageMemory(neo.data(), neo.size(), L".neo", 0, info);
        tc.Record(ok && info.valid && info.width == 320 && info.height == 200 &&
                  info.bgraPixels[1] == 255u && info.bgraPixels[2] == 0u,
                  L"Stage15.Images.AtariStNeo_Valid4PlaneLowRes");

        auto bad = neo;
        PutU16BE(bad.data() + 4, 0xF700u); // invalid upper 4 bits in Atari ST palette word
        AssertImgRejected(tc, L"Stage15.Images.AtariStNeo_RejectInvalidPaletteWord", bad, L".neo");
    }

    // 4. MSX / MSX2 SCREEN 2 (.sc2): BSAVE 0xFE header + 256x192 Graphic 2 VRAM
    {
        std::vector<uint8_t> sc2(7u + 0x3800u, 0u);
        sc2[0] = 0xFEu;
        PutU16LE(sc2.data() + 1, 0x0000u);
        PutU16LE(sc2.data() + 3, 0x37FFu);
        PutU16LE(sc2.data() + 5, 0x0000u);
        sc2[7u + 0x1800u] = 1u;     // tile (0,0) uses char 1
        sc2[7u + 8u]      = 0xFFu;  // char 1 row 0 all foreground bits
        sc2[7u + 0x2008u] = 0xF1u;  // fg = 15 (white), bg = 1 (black)

        ExtendedImageInfo info;
        bool ok = ImageFormatLoader::DecodeImageMemory(sc2.data(), sc2.size(), L".sc2", 0, info);
        tc.Record(ok && info.valid && info.width == 256 && info.height == 192 &&
                  info.bgraPixels[0] == 255u && info.bgraPixels[1] == 255u && info.bgraPixels[2] == 255u,
                  L"Stage15.Images.MsxSc2_ValidGraphic2Vram");

        auto bad = sc2;
        bad[0] = 0xFDu; // wrong BSAVE magic
        AssertImgRejected(tc, L"Stage15.Images.MsxSc2_RejectWrongBsaveMagic", bad, L".sc2");
    }

    // 5. Commodore 64 OCP Art Studio (.ocp): 9002-byte hires & wrong PRG load address rejection
    {
        std::vector<uint8_t> ocp(9002u, 0u);
        PutU16LE(ocp.data(), 0x2000u); // PRG load address 0x2000
        ocp[2]    = 0xFFu;             // cell (0,0) row 0 all foreground
        ocp[8002] = 0x10u;             // fg = 1 (White), bg = 0 (Black)

        ExtendedImageInfo info;
        bool ok = ImageFormatLoader::DecodeImageMemory(ocp.data(), ocp.size(), L".ocp", 0, info);
        tc.Record(ok && info.valid && info.width == 320 && info.height == 200 &&
                  info.bgraPixels[0] == 255u,
                  L"Stage15.Images.C64ArtStudioOcp_ValidHires");

        auto bad = ocp;
        PutU16LE(bad.data(), 0x0801u); // BASIC PRG, not 0x2000 Art Studio
        AssertImgRejected(tc, L"Stage15.Images.C64ArtStudioOcp_RejectWrongLoadAddr", bad, L".ocp");
    }

    // 6. Digital Research GEM VDI Raster (.gem): 16x2 1-plane RLE with vertical repeat
    {
        std::vector<uint8_t> gem;
        AppendU16BE(gem, 1u);  // version = 1
        AppendU16BE(gem, 8u);  // hdrWords = 8 (16 bytes)
        AppendU16BE(gem, 1u);  // planes = 1
        AppendU16BE(gem, 1u);  // patLen = 1
        AppendU16BE(gem, 85u); // pixelW um
        AppendU16BE(gem, 85u); // pixelH um
        AppendU16BE(gem, 16u); // width = 16 (2 bytes per scanline)
        AppendU16BE(gem, 2u);  // height = 2
        // Vertical repeat prefix: 00 00 FF 02 (repeat decoded scanline twice), then solid black run 0x82 (2 bytes of 0xFF -> ink)
        gem.insert(gem.end(), { 0x00u, 0x00u, 0xFFu, 0x02u, 0x82u });

        ExtendedImageInfo info;
        bool ok = ImageFormatLoader::DecodeImageMemory(gem.data(), gem.size(), L".gem", 0, info);
        tc.Record(ok && info.valid && info.width == 16 && info.height == 2 &&
                  info.bgraPixels.size() == 128u && info.bgraPixels[0] == 0u,
                  L"Stage15.Images.GemRaster_ValidVrepAndSolidRun");

        std::vector<uint8_t> badGem(16u, 0u); // header only, truncated body
        PutU16BE(badGem.data() + 0, 1u);
        PutU16BE(badGem.data() + 2, 8u);
        PutU16BE(badGem.data() + 4, 1u);
        PutU16BE(badGem.data() + 6, 1u);
        PutU16BE(badGem.data() + 12, 16u);
        PutU16BE(badGem.data() + 14, 2u);
        AssertImgRejected(tc, L"Stage15.Images.GemRaster_RejectTruncatedScanlines", badGem, L".gem");
    }

    // 7. Apple MacPaint (.pntg): 512-byte header + 720 PackBits scanlines (576x720)
    {
        std::vector<uint8_t> pntg(512u, 0u);
        PutU32BE(pntg.data(), 2u); // version 2
        // Each of the 720 rows is 72 bytes -> PackBits (-71 == 0xB9, byte 0x00) repeats 0x00 72 times!
        for (int y = 0; y < 720; ++y) {
            pntg.push_back(0xB9u); // 257 - 185 = 72 repeats
            pntg.push_back(0x00u); // white paper
        }
        ExtendedImageInfo info;
        bool ok = ImageFormatLoader::DecodeImageMemory(pntg.data(), pntg.size(), L".pntg", 0, info);
        tc.Record(ok && info.valid && info.width == 576 && info.height == 720 &&
                  info.bgraPixels[0] == 255u,
                  L"Stage15.Images.MacPaintPntg_ValidPackBits");

        auto bad = pntg;
        bad[400] = 0xFFu; // non-zero reserved header byte
        AssertImgRejected(tc, L"Stage15.Images.MacPaintPntg_RejectDirtyReservedHeader", bad, L".pntg");
    }

    // 8. Symbian EPOC32 Multi-Bitmap (.mbm): 2x2 24-bpp ByteRLE compressed bitmap
    {
        std::vector<uint8_t> mbm(20u, 0u);
        PutU32LE(mbm.data() + 0, 0x10000037u);
        PutU32LE(mbm.data() + 4, 0x10000042u);
        // SEpocBitmapHeader at +20 (40 bytes), followed by 2 rows * 8 bytes/row (2*24bpp = 6B -> 8B 4-byte aligned = 16B)
        // ByteRLE: code = 15 (repeat next byte 16 times), val = 0x80 -> 2 bytes!
        const uint32_t bmpOff = 20u;
        const uint32_t bmpTot = 40u + 2u;
        const uint32_t trlOff = bmpOff + bmpTot; // 62
        PutU32LE(mbm.data() + 16, trlOff);
        std::vector<uint8_t> bh(40u, 0u);
        PutU32LE(bh.data() + 0, bmpTot);
        PutU32LE(bh.data() + 4, 40u);
        PutI32LE(bh.data() + 8, 2);   // width = 2
        PutI32LE(bh.data() + 12, 2);  // height = 2
        PutU32LE(bh.data() + 24, 24u);// 24 bpp
        PutU32LE(bh.data() + 28, 1u); // color
        PutU32LE(bh.data() + 36, 1u); // ByteRLE
        mbm.insert(mbm.end(), bh.begin(), bh.end());
        mbm.push_back(15u);
        mbm.push_back(0x80u);
        AppendI32LE(mbm, 1);      // 1 bitmap in trailer
        AppendU32LE(mbm, bmpOff); // offset 20

        ExtendedImageInfo info;
        bool ok = ImageFormatLoader::DecodeImageMemory(mbm.data(), mbm.size(), L".mbm", 0, info);
        tc.Record(ok && info.valid && info.width == 2 && info.height == 2 && info.bgraPixels[0] == 0x80u,
                  L"Stage15.Images.SymbianMbm_ValidByteRle24Bpp");

        auto bad = mbm;
        PutU32LE(bad.data() + 4, 0xDEADBEEFu);
        AssertImgRejected(tc, L"Stage15.Images.SymbianMbm_RejectBadUid2", bad, L".mbm");
    }

    // 9. PalmOS BitmapType (.tbmp): v2 8-bpp custom 2-entry palette uncompressed
    {
        std::vector<uint8_t> tbmp(16u, 0u);
        PutU16BE(tbmp.data() + 0, 2u);      // width = 2
        PutU16BE(tbmp.data() + 2, 2u);      // height = 2
        PutU16BE(tbmp.data() + 4, 2u);      // rowBytes = 2 (even!)
        PutU16BE(tbmp.data() + 6, 0x4000u); // hasColorTable
        tbmp[8] = 8u;                       // pixelSize = 8
        tbmp[9] = 2u;                       // version = 2
        AppendU16BE(tbmp, 2u);              // 2 palette entries
        tbmp.insert(tbmp.end(), { 0u, 10u, 20u, 250u }); // idx 0 = (10,20,250)
        tbmp.insert(tbmp.end(), { 1u, 240u, 50u, 30u }); // idx 1 = (240,50,30)
        tbmp.insert(tbmp.end(), { 0u, 1u, 1u, 0u });     // 2x2 pixels

        ExtendedImageInfo info;
        bool ok = ImageFormatLoader::DecodeImageMemory(tbmp.data(), tbmp.size(), L".tbmp", 0, info);
        tc.Record(ok && info.valid && info.width == 2 && info.height == 2 &&
                  info.bgraPixels[0] == 250u && info.bgraPixels[6] == 240u,
                  L"Stage15.Images.PalmOsTbmp_ValidV2ColorTable");

        auto bad = tbmp;
        PutU16BE(bad.data() + 4, 3u); // odd rowBytes is illegal in PalmOS BitmapType!
        AssertImgRejected(tc, L"Stage15.Images.PalmOsTbmp_RejectOddRowBytes", bad, L".tbmp");
    }

    // 10. Nokia Logo Manager (.nlm): 72x14 Operator Logo monochrome LCD bitmap
    {
        std::vector<uint8_t> nlm = { 'N','L','M',' ', 1u, 0u, 0u, 72u, 14u, 1u };
        nlm.resize(10u + 9u * 14u, 0xAAu);

        ExtendedImageInfo info;
        bool ok = ImageFormatLoader::DecodeImageMemory(nlm.data(), nlm.size(), L".nlm", 0, info);
        tc.Record(ok && info.valid && info.width == 72 && info.height == 14 &&
                  info.formatName.find(L"Operator") != std::wstring::npos,
                  L"Stage15.Images.NokiaNlm_ValidOperatorLogo");

        auto bad = nlm;
        bad[9] = 0u; // fixedOne marker must be 1
        AssertImgRejected(tc, L"Stage15.Images.NokiaNlm_RejectInvalidMarker", bad, L".nlm");
    }

    tc.Record(ReaderGuard::StoppedCount() == guardBefore, L"Stage15.Images.HomeCompMobile_ZeroReaderFaults");
}

} // namespace Explorer2::SelfTestSuite
