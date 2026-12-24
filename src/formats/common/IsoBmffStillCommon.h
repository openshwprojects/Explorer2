#pragma once
// IsoBmffStillCommon.h — ISO BMFF boxes, the bit reader and still-image helpers behind AVIF and HEIF
// Part of ImageFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace AvifHeifDetail {

// big-endian loads (ByteIO.h)
inline uint16_t RdBE16(const uint8_t* p) { return ::Explorer2::ByteIO::RdU16BE(p); }
inline uint32_t RdBE32(const uint8_t* p) { return ::Explorer2::ByteIO::RdU32BE(p); }
inline uint64_t RdBE64(const uint8_t* p) { return ::Explorer2::ByteIO::RdU64BE(p); }

inline uint64_t RdVarBE(const uint8_t* p, uint8_t nBytes) {
    uint64_t v = 0;
    for (uint8_t i = 0; i < nBytes; ++i) v = (v << 8) | p[i];
    return v;
}

struct IsoBox {
    char type[5] = {};
    size_t start = 0;      // box header start
    size_t bodyStart = 0;  // payload start (after 8B or 16B size/type)
    size_t end = 0;        // box end
};

inline bool NextIsoBox(const uint8_t* data, size_t limit, size_t& cursor, IsoBox& out) {
    if (cursor + 8 > limit) return false;
    uint64_t sz = RdBE32(data + cursor);
    std::memcpy(out.type, data + cursor + 4, 4);
    out.type[4] = '\0';
    out.start = cursor;
    size_t hdr = 8;
    if (sz == 1) {
        if (cursor + 16 > limit) return false;
        sz = RdBE64(data + cursor + 8);
        hdr = 16;
    } else if (sz == 0) {
        sz = limit - cursor;
    }
    if (sz < hdr || sz > limit - cursor) return false;
    out.bodyStart = cursor + hdr;
    out.end = cursor + static_cast<size_t>(sz);
    cursor = out.end;
    return true;
}

// Bitstream reader with optional H.264/H.265 RBSP emulation-prevention removal (00 00 03 -> 00 00)
struct BitReader {
    const uint8_t* buf = nullptr;
    size_t len = 0;
    size_t bytePos = 0;
    int bitPos = 0; // 0..7 MSB first

    BitReader(const uint8_t* b, size_t n) : buf(b), len(n) {}

    bool Eof() const { return bytePos >= len; }

    void AlignToByte() {
        if (bitPos != 0) { bitPos = 0; ++bytePos; }
    }

    uint32_t ReadBit() {
        if (bytePos >= len) return 0;
        uint32_t b = (buf[bytePos] >> (7 - bitPos)) & 1u;
        if (++bitPos == 8) { bitPos = 0; ++bytePos; }
        return b;
    }

    uint32_t ReadBits(int n) {
        uint32_t v = 0;
        for (int i = 0; i < n; ++i) v = (v << 1) | ReadBit();
        return v;
    }

    // Exp-Golomb unsigned ue(v)
    uint32_t ReadUE() {
        int zeros = 0;
        while (!Eof() && zeros < 31 && ReadBit() == 0) ++zeros;
        if (zeros == 0) return 0;
        return ((1u << zeros) - 1u) + ReadBits(zeros);
    }

    // Exp-Golomb signed se(v)
    int32_t ReadSE() {
        uint32_t u = ReadUE();
        return ((u & 1u) != 0) ? static_cast<int32_t>((u + 1u) >> 1) : -static_cast<int32_t>(u >> 1);
    }
};

inline std::vector<uint8_t> StripRbspEmulationBytes(const uint8_t* nal, size_t nalLen, size_t hdrBytes) {
    std::vector<uint8_t> rbsp;
    if (nalLen <= hdrBytes) return rbsp;
    rbsp.reserve(nalLen - hdrBytes);
    int zeroCnt = 0;
    for (size_t i = hdrBytes; i < nalLen; ++i) {
        uint8_t b = nal[i];
        if (zeroCnt >= 2 && b == 0x03u && i + 1 < nalLen && (nal[i + 1] <= 0x03u)) {
            zeroCnt = 0;
            continue;
        }
        rbsp.push_back(b);
        if (b == 0) ++zeroCnt;
        else zeroCnt = 0;
    }
    return rbsp;
}

inline void YCbCrToRgb8(int y, int cb, int cr, bool fullRange, uint16_t matrixCoeffs, uint8_t& r, uint8_t& g, uint8_t& b) {
    // matrixCoeffs == 0: Identity (GBR!)
    if (matrixCoeffs == 0) {
        g = static_cast<uint8_t>(std::clamp(y, 0, 255));
        b = static_cast<uint8_t>(std::clamp(cb, 0, 255));
        r = static_cast<uint8_t>(std::clamp(cr, 0, 255));
        return;
    }
    double yf = fullRange ? static_cast<double>(y) : ((static_cast<double>(y) - 16.0) * (255.0 / 219.0));
    double uf = fullRange ? (static_cast<double>(cb) - 128.0) : ((static_cast<double>(cb) - 128.0) * (255.0 / 224.0));
    double vf = fullRange ? (static_cast<double>(cr) - 128.0) : ((static_cast<double>(cr) - 128.0) * (255.0 / 224.0));

    // BT.709 (1) vs BT.601 (5, 6, default) vs BT.2020 (9)
    double kr = 0.299, kb = 0.114;
    if (matrixCoeffs == 1)      { kr = 0.2126; kb = 0.0722; }
    else if (matrixCoeffs == 9) { kr = 0.2627; kb = 0.0593; }
    double kg = 1.0 - kr - kb;

    double rf = yf + (2.0 - 2.0 * kr) * vf;
    double bf = yf + (2.0 - 2.0 * kb) * uf;
    double gf = yf - ((kb * (2.0 - 2.0 * kb)) / kg) * uf - ((kr * (2.0 - 2.0 * kr)) / kg) * vf;

    r = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(rf)), 0, 255));
    g = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(gf)), 0, 255));
    b = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(bf)), 0, 255));
}

struct DecodedRgbaTile {
    uint32_t w = 0, h = 0;
    std::vector<uint8_t> rgba; // non-premultiplied RGBA8
};

// ============================================================================
// Backend 1: WIC Stream Decoder (handles JPEG items & OS-supported HEIF/AVIF)
// ============================================================================
inline bool TryDecodeViaWicMemoryCore(const uint8_t* bytes, size_t len, DecodedRgbaTile& out) {
#if !defined(_WIN32) && !defined(E2_WIN32_HAL)
    (void)bytes; (void)len; (void)out;
    return false;   // the Linux build of the readers has no Windows Imaging Component (WIC)
#else
    if (!bytes || len < 16) return false;
    Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) || !factory) {
        return false;
    }
    Microsoft::WRL::ComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(&stream)) || !stream) return false;
    if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes), static_cast<DWORD>(len)))) return false;

    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) || !decoder) {
        return false;
    }
    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) return false;

    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0 || w > 16384 || h > 16384) return false;

    Microsoft::WRL::ComPtr<IWICFormatConverter> conv;
    if (FAILED(factory->CreateFormatConverter(&conv)) || !conv) return false;
    if (FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA,
                                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }
    out.w = w; out.h = h;
    out.rgba.resize(static_cast<size_t>(w) * h * 4);
    if (FAILED(conv->CopyPixels(nullptr, w * 4, static_cast<UINT>(out.rgba.size()), out.rgba.data()))) {
        out.rgba.clear();
        return false;
    }
    return true;
#endif
}

inline bool TryDecodeViaWicMemory(const uint8_t* bytes, size_t len, DecodedRgbaTile& out) {
#if defined(_WIN32) && !defined(E2_WIN32_HAL)
    // Out-of-proc Store WIC codecs (HEIF / AVIF / WebMediaExtensions) deadlock when invoked synchronously
    // on an STA thread without a pumping message loop. If the caller is on an STA thread, run on an MTA worker.
    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (hrCom == RPC_E_CHANGED_MODE) {
        bool ok = false;
        std::thread mtaWorker([&]() {
            HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            ok = TryDecodeViaWicMemoryCore(bytes, len, out);
            if (SUCCEEDED(hr)) CoUninitialize();
        });
        mtaWorker.join();
        return ok;
    }
    const bool ok = TryDecodeViaWicMemoryCore(bytes, len, out);
    if (SUCCEEDED(hrCom)) CoUninitialize();
    return ok;
#else
    return TryDecodeViaWicMemoryCore(bytes, len, out);
#endif
}

// ============================================================================
// Backend 2: Pure-C++ ISO/IEC 23001-17 Uncompressed ('unci' + 'uncC'/'cmpd')
// ============================================================================
struct UncConfig {
    bool present = false;
    uint32_t profile = 0;
    uint8_t interleaveType = 1; // 0=component(planar), 1=pixel(interleaved), 5=multi-Y
    std::vector<uint16_t> compTypes; // from cmpd: 0=mono, 1=Y, 2=Cb, 3=Cr, 4=R, 5=G, 6=B, 7=A
    std::vector<uint8_t> compBitDepths;
};

inline bool DecodeUncompressedHeifItem(
    const uint8_t* payload, size_t payLen,
    uint32_t w, uint32_t h,
    const UncConfig& unc,
    bool fullRange, uint16_t matrixCoeffs,
    DecodedRgbaTile& out)
{
    if (!payload || w == 0 || h == 0 || w > 16384 || h > 16384 || !unc.present || unc.compBitDepths.empty()) return false;
    size_t nComp = unc.compBitDepths.size();
    if (nComp != 1 && nComp != 3 && nComp != 4) return false;

    uint8_t bd = unc.compBitDepths[0];
    if (bd != 8 && bd != 10 && bd != 12 && bd != 16) return false;
    size_t bps = (bd > 8) ? 2u : 1u;
    uint32_t maxVal = (1u << bd) - 1u;

    uint64_t need = static_cast<uint64_t>(w) * h * nComp * bps;
    if (payLen < need) return false;

    bool isYuv = (nComp >= 3 && unc.compTypes.size() >= 3 && unc.compTypes[0] == 1 && unc.compTypes[1] == 2 && unc.compTypes[2] == 3);
    auto rdSample8 = [&](size_t sampleIdx) -> uint8_t {
        if (bps == 1) return payload[sampleIdx];
        uint16_t v = RdBE16(payload + sampleIdx * 2u);
        return static_cast<uint8_t>((static_cast<uint32_t>(std::min<uint32_t>(v, maxVal)) * 255u + maxVal / 2u) / maxVal);
    };

    out.w = w; out.h = h;
    out.rgba.resize(static_cast<size_t>(w) * h * 4);
    size_t pixCnt = static_cast<size_t>(w) * h;

    for (size_t p = 0; p < pixCnt; ++p) {
        uint8_t c0 = 0, c1 = 0, c2 = 0, c3 = 255;
        if (unc.interleaveType == 0) { // Planar
            c0 = rdSample8(0 * pixCnt + p);
            if (nComp >= 3) { c1 = rdSample8(1 * pixCnt + p); c2 = rdSample8(2 * pixCnt + p); }
            if (nComp == 4) c3 = rdSample8(3 * pixCnt + p);
        } else { // Pixel-interleaved
            c0 = rdSample8(p * nComp + 0);
            if (nComp >= 3) { c1 = rdSample8(p * nComp + 1); c2 = rdSample8(p * nComp + 2); }
            if (nComp == 4) c3 = rdSample8(p * nComp + 3);
        }

        uint8_t r = c0, g = c0, b = c0;
        if (nComp >= 3) {
            if (isYuv) YCbCrToRgb8(c0, c1, c2, fullRange, matrixCoeffs, r, g, b);
            else { r = c0; g = c1; b = c2; }
        }
        out.rgba[p * 4 + 0] = r;
        out.rgba[p * 4 + 1] = g;
        out.rgba[p * 4 + 2] = b;
        out.rgba[p * 4 + 3] = c3;
    }
    return true;
}


inline bool DecodeAvc1StillItem(const uint8_t* itemData, size_t itemLen, const std::vector<uint8_t>& avcC, bool fullRange, uint16_t matrixCoeffs, DecodedRgbaTile& out);
inline bool DecodeHvc1StillItem(const uint8_t* itemData, size_t itemLen, const std::vector<uint8_t>& hvcC, bool fullRange, uint16_t matrixCoeffs, DecodedRgbaTile& out);
inline bool DecodeAv01StillItem(const uint8_t* itemData, size_t itemLen, const std::vector<uint8_t>& av1C, bool defaultFullRange, uint16_t defaultMatrix, DecodedRgbaTile& out, bool* outBitstreamCorrupt = nullptr);

inline void ApplyMirrorRgba(DecodedRgbaTile& img, uint8_t axis) {
    // ISO 23008-12 imir: axis == 0 -> top-to-bottom (vertical flip); axis == 1 -> left-to-right (horizontal flip)
    if (img.w == 0 || img.h == 0) return;
    if (axis == 0) {
        for (uint32_t y = 0; y < img.h / 2; ++y) {
            uint32_t oy = img.h - 1 - y;
            for (uint32_t x = 0; x < img.w; ++x) {
                for (int c = 0; c < 4; ++c) {
                    std::swap(img.rgba[(static_cast<size_t>(y) * img.w + x) * 4 + c],
                              img.rgba[(static_cast<size_t>(oy) * img.w + x) * 4 + c]);
                }
            }
        }
    } else {
        for (uint32_t y = 0; y < img.h; ++y) {
            for (uint32_t x = 0; x < img.w / 2; ++x) {
                uint32_t ox = img.w - 1 - x;
                for (int c = 0; c < 4; ++c) {
                    std::swap(img.rgba[(static_cast<size_t>(y) * img.w + x) * 4 + c],
                              img.rgba[(static_cast<size_t>(y) * img.w + ox) * 4 + c]);
                }
            }
        }
    }
}

inline void ApplyRotateCcwRgba(DecodedRgbaTile& img, uint8_t angleCode) {
    // ISO 23008-12 irot: angle * 90 degrees counter-clockwise (1=90 CCW, 2=180, 3=270 CCW)
    angleCode &= 3u;
    if (angleCode == 0 || img.w == 0 || img.h == 0) return;
    uint32_t nw = (angleCode & 1u) ? img.h : img.w;
    uint32_t nh = (angleCode & 1u) ? img.w : img.h;
    std::vector<uint8_t> dst(static_cast<size_t>(nw) * nh * 4);
    for (uint32_t y = 0; y < img.h; ++y) {
        for (uint32_t x = 0; x < img.w; ++x) {
            uint32_t dx = x, dy = y;
            if (angleCode == 1)      { dx = y;              dy = img.w - 1 - x; }
            else if (angleCode == 2) { dx = img.w - 1 - x;  dy = img.h - 1 - y; }
            else if (angleCode == 3) { dx = img.h - 1 - y;  dy = x; }
            std::memcpy(&dst[(static_cast<size_t>(dy) * nw + dx) * 4],
                        &img.rgba[(static_cast<size_t>(y) * img.w + x) * 4], 4);
        }
    }
    img.w = nw; img.h = nh;
    img.rgba = std::move(dst);
}

inline bool IsSupportedHeifBrand(const char b[4]) {
    return std::memcmp(b, "avif", 4) == 0 || std::memcmp(b, "avis", 4) == 0 ||
           std::memcmp(b, "heic", 4) == 0 || std::memcmp(b, "heix", 4) == 0 ||
           std::memcmp(b, "hevc", 4) == 0 || std::memcmp(b, "heim", 4) == 0 ||
           std::memcmp(b, "heis", 4) == 0 || std::memcmp(b, "mif1", 4) == 0 ||
           std::memcmp(b, "msf1", 4) == 0 || std::memcmp(b, "miaf", 4) == 0 ||
           std::memcmp(b, "avci", 4) == 0 || std::memcmp(b, "avcs", 4) == 0;
}


inline bool IsSupportedAvifBrand(const char b[4]) {
    return std::memcmp(b, "avif", 4) == 0 || std::memcmp(b, "avis", 4) == 0;
}

} // namespace AvifHeifDetail

} // namespace Formats
