#pragma once
// FoxEngineFtexImage.h — Konami Fox Engine Texture (.ftex) Decoder (MGSV / PES)

namespace Formats {

inline bool DecodeFoxEngineFtexImage(
    const uint8_t* data,
    size_t size,
    uint32_t maxDimension,
    ExtendedImageInfo& outInfo)
{
    // FTEX header (64 bytes) + at least 1 mip entry (16 bytes) = 80 bytes minimum
    if (!data || size < 80u || std::memcmp(data, "FTEX", 4) != 0) return false;

    const float ver = ByteIO::RdF32LE(data + 4u);
    if (!std::isfinite(ver) || ver < 1.0f || ver > 5.0f) return false;

    const uint16_t pixFmt   = ByteIO::RdU16LE(data + 8u);
    const uint16_t width    = ByteIO::RdU16LE(data + 10u);
    const uint16_t height   = ByteIO::RdU16LE(data + 12u);
    const uint8_t  mipCount = data[16u];
    if (width == 0u || height == 0u || width > kMaxRasterDimension || height > kMaxRasterDimension) return false;
    if (mipCount == 0u || mipCount > 16u) return false;
    if (64ULL + static_cast<uint64_t>(mipCount) * 16ULL > size) return false;

    // Mip 0 record @ +64: [offset:u32][uncompSz:u32][compSz:u32][mipIdx:u8][ftexsNum:u8][chunkCnt:u16]
    const uint8_t* mip0     = data + 64u;
    const uint32_t mipOff   = ByteIO::RdU32LE(mip0 + 0u);
    const uint32_t uncompSz = ByteIO::RdU32LE(mip0 + 4u);
    const uint32_t compSz   = ByteIO::RdU32LE(mip0 + 8u);
    const uint16_t chunkCnt = ByteIO::RdU16LE(mip0 + 14u);

    uint64_t needRaw = 0ULL;
    const uint64_t bx = (static_cast<uint64_t>(width)  + 3ULL) / 4ULL;
    const uint64_t by = (static_cast<uint64_t>(height) + 3ULL) / 4ULL;
    switch (pixFmt) {
    case 0u:  needRaw = static_cast<uint64_t>(width) * height * 4ULL; break; // RGBA8 / BGRA8
    case 1u:  needRaw = static_cast<uint64_t>(width) * height;        break; // R8 / L8
    case 2u:  needRaw = bx * by * 8ULL;  break;                              // BC1 / DXT1
    case 3u:
    case 4u:  needRaw = bx * by * 16ULL; break;                              // BC2 / BC3 (DXT5)
    case 8u:  needRaw = bx * by * 8ULL;  break;                              // BC4
    case 9u:  needRaw = bx * by * 16ULL; break;                              // BC5
    case 11u: needRaw = bx * by * 16ULL; break;                              // BC7
    default:  return false;
    }
    if (needRaw == 0ULL || needRaw > 64ULL * 1024ULL * 1024ULL) return false;

    std::vector<uint8_t> rawBuf;
    const uint8_t* surfPtr = nullptr;
    size_t surfLen = 0u;

    if (chunkCnt == 0u) {
        const uint32_t paySz = (compSz > 0u) ? compSz : uncompSz;
        if (mipOff > size || paySz > size - mipOff) return false;
        if (compSz > 0u && compSz != uncompSz) {
            if (!ZipDeflate::InflateZlib(data + mipOff, compSz, rawBuf, static_cast<size_t>(needRaw) + 4096u)) {
                return false;
            }
            surfPtr = rawBuf.data();
            surfLen = rawBuf.size();
        } else {
            surfPtr = data + mipOff;
            surfLen = paySz;
        }
    } else {
        if (chunkCnt > 8192u || mipOff > size || static_cast<uint64_t>(chunkCnt) * 8ULL > size - mipOff) return false;
        rawBuf.reserve(static_cast<size_t>(needRaw));
        for (uint16_t ci = 0u; ci < chunkCnt; ++ci) {
            const uint8_t* ch = data + mipOff + static_cast<size_t>(ci) * 8u;
            const uint16_t cComp   = ByteIO::RdU16LE(ch + 0u);
            const uint16_t cUncomp = ByteIO::RdU16LE(ch + 2u);
            const uint32_t cOffRel = ByteIO::RdU32LE(ch + 4u);
            const uint64_t absOff  = (cOffRel >= mipOff) ? cOffRel : (static_cast<uint64_t>(mipOff) + cOffRel);
            if (absOff > size || cComp > size - absOff) return false;
            if (cComp == cUncomp) {
                rawBuf.insert(rawBuf.end(), data + absOff, data + absOff + cComp);
            } else {
                std::vector<uint8_t> decChunk;
                if (!ZipDeflate::InflateZlib(data + absOff, cComp, decChunk, 65536u)) return false;
                rawBuf.insert(rawBuf.end(), decChunk.begin(), decChunk.end());
            }
            if (rawBuf.size() > 64u * 1024u * 1024u) return false;
        }
        surfPtr = rawBuf.data();
        surfLen = rawBuf.size();
    }

    if (!surfPtr || surfLen < needRaw) return false;

    std::vector<uint8_t> bgra(static_cast<size_t>(width) * height * 4u, 0u);
    const wchar_t* fmtTag = L"RGBA8";

    if (pixFmt == 0u) {
        for (size_t i = 0; i < static_cast<size_t>(width) * height; ++i) {
            WritePremulBGRA(&bgra[i * 4u], surfPtr[i * 4u + 0u], surfPtr[i * 4u + 1u], surfPtr[i * 4u + 2u], surfPtr[i * 4u + 3u]);
        }
    } else if (pixFmt == 1u) {
        fmtTag = L"L8";
        for (size_t i = 0; i < static_cast<size_t>(width) * height; ++i) {
            const uint8_t v = surfPtr[i];
            WritePremulBGRA(&bgra[i * 4u], v, v, v, 255u);
        }
    } else if (pixFmt == 2u || pixFmt == 3u || pixFmt == 4u) {
        const int bcKind = (pixFmt == 2u) ? 1 : (pixFmt == 3u ? 2 : 3);
        fmtTag = (bcKind == 1) ? L"BC1" : (bcKind == 2 ? L"BC2" : L"BC3");
        if (!ConsolePx::DecodeLinearS3tcToPbgra(surfPtr, surfLen, width, height, bcKind, bgra)) return false;
    } else if (pixFmt == 8u || pixFmt == 9u || pixFmt == 11u) {
        fmtTag = (pixFmt == 8u) ? L"BC4" : (pixFmt == 9u ? L"BC5" : L"BC7");
        const size_t blkBytes = (pixFmt == 8u) ? 8u : 16u;
        uint8_t blkRgba[64]{};
        uint8_t rPlane[16]{}, gPlane[16]{};
        size_t off = 0u;
        for (uint32_t y = 0u; y < static_cast<uint32_t>(by); ++y) {
            for (uint32_t x = 0u; x < static_cast<uint32_t>(bx); ++x) {
                if (pixFmt == 8u) {
                    GpuTex::DecodeBC4ChannelBlock(surfPtr + off, rPlane);
                    for (int k = 0; k < 16; ++k) {
                        blkRgba[k * 4 + 0] = rPlane[k];
                        blkRgba[k * 4 + 1] = rPlane[k];
                        blkRgba[k * 4 + 2] = rPlane[k];
                        blkRgba[k * 4 + 3] = 255u;
                    }
                } else if (pixFmt == 9u) {
                    GpuTex::DecodeBC4ChannelBlock(surfPtr + off, rPlane);
                    GpuTex::DecodeBC4ChannelBlock(surfPtr + off + 8u, gPlane);
                    for (int k = 0; k < 16; ++k) {
                        const float nx = (rPlane[k] / 255.0f) * 2.0f - 1.0f;
                        const float ny = (gPlane[k] / 255.0f) * 2.0f - 1.0f;
                        const float nz = std::sqrt(std::max(0.0f, 1.0f - nx * nx - ny * ny));
                        blkRgba[k * 4 + 0] = rPlane[k];
                        blkRgba[k * 4 + 1] = gPlane[k];
                        blkRgba[k * 4 + 2] = static_cast<uint8_t>(std::clamp((nz * 0.5f + 0.5f) * 255.0f + 0.5f, 0.0f, 255.0f));
                        blkRgba[k * 4 + 3] = 255u;
                    }
                } else {
                    GpuTex::DecodeBC7Block(surfPtr + off, blkRgba);
                }
                off += blkBytes;
                for (uint32_t py = 0u; py < 4u; ++py) {
                    const uint32_t dy = y * 4u + py;
                    if (dy >= height) continue;
                    for (uint32_t px = 0u; px < 4u; ++px) {
                        const uint32_t dx = x * 4u + px;
                        if (dx >= width) continue;
                        const uint8_t* s = &blkRgba[(py * 4u + px) * 4u];
                        WritePremulBGRA(&bgra[(static_cast<size_t>(dy) * width + dx) * 4u], s[0], s[1], s[2], s[3]);
                    }
                }
            }
        }
    }

    return ConsolePx::FinalizeConsoleImageInfo(
        outInfo, width, height, std::move(bgra),
        std::wstring(L"Konami Fox Engine Texture (.ftex ") + fmtTag + L")",
        maxDimension);
}

} // namespace Formats
