// FormatTestsImagesRasterHdr.cpp: Stage 15 self-tests covering improved raster, Netpbm/PAM/PFM,
// Radiance HDR, Sun Raster, QOI, XBM, WBMP, Farbfeld, GIMP Pattern, CTXR DXT, WAL v3, Embroidery, and LUT loaders.
#include "SelfTestCommon.h"
#include "Types.h"
#include "ImageFormatLoader.h"
#include "PathUtils.h"
#include "ReaderGuard.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace Explorer2::SelfTestSuite {

void RunFormatTestsImagesHomeCompMobile(TestCounter& tc);

namespace {

uint64_t HashImgPixels(const std::vector<uint8_t>& bytes) {
    uint64_t h = 14695981039346656037ull;
    for (uint8_t b : bytes) {
        h ^= static_cast<uint64_t>(b);
        h *= 1099511628211ull;
    }
    return h;
}

void WrU16LE(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void WrU16BE(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    b.push_back(static_cast<uint8_t>(v & 0xFFu));
}

void WrU32LE(std::vector<uint8_t>& b, uint32_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

void WrU32BE(std::vector<uint8_t>& b, uint32_t v) {
    b.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    b.push_back(static_cast<uint8_t>(v & 0xFFu));
}

void WrF32LE(std::vector<uint8_t>& b, float f) {
    uint32_t u = 0;
    std::memcpy(&u, &f, 4);
    WrU32LE(b, u);
}

void AssertRejected(TestCounter& tc, const wchar_t* name, const uint8_t* data, size_t size, const wchar_t* ext) {
    ExtendedImageInfo bad;
    const bool ok = ImageFormatLoader::DecodeImageMemory(data, size, ext, 0, bad);
    tc.Record(!ok && !bad.valid && bad.bgraPixels.empty(), name,
              ok ? L"unexpectedly accepted malformed input" : L"rejected cleanly");
}

} // namespace

void RunFormatTestsImagesRasterHdr(TestCounter& tc) {
    const uint64_t guardBefore = ReaderGuard::StoppedCount();

    // 1. WBMP (.wbmp): WAP-190 extension header + varint + trailing garbage rejection
    {
        // FixHeaderField = 0x80 (Ext header Type 00), 1 ext byte (0x04), width=8, height=2, rows=0xAA, 0x55
        std::vector<uint8_t> wbmpExt = { 0x00, 0x80, 0x04, 0x08, 0x02, 0xAA, 0x55 };
        ExtendedImageInfo info;
        bool ok = ImageFormatLoader::DecodeImageMemory(wbmpExt.data(), wbmpExt.size(), L".wbmp", 0, info);
        tc.Record(ok && info.valid && info.width == 8 && info.height == 2 &&
                  info.origWidth == 8 && info.origHeight == 2 &&
                  info.bgraPixels[0] == 255u && info.bgraPixels[4] == 0u,
                  L"Stage15.Images.WBMP_ExtensionHeaderAndOrigDims");

        std::vector<uint8_t> badVarint = { 0x00, 0x00, 0x81, 0x81, 0x81, 0x81, 0x81, 0x01 };
        AssertRejected(tc, L"Stage15.Images.WBMP_RejectUnterminatedVarint", badVarint.data(), badVarint.size(), L".wbmp");

        std::vector<uint8_t> trailingGarbage(256, 0xCCu);
        trailingGarbage[0] = 0; trailingGarbage[1] = 0; trailingGarbage[2] = 1; trailingGarbage[3] = 1;
        AssertRejected(tc, L"Stage15.Images.WBMP_RejectHugeTrailingGarbage", trailingGarbage.data(), trailingGarbage.size(), L".wbmp");
    }

    // 2. Farbfeld (.ff): 16-bit rounding (v16 + 128) / 257 & premultiplied alpha
    {
        std::vector<uint8_t> ff = { 'f','a','r','b','f','e','l','d' };
        WrU32BE(ff, 2); WrU32BE(ff, 1);
        // Pixel 0: R=0x00FF (->1), G=0x8080 (->128), B=0xFFFF (->255), A=0xFFFF (->255)
        WrU16BE(ff, 0x00FFu); WrU16BE(ff, 0x8080u); WrU16BE(ff, 0xFFFFu); WrU16BE(ff, 0xFFFFu);
        // Pixel 1: R=0xFFFF (->255), G=0, B=0, A=0x8080 (->128 => premul R=128)
        WrU16BE(ff, 0xFFFFu); WrU16BE(ff, 0x0000u); WrU16BE(ff, 0x0000u); WrU16BE(ff, 0x8080u);

        ExtendedImageInfo info;
        bool ok = ImageFormatLoader::DecodeImageMemory(ff.data(), ff.size(), L".ff", 0, info);
        tc.Record(ok && info.valid && info.origWidth == 2 && info.origHeight == 1 &&
                  info.bgraPixels[0] == 255u && info.bgraPixels[1] == 128u && info.bgraPixels[2] == 1u &&
                  info.bgraPixels[6] == 128u && info.bgraPixels[7] == 128u,
                  L"Stage15.Images.Farbfeld_16BitRoundingAndPremul");
        AssertRejected(tc, L"Stage15.Images.Farbfeld_RejectTruncated", ff.data(), ff.size() - 4u, L".ff");
    }

    // 3. PAM (.pam): Header comments + CMYK TUPLTYPE conversion + MAXVAL bounds
    {
        std::string pamHdr =
            "P7\n"
            "# CMYK test header comment\n"
            "WIDTH 2 # inline comment\n"
            "HEIGHT 1\n"
            "DEPTH 4\n"
            "MAXVAL 255\n"
            "TUPLTYPE CMYK\n"
            "ENDHDR\n";
        std::vector<uint8_t> pam(pamHdr.begin(), pamHdr.end());
        // Pixel 0: C=0, M=255, Y=255, K=0 => pure Red (R=255, G=0, B=0, A=255)
        pam.insert(pam.end(), { 0u, 255u, 255u, 0u,  255u, 0u, 255u, 0u });
        ExtendedImageInfo info;
        bool ok = ImageFormatLoader::DecodeImageMemory(pam.data(), pam.size(), L".pam", 0, info);
        tc.Record(ok && info.valid && info.origWidth == 2 && info.origHeight == 1 &&
                  info.bgraPixels[0] == 0u && info.bgraPixels[1] == 0u &&
                  info.bgraPixels[2] == 255u && info.bgraPixels[3] == 255u &&
                  info.formatName.find(L"CMYK") != std::wstring::npos,
                  L"Stage15.Images.PAM_CommentsAndCmykTupleType");

        std::string badPam = "P7\nWIDTH 2\nHEIGHT 2\nDEPTH 3\nMAXVAL 70000\nENDHDR\n123456789012";
        AssertRejected(tc, L"Stage15.Images.PAM_RejectOverMaxval",
                       reinterpret_cast<const uint8_t*>(badPam.data()), badPam.size(), L".pam");
    }

    // 4. PFM (.pfm): PF4 4-channel float RGBA + |scale| exposure multiplier
    {
        std::string hdrA = "PF4\n2 1\n-0.5\n";
        std::string hdrB = "PF4\n2 1\n-4.0\n";
        std::vector<uint8_t> pfmA(hdrA.begin(), hdrA.end()), pfmB(hdrB.begin(), hdrB.end());
        for (int i = 0; i < 2; ++i) {
            WrF32LE(pfmA, 0.5f); WrF32LE(pfmA, 0.2f); WrF32LE(pfmA, 0.1f); WrF32LE(pfmA, 1.0f);
            WrF32LE(pfmB, 0.5f); WrF32LE(pfmB, 0.2f); WrF32LE(pfmB, 0.1f); WrF32LE(pfmB, 1.0f);
        }
        ExtendedImageInfo iA, iB;
        bool okA = ImageFormatLoader::DecodeImageMemory(pfmA.data(), pfmA.size(), L".pfm", 0, iA);
        bool okB = ImageFormatLoader::DecodeImageMemory(pfmB.data(), pfmB.size(), L".pfm", 0, iB);
        tc.Record(okA && okB && iA.channels == 4 && iA.origWidth == 2 &&
                  iB.bgraPixels[2] > iA.bgraPixels[2],
                  L"Stage15.Images.PFM_Pf4RgbaAndScaleExposure");
        AssertRejected(tc, L"Stage15.Images.PFM_RejectTruncatedFloats", pfmA.data(), pfmA.size() - 8u, L".pfm");
    }

    // 5. XBM (.xbm): C comments + X10 short bit array + non-NUL-terminated buffer safety
    {
        const std::string xbmSrc =
            "/* X10 icon comment */\n"
            "#define icon_width 16 // width comment\n"
            "#define icon_height 2\n"
            "static unsigned short icon_bits[] = { 0xFF01, 0x0080 };";
        // Copy into exact-sized vector with NO trailing NUL
        std::vector<uint8_t> rawXbm(xbmSrc.begin(), xbmSrc.end());
        ExtendedImageInfo info;
        bool ok = ImageFormatLoader::DecodeImageMemory(rawXbm.data(), rawXbm.size(), L".xbm", 0, info);
        tc.Record(ok && info.valid && info.width == 16 && info.height == 2 &&
                  info.origWidth == 16 && info.bgraPixels[0] == 20u && info.bgraPixels[4] == 248u &&
                  info.bgraPixels[8 * 4] == 20u,
                  L"Stage15.Images.XBM_CommentsX10ShortAndNoNulOob");

        const std::string truncXbm = "#define a_width 16\n#define a_height 4\nstatic char a_bits[] = { 0xFF };";
        AssertRejected(tc, L"Stage15.Images.XBM_RejectTruncatedBits",
                       reinterpret_cast<const uint8_t*>(truncXbm.data()), truncXbm.size(), L".xbm");
    }

    // 6. Netpbm (.pbm / .ppm): Packed P1 bits without spaces + strict truncation rejection
    {
        const std::string p1Packed = "P1\n# packed bits\n8 2\n10100101\n01011010\n";
        ExtendedImageInfo info;
        bool ok = ImageFormatLoader::DecodeImageMemory(
            reinterpret_cast<const uint8_t*>(p1Packed.data()), p1Packed.size(), L".pbm", 0, info);
        tc.Record(ok && info.valid && info.width == 8 && info.height == 2 &&
                  info.origWidth == 8 && info.bgraPixels[0] == 0u && info.bgraPixels[4] == 255u &&
                  info.bgraPixels[8 * 4] == 255u && info.bgraPixels[9 * 4] == 0u,
                  L"Stage15.Images.Netpbm_PackedP1BitsAndOrigDims");

        const std::string truncP6 = "P6\n4 4\n255\nABC";
        AssertRejected(tc, L"Stage15.Images.Netpbm_RejectTruncatedP6",
                       reinterpret_cast<const uint8_t*>(truncP6.data()), truncP6.size(), L".ppm");
    }

    // 7. Radiance HDR (.hdr): XYZE format + +Y orientation + old-style RLE + truncation rejection
    {
        std::string hdr = "#?RADIANCE\nFORMAT=32-bit_rle_xyze\nEXPOSURE=0.5\n\n+Y 2 +X 4\n";
        std::vector<uint8_t> raw(hdr.begin(), hdr.end());
        // Row 0 (bottom due to +Y): pixel + old-RLE repeat of 3 more pixels => 4 pixels
        raw.insert(raw.end(), { 140u, 120u, 80u, 129u,  1u, 1u, 1u, 3u });
        // Row 1 (top due to +Y): 4 distinct pixels
        for (int i = 0; i < 4; ++i) raw.insert(raw.end(), { 60u, 150u, 40u, 128u });

        ExtendedImageInfo info;
        bool ok = ImageFormatLoader::DecodeImageMemory(raw.data(), raw.size(), L".hdr", 0, info);
        tc.Record(ok && info.valid && info.width == 4 && info.height == 2 &&
                  info.origWidth == 4 && info.formatName.find(L"XYZE") != std::wstring::npos,
                  L"Stage15.Images.RadianceHDR_XyzeExposureOldRleAndPlusY");
        AssertRejected(tc, L"Stage15.Images.RadianceHDR_RejectTruncatedScanline",
                       raw.data(), raw.size() - 8u, L".hdr");
    }

    // 8. Sun Rasterfile (.ras): 4-bpp RMT_RAW palette + 32-bit mapLen overflow rejection
    {
        std::vector<uint8_t> ras;
        WrU32BE(ras, 0x59A66A95u);
        WrU32BE(ras, 4u);  // width = 4
        WrU32BE(ras, 2u);  // height = 2
        WrU32BE(ras, 4u);  // depth = 4-bpp
        WrU32BE(ras, 4u);  // length
        WrU32BE(ras, 1u);  // RT_STANDARD
        WrU32BE(ras, 2u);  // RMT_RAW (interleaved RGB)
        WrU32BE(ras, 6u);  // 2 colors * 3 bytes
        ras.insert(ras.end(), { 250u, 20u, 10u,  10u, 220u, 240u }); // Cmap[0]=Red, Cmap[1]=Cyan
        ras.insert(ras.end(), { 0x01u, 0x01u,  0x10u, 0x10u });      // 2 rows (2 bytes/row, 16-bit aligned)

        ExtendedImageInfo info;
        bool ok = ImageFormatLoader::DecodeImageMemory(ras.data(), ras.size(), L".ras", 0, info);
        tc.Record(ok && info.valid && info.width == 4 && info.height == 2 &&
                  info.origWidth == 4 && info.bgraPixels[2] == 250u && info.bgraPixels[4 + 1] == 220u,
                  L"Stage15.Images.SunRaster_4BppRawPalette");

        std::vector<uint8_t> ovfRas = ras;
        ovfRas[28] = 0xFFu; ovfRas[29] = 0xFFu; ovfRas[30] = 0xFFu; ovfRas[31] = 0xFCu;
        AssertRejected(tc, L"Stage15.Images.SunRaster_RejectMapLenOverflow", ovfRas.data(), ovfRas.size(), L".ras");
    }

    // 9. QOI (.qoi): Valid stream + end-marker / colorspace / truncation rejection
    {
        std::vector<uint8_t> qoi = { 'q','o','i','f' };
        WrU32BE(qoi, 2u); WrU32BE(qoi, 2u);
        qoi.push_back(4u); // RGBA
        qoi.push_back(0u); // sRGB
        qoi.insert(qoi.end(), { 0xFFu, 220u, 100u, 40u, 255u }); // QOI_OP_RGBA (px 0)
        qoi.push_back(0xC2u);                                    // QOI_OP_RUN of 3 pixels (px 1..3)
        qoi.insert(qoi.end(), { 0,0,0,0,0,0,0,1 });              // 8-byte end marker

        ExtendedImageInfo info;
        bool ok = ImageFormatLoader::DecodeImageMemory(qoi.data(), qoi.size(), L".qoi", 0, info);
        tc.Record(ok && info.valid && info.origWidth == 2 && info.origHeight == 2 &&
                  info.bgraPixels[2] == 220u && info.bgraPixels[12 + 2] == 220u,
                  L"Stage15.Images.QOI_ValidStreamAndOrigDims");

        std::vector<uint8_t> badCs = qoi;
        badCs[13] = 5u; // Invalid colorspace
        AssertRejected(tc, L"Stage15.Images.QOI_RejectInvalidColorspace", badCs.data(), badCs.size(), L".qoi");

        std::vector<uint8_t> badEnd = qoi;
        badEnd.back() = 0u;
        AssertRejected(tc, L"Stage15.Images.QOI_RejectMissingEndMarker", badEnd.data(), badEnd.size(), L".qoi");
    }

    // 10. GIMP Pattern (.pat): GPAT v1 UTF-8 pattern name + hdrSize 32-bit overflow rejection
    {
        const std::string pName = "Cedar Grain";
        std::vector<uint8_t> gpat;
        WrU32BE(gpat, static_cast<uint32_t>(24u + pName.size() + 1u));
        WrU32BE(gpat, 1u); // version 1
        WrU32BE(gpat, 2u); // pw = 2
        WrU32BE(gpat, 2u); // ph = 2
        WrU32BE(gpat, 3u); // RGB
        gpat.insert(gpat.end(), { 'G','P','A','T' });
        gpat.insert(gpat.end(), pName.begin(), pName.end());
        gpat.push_back(0u);
        for (int i = 0; i < 4; ++i) gpat.insert(gpat.end(), { 180u, 110u, 60u });

        ExtendedImageInfo info;
        bool ok = ImageFormatLoader::DecodeImageMemory(gpat.data(), gpat.size(), L".pat", 0, info);
        tc.Record(ok && info.valid && info.origWidth == 2 && info.width == 4 &&
                  info.formatName.find(L"Cedar Grain") != std::wstring::npos,
                  L"Stage15.Images.GimpPAT_PatternNameAndOrigDims");

        std::vector<uint8_t> ovfPat = gpat;
        ovfPat[0] = 0xFFu; ovfPat[1] = 0xFFu; ovfPat[2] = 0xFFu; ovfPat[3] = 0xF8u;
        AssertRejected(tc, L"Stage15.Images.GimpPAT_RejectHdrSizeOverflow", ovfPat.data(), ovfPat.size(), L".pat");
    }

    // 11. Konami CTXR (.ctxr): DXT1 / BC1 & DXT5 / BC3 compressed mip0 support
    {
        std::vector<uint8_t> ctxrBc1(0x84u + 8u, 0u);
        std::memcpy(ctxrBc1.data(), "TXRC", 4);
        ctxrBc1[0x07] = 7u; ctxrBc1[0x09] = 4u; ctxrBc1[0x0B] = 4u; ctxrBc1[0x0D] = 1u;
        ctxrBc1[0x0F] = 6u; // DXT1
        ctxrBc1[0x26] = 1u; ctxrBc1[0x83] = 8u;
        // Solid red RGB565 (0xF800) BC1 block
        ctxrBc1[0x84] = 0x00u; ctxrBc1[0x85] = 0xF8u; ctxrBc1[0x86] = 0x00u; ctxrBc1[0x87] = 0xF8u;

        ExtendedImageInfo info;
        bool ok = ImageFormatLoader::DecodeImageMemory(ctxrBc1.data(), ctxrBc1.size(), L".ctxr", 0, info);
        tc.Record(ok && info.valid && info.width == 4 && info.height == 4 &&
                  info.bgraPixels[2] >= 248u && info.bgraPixels[0] == 0u &&
                  info.formatName.find(L"DXT1") != std::wstring::npos,
                  L"Stage15.Images.KonamiCTXR_Bc1Dxt1Decode");
    }

    // 12. Daikatana WAL v3 (.wal): Embedded 768-byte RGB palette + Quake II sub-mip overflow rejection
    {
        std::vector<uint8_t> dkWal(892u + 64u, 0u);
        std::memcpy(dkWal.data(), "e1m1_neon", 9);
        dkWal[32] = 3u;  // version = 3
        dkWal[36] = 8u;  // width = 8
        dkWal[40] = 8u;  // height = 8
        dkWal[44] = 0x7Cu; dkWal[45] = 0x03u; // off0 = 892 (0x37C)
        // Custom palette entry 7 = (12, 234, 98)
        dkWal[124u + 7u * 3u + 0u] = 12u;
        dkWal[124u + 7u * 3u + 1u] = 234u;
        dkWal[124u + 7u * 3u + 2u] = 98u;
        std::fill(dkWal.begin() + 892u, dkWal.end(), 7u);

        ExtendedImageInfo info;
        bool ok = ImageFormatLoader::DecodeImageMemory(dkWal.data(), dkWal.size(), L".wal", 0, info);
        tc.Record(ok && info.valid && info.width == 8 && info.height == 8 &&
                  info.bgraPixels[0] == 98u && info.bgraPixels[1] == 234u && info.bgraPixels[2] == 12u,
                  L"Stage15.Images.Quake2WAL_DaikatanaV3EmbeddedPalette");

        std::vector<uint8_t> badQ2Wal(164u, 0u);
        badQ2Wal[32] = 8u; badQ2Wal[36] = 8u; badQ2Wal[40] = 100u;
        badQ2Wal[44] = 0xFCu; badQ2Wal[45] = 0xFFu; badQ2Wal[46] = 0xFFu; badQ2Wal[47] = 0xFFu; // off1 = 0xFFFFFFFC
        AssertRejected(tc, L"Stage15.Images.Quake2WAL_RejectSubMipOverflow", badQ2Wal.data(), badQ2Wal.size(), L".wal");
    }

    // 13 & 14. Tajima DST (.dst) & Brother PES (.pes): Design labels, Brother 65-color PEC palette & overflow safety
    {
        std::vector<uint8_t> dst(512u, ' ');
        std::memcpy(dst.data(), "LA:ROSE_CREST\rST:4\rCO:0\r", 24);
        dst[511] = 0x1Au;
        dst.insert(dst.end(), { 0x00u, 0x00u, 0x43u }); // Sequin mode toggle
        dst.insert(dst.end(), { 0x00u, 0x00u, 0x43u }); // Sequin mode off
        dst.insert(dst.end(), { 0x05u, 0x04u, 0x03u,  0x05u, 0x20u, 0x03u,  0x00u, 0x00u, 0xF3u });

        ExtendedImageInfo dstInfo;
        bool okDst = ImageFormatLoader::DecodeImageMemory(dst.data(), dst.size(), L".dst", 0, dstInfo);
        tc.Record(okDst && dstInfo.valid && dstInfo.formatName.find(L"ROSE_CREST") != std::wstring::npos,
                  L"Stage15.Images.EmbroideryDST_HeaderTitleAndSequin");

        auto buildPesWithColor = [](uint8_t pecThreadIdx) {
            std::vector<uint8_t> pes(64u + 532u, 0u);
            std::memcpy(pes.data(), "#PES0001", 8);
            pes[8] = 64u; // pecOff = 64
            std::memcpy(pes.data() + 64u, "LA:STAR_BADGE   \r", 17);
            pes[64u + 48u] = 0u; // 1 color
            pes[64u + 49u] = pecThreadIdx;
            // Two normal stitches (+20, +15) then (+15, -20) then 0xFF 0x00 end
            pes.insert(pes.end(), { 20u, 15u,  15u, 0x6Cu,  0xFFu, 0x00u });
            return pes;
        };
        auto pesRed  = buildPesWithColor(5u);  // Brother #5 Red
        auto pesLime = buildPesWithColor(14u); // Brother #14 Lime Green
        ExtendedImageInfo pR, pL;
        bool okR = ImageFormatLoader::DecodeImageMemory(pesRed.data(), pesRed.size(), L".pes", 0, pR);
        bool okL = ImageFormatLoader::DecodeImageMemory(pesLime.data(), pesLime.size(), L".pes", 0, pL);
        tc.Record(okR && okL && pR.formatName.find(L"STAR_BADGE") != std::wstring::npos &&
                  HashImgPixels(pR.bgraPixels) != HashImgPixels(pL.bgraPixels),
                  L"Stage15.Images.EmbroideryPES_Brother65ColorPaletteAndTitle");

        std::vector<uint8_t> ovfPes = pesRed;
        ovfPes[8] = 0x00u; ovfPes[9] = 0xFEu; ovfPes[10] = 0xFFu; ovfPes[11] = 0xFFu; // pecOff = 0xFFFFFE00
        AssertRejected(tc, L"Stage15.Images.EmbroideryPES_RejectPecOffOverflow", ovfPes.data(), ovfPes.size(), L".pes");
    }

    // 15 & 16. Autodesk .3dl & Adobe/Resolve .cube LUTs: Combined 1D shaper + 3D cube & NUL/overflow rejection
    {
        std::string shaperCube =
            "TITLE \"ShaperAndCube\"\n"
            "LUT_1D_SIZE 3\n"
            "LUT_3D_SIZE 2\n"
            "1 1 1\n0.5 0.5 0.5\n0 0 0\n" // Inverting 1D shaper
            "0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n"; // Identity 3D cube
        ExtendedImageInfo cubeInfo;
        bool okCube = ImageFormatLoader::DecodeImageMemory(
            reinterpret_cast<const uint8_t*>(shaperCube.data()), shaperCube.size(), L".cube", 0, cubeInfo);
        tc.Record(okCube && cubeInfo.valid && cubeInfo.formatName.find(L"1D+3D") != std::wstring::npos,
                  L"Stage15.Images.ColorLutCube_CombinedShaperAnd3d");

        std::string ovfCube = "LUT_3D_SIZE 2000\n0 0 0\n1 1 1\n";
        AssertRejected(tc, L"Stage15.Images.ColorLutCube_RejectHuge3dSize",
                       reinterpret_cast<const uint8_t*>(ovfCube.data()), ovfCube.size(), L".cube");

        std::string mesh3dl = "\xEF\xBB\xBF" "TITLE \"Scratch12\"\nMESH 1 12\n";
        for (int r = 0; r < 3; ++r)
            for (int g = 0; g < 3; ++g)
                for (int b = 0; b < 3; ++b)
                    mesh3dl += std::to_string(r * 2047) + " " + std::to_string(g * 2047) + " " + std::to_string(b * 2047) + "\n";
        ExtendedImageInfo lut3dlInfo;
        bool ok3dl = ImageFormatLoader::DecodeImageMemory(
            reinterpret_cast<const uint8_t*>(mesh3dl.data()), mesh3dl.size(), L".3dl", 0, lut3dlInfo);
        tc.Record(ok3dl && lut3dlInfo.valid && lut3dlInfo.formatName.find(L"Scratch12") != std::wstring::npos,
                  L"Stage15.Images.ColorLut3dl_Utf8BomAndMeshDirective");

        std::vector<uint8_t> bin3dl = { '0', ' ', '1', 0u, '0', ' ', '0', ' ', '0' };
        AssertRejected(tc, L"Stage15.Images.ColorLut3dl_RejectBinaryNul", bin3dl.data(), bin3dl.size(), L".3dl");
    }

    tc.Record(ReaderGuard::StoppedCount() == guardBefore, L"Stage15.Images.RasterHdr.ZeroReaderFaults");
    RunFormatTestsImagesHomeCompMobile(tc);
}

} // namespace Explorer2::SelfTestSuite
