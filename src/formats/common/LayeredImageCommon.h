#pragma once
// LayeredImageCommon.h — Layer blending, the 5x7 badge font and embedded pictures decoded through WIC
// Part of ImageFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailLayeredAndHdrImg {

using ::Explorer2::ByteIO::RdU16LE;
using ::Explorer2::ByteIO::RdU16BE;
using ::Explorer2::ByteIO::RdI16BE;
using ::Explorer2::ByteIO::RdU24LE;
using ::Explorer2::ByteIO::RdU32LE;
using ::Explorer2::ByteIO::RdU32BE;
using ::Explorer2::ByteIO::RdU64LE;
using ::Explorer2::ByteIO::RdU64BE;
using ::Explorer2::ByteIO::HalfToFloat;

enum class LayerBlendOp {
    SrcOver,
    Multiply,
    Screen,
    Plus,
    Add = Plus,
    Lighten,
    Darken,
    Overlay,
    ColorDodge,
    ColorBurn,
    HardLight,
    SoftLight,
    Difference,
    Exclusion,
    Subtract,
    Divide
};

// Blend premultiplied BGRA source pixel onto premultiplied BGRA canvas
inline void BlendPremulBgraPixel(
    uint8_t* dstBgra,
    uint8_t srcB_pm, uint8_t srcG_pm, uint8_t srcR_pm, uint8_t srcA,
    float opacity,
    LayerBlendOp op)
{
    if (srcA == 0 || opacity <= 0.0f) return;
    float sa = (static_cast<float>(srcA) / 255.0f) * std::clamp(opacity, 0.0f, 1.0f);
    if (sa <= 0.0f) return;

    float scaleSrc = std::clamp(opacity, 0.0f, 1.0f);
    float sr_pm = (static_cast<float>(srcR_pm) / 255.0f) * scaleSrc;
    float sg_pm = (static_cast<float>(srcG_pm) / 255.0f) * scaleSrc;
    float sb_pm = (static_cast<float>(srcB_pm) / 255.0f) * scaleSrc;

    float da = static_cast<float>(dstBgra[3]) / 255.0f;
    float dr_pm = static_cast<float>(dstBgra[2]) / 255.0f;
    float dg_pm = static_cast<float>(dstBgra[1]) / 255.0f;
    float db_pm = static_cast<float>(dstBgra[0]) / 255.0f;

    float outA = sa + da * (1.0f - sa);
    float outR_pm = 0.0f, outG_pm = 0.0f, outB_pm = 0.0f;

    if (op == LayerBlendOp::SrcOver || da <= 1e-5f) {
        outR_pm = sr_pm + dr_pm * (1.0f - sa);
        outG_pm = sg_pm + dg_pm * (1.0f - sa);
        outB_pm = sb_pm + db_pm * (1.0f - sa);
    } else if (op == LayerBlendOp::Plus) {
        outR_pm = std::min(1.0f, sr_pm + dr_pm);
        outG_pm = std::min(1.0f, sg_pm + dg_pm);
        outB_pm = std::min(1.0f, sb_pm + db_pm);
        outA = std::min(1.0f, sa + da);
    } else {
        float sr = std::clamp(sr_pm / sa, 0.0f, 1.0f);
        float sg = std::clamp(sg_pm / sa, 0.0f, 1.0f);
        float sb = std::clamp(sb_pm / sa, 0.0f, 1.0f);
        float dr = std::clamp(dr_pm / da, 0.0f, 1.0f);
        float dg = std::clamp(dg_pm / da, 0.0f, 1.0f);
        float db = std::clamp(db_pm / da, 0.0f, 1.0f);
        auto blendCh = [&](float s, float d) -> float {
            switch (op) {
                case LayerBlendOp::Multiply:   return s * d;
                case LayerBlendOp::Screen:     return s + d - s * d;
                case LayerBlendOp::Lighten:    return std::max(s, d);
                case LayerBlendOp::Darken:     return std::min(s, d);
                case LayerBlendOp::Overlay:    return (d <= 0.5f) ? (2.0f * s * d) : (1.0f - 2.0f * (1.0f - s) * (1.0f - d));
                case LayerBlendOp::HardLight:  return (s <= 0.5f) ? (2.0f * s * d) : (1.0f - 2.0f * (1.0f - s) * (1.0f - d));
                case LayerBlendOp::SoftLight:  return (s <= 0.5f)
                    ? (d - (1.0f - 2.0f * s) * d * (1.0f - d))
                    : (d + (2.0f * s - 1.0f) * (((d <= 0.25f) ? (((16.0f * d - 12.0f) * d + 4.0f) * d) : std::sqrt(d)) - d));
                case LayerBlendOp::ColorDodge: return (s >= 1.0f - 1e-5f) ? 1.0f : std::min(1.0f, d / (1.0f - s));
                case LayerBlendOp::ColorBurn:  return (s <= 1e-5f) ? 0.0f : (1.0f - std::min(1.0f, (1.0f - d) / s));
                case LayerBlendOp::Difference: return std::abs(d - s);
                case LayerBlendOp::Exclusion:  return s + d - 2.0f * s * d;
                case LayerBlendOp::Subtract:   return std::max(0.0f, d - s);
                case LayerBlendOp::Divide:     return (s <= 1e-5f) ? 1.0f : std::min(1.0f, d / s);
                default: return s;
            }
        };
        outR_pm = sr_pm * (1.0f - da) + dr_pm * (1.0f - sa) + sa * da * blendCh(sr, dr);
        outG_pm = sg_pm * (1.0f - da) + dg_pm * (1.0f - sa) + sa * da * blendCh(sg, dg);
        outB_pm = sb_pm * (1.0f - da) + db_pm * (1.0f - sa) + sa * da * blendCh(sb, db);
    }

    dstBgra[0] = static_cast<uint8_t>(std::clamp(outB_pm * 255.0f + 0.5f, 0.0f, 255.0f));
    dstBgra[1] = static_cast<uint8_t>(std::clamp(outG_pm * 255.0f + 0.5f, 0.0f, 255.0f));
    dstBgra[2] = static_cast<uint8_t>(std::clamp(outR_pm * 255.0f + 0.5f, 0.0f, 255.0f));
    dstBgra[3] = static_cast<uint8_t>(std::clamp(outA    * 255.0f + 0.5f, 0.0f, 255.0f));
}

// Minimal 5x7 ASCII bitmap font for rendering technical badges
inline uint8_t GlyphRow5x7(char c, int row) {
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    switch (c) {
    case 'A': { const uint8_t g[7]={0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}; return g[row]; }
    case 'B': { const uint8_t g[7]={0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}; return g[row]; }
    case 'C': { const uint8_t g[7]={0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}; return g[row]; }
    case 'D': { const uint8_t g[7]={0x1E,0x11,0x11,0x11,0x11,0x11,0x1E}; return g[row]; }
    case 'E': { const uint8_t g[7]={0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}; return g[row]; }
    case 'F': { const uint8_t g[7]={0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}; return g[row]; }
    case 'G': { const uint8_t g[7]={0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}; return g[row]; }
    case 'H': { const uint8_t g[7]={0x11,0x11,0x11,0x1F,0x11,0x11,0x11}; return g[row]; }
    case 'I': { const uint8_t g[7]={0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}; return g[row]; }
    case 'J': { const uint8_t g[7]={0x07,0x02,0x02,0x02,0x02,0x12,0x0C}; return g[row]; }
    case 'K': { const uint8_t g[7]={0x11,0x12,0x14,0x18,0x14,0x12,0x11}; return g[row]; }
    case 'L': { const uint8_t g[7]={0x10,0x10,0x10,0x10,0x10,0x10,0x1F}; return g[row]; }
    case 'M': { const uint8_t g[7]={0x11,0x1B,0x15,0x15,0x11,0x11,0x11}; return g[row]; }
    case 'N': { const uint8_t g[7]={0x11,0x19,0x15,0x13,0x11,0x11,0x11}; return g[row]; }
    case 'O': { const uint8_t g[7]={0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}; return g[row]; }
    case 'P': { const uint8_t g[7]={0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}; return g[row]; }
    case 'Q': { const uint8_t g[7]={0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}; return g[row]; }
    case 'R': { const uint8_t g[7]={0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}; return g[row]; }
    case 'S': { const uint8_t g[7]={0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}; return g[row]; }
    case 'T': { const uint8_t g[7]={0x1F,0x04,0x04,0x04,0x04,0x04,0x04}; return g[row]; }
    case 'U': { const uint8_t g[7]={0x11,0x11,0x11,0x11,0x11,0x11,0x0E}; return g[row]; }
    case 'V': { const uint8_t g[7]={0x11,0x11,0x11,0x11,0x11,0x0A,0x04}; return g[row]; }
    case 'W': { const uint8_t g[7]={0x11,0x11,0x11,0x15,0x15,0x1B,0x11}; return g[row]; }
    case 'X': { const uint8_t g[7]={0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}; return g[row]; }
    case 'Y': { const uint8_t g[7]={0x11,0x11,0x0A,0x04,0x04,0x04,0x04}; return g[row]; }
    case 'Z': { const uint8_t g[7]={0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}; return g[row]; }
    case '0': { const uint8_t g[7]={0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}; return g[row]; }
    case '1': { const uint8_t g[7]={0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}; return g[row]; }
    case '2': { const uint8_t g[7]={0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}; return g[row]; }
    case '3': { const uint8_t g[7]={0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}; return g[row]; }
    case '4': { const uint8_t g[7]={0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}; return g[row]; }
    case '5': { const uint8_t g[7]={0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}; return g[row]; }
    case '6': { const uint8_t g[7]={0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}; return g[row]; }
    case '7': { const uint8_t g[7]={0x1F,0x01,0x02,0x04,0x08,0x08,0x08}; return g[row]; }
    case '8': { const uint8_t g[7]={0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}; return g[row]; }
    case '9': { const uint8_t g[7]={0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}; return g[row]; }
    case ':': { const uint8_t g[7]={0x00,0x04,0x04,0x00,0x04,0x04,0x00}; return g[row]; }
    case '.': { const uint8_t g[7]={0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}; return g[row]; }
    case '-': { const uint8_t g[7]={0x00,0x00,0x00,0x1F,0x00,0x00,0x00}; return g[row]; }
    case '/': { const uint8_t g[7]={0x01,0x02,0x02,0x04,0x08,0x08,0x10}; return g[row]; }
    default:  return 0;
    }
}

inline void DrawBitmapText5x7(
    std::vector<uint8_t>& bgra, uint32_t imgW, uint32_t imgH,
    uint32_t x, uint32_t y, std::string_view text, int scale,
    uint8_t r, uint8_t g, uint8_t b)
{
    uint32_t curX = x;
    for (char ch : text) {
        if (ch == ' ') { curX += static_cast<uint32_t>(6 * scale); continue; }
        for (int ry = 0; ry < 7; ++ry) {
            uint8_t bits = GlyphRow5x7(ch, ry);
            for (int rx = 0; rx < 5; ++rx) {
                if ((bits >> (4 - rx)) & 1) {
                    for (int sy = 0; sy < scale; ++sy) {
                        for (int sx = 0; sx < scale; ++sx) {
                            uint32_t px = curX + static_cast<uint32_t>(rx * scale + sx);
                            uint32_t py = y + static_cast<uint32_t>(ry * scale + sy);
                            if (px < imgW && py < imgH) {
                                uint8_t* dst = &bgra[(static_cast<size_t>(py) * imgW + px) * 4];
                                dst[0] = b; dst[1] = g; dst[2] = r; dst[3] = 255;
                            }
                        }
                    }
                }
            }
        }
        curX += static_cast<uint32_t>(6 * scale);
    }
}

// Decode an embedded PNG, JPEG, JP2, or JXL buffer (pure-C++ PNG first, then Windows WIC) into ExtendedImageInfo
inline bool DecodeEmbeddedWicBuffer(
    const uint8_t* bytes,
    size_t len,
    const std::wstring& fmtLabel,
    ExtendedImageInfo& outInfo,
    uint32_t maxDim = 16384u,
    uint32_t frameIndex = 0)
{
    if (!bytes || len < 8 || len > 0x7FFFFFFFu || maxDim == 0u) return false;
    if (len >= 33 && bytes[0] == 0x89 && bytes[1] == 'P' && bytes[2] == 'N' && bytes[3] == 'G') {
        if (std::memcmp(bytes + 12, "IHDR", 4) == 0) {
            uint32_t pw = RdU32BE(bytes + 16);
            uint32_t ph = RdU32BE(bytes + 20);
            if (pw == 0 || ph == 0 || pw > maxDim || ph > maxDim) return false;
        }
        if (DetailPngPure::DecodePngToImageInfo(bytes, len, fmtLabel, outInfo)) {
            if (outInfo.width > 0 && outInfo.height > 0 && outInfo.width <= maxDim && outInfo.height <= maxDim) {
                return true;
            }
            outInfo = {};
            return false;
        }
    }
#if !defined(_WIN32) && !defined(E2_WIN32_HAL)
    (void)frameIndex;
    return false;   // the Linux build of the readers has no Windows Imaging Component (WIC)
#else
    HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool needUninit = (hrCo == S_OK || hrCo == S_FALSE);

    IWICImagingFactory* factory = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (FAILED(hr) || !factory) {
        if (needUninit) CoUninitialize();
        return false;
    }

    IWICStream* stream = nullptr;
    bool decoded = false;
    if (SUCCEEDED(factory->CreateStream(&stream)) && stream) {
        if (SUCCEEDED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes), static_cast<DWORD>(len)))) {
            IWICBitmapDecoder* decoder = nullptr;
            if (SUCCEEDED(factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) && decoder) {
                IWICBitmapFrameDecode* frame = nullptr;
                if (SUCCEEDED(decoder->GetFrame(frameIndex, &frame)) && frame) {
                    UINT w = 0, h = 0;
                    frame->GetSize(&w, &h);
                    uint64_t totalBytes = static_cast<uint64_t>(w) * static_cast<uint64_t>(h) * 4ull;
                    if (w > 0 && h > 0 && w <= maxDim && h <= maxDim && totalBytes <= 0x7FFFFFFFull) {
                        IWICFormatConverter* conv = nullptr;
                        if (SUCCEEDED(factory->CreateFormatConverter(&conv)) && conv) {
                            if (SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
                            {
                                outInfo.width = w;
                                outInfo.height = h;
                                outInfo.channels = 4;
                                outInfo.bitsPerChannel = 8;
                                outInfo.formatName = fmtLabel;
                                outInfo.bgraPixels.resize(static_cast<size_t>(totalBytes));
                                if (SUCCEEDED(conv->CopyPixels(nullptr, w * 4u,
                                    static_cast<UINT>(totalBytes), outInfo.bgraPixels.data())))
                                {
                                    outInfo.valid = true;
                                    decoded = true;
                                } else {
                                    outInfo.bgraPixels.clear();
                                }
                            }
                            conv->Release();
                        }
                    }
                    frame->Release();
                }
                decoder->Release();
            }
        }
        stream->Release();
    }
    factory->Release();
    if (needUninit) CoUninitialize();
    return decoded;
#endif
}

inline bool EqualsIgnoreCaseAscii(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        char ca = a[i];
        char cb = b[i];
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return true;
}

} // namespace DetailLayeredAndHdrImg

} // namespace Formats
