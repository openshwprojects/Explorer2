#pragma once
// AndroidResChunkCommon.h — Shared ResStringPool (UTF-8 & UTF-16LE) and Res_value decoder
// for Android Binary XML (.axml) and Android Resource Table (.arsc) inspectors.

namespace Formats::AndroidResCommon {

struct ResStringPool {
    std::vector<std::wstring> strings;

    std::wstring Get(uint32_t idx) const {
        return (idx < strings.size()) ? strings[idx] : std::wstring{};
    }
};

inline size_t DecodeAndroidLength8(const uint8_t* p, size_t avail, size_t& adv) noexcept {
    if (avail < 1u) { adv = 0u; return 0u; }
    const uint8_t b0 = p[0];
    if ((b0 & 0x80u) == 0u) {
        adv = 1u;
        return b0;
    }
    if (avail < 2u) { adv = 0u; return 0u; }
    adv = 2u;
    return ((static_cast<size_t>(b0 & 0x7Fu) << 8) | p[1]);
}

inline size_t DecodeAndroidLength16(const uint8_t* p, size_t avail, size_t& adv) noexcept {
    if (avail < 2u) { adv = 0u; return 0u; }
    const uint16_t u0 = ByteIO::RdU16LE(p);
    if ((u0 & 0x8000u) == 0u) {
        adv = 2u;
        return u0;
    }
    if (avail < 4u) { adv = 0u; return 0u; }
    adv = 4u;
    return ((static_cast<size_t>(u0 & 0x7FFFu) << 16) | ByteIO::RdU16LE(p + 2u));
}

inline bool ParseResStringPool(const uint8_t* chunk, size_t chunkSize, ResStringPool& outPool) {
    outPool.strings.clear();
    if (!chunk || chunkSize < 28u) return false;
    const uint16_t type   = ByteIO::RdU16LE(chunk + 0u);
    const uint16_t hdrSz  = ByteIO::RdU16LE(chunk + 2u);
    const uint32_t totSz  = ByteIO::RdU32LE(chunk + 4u);
    if (type != 0x0001u || hdrSz < 28u || totSz < hdrSz || totSz > chunkSize) return false;

    const uint32_t strCount   = ByteIO::RdU32LE(chunk + 8u);
    const uint32_t flags      = ByteIO::RdU32LE(chunk + 16u);
    const uint32_t stringsOff = ByteIO::RdU32LE(chunk + 20u);

    if (strCount == 0u) return true;
    if (strCount > 500000u || stringsOff < hdrSz || stringsOff > totSz) return false;
    if (static_cast<uint64_t>(strCount) * 4ULL > totSz - hdrSz) return false;

    const bool isUtf8 = (flags & (1u << 8)) != 0u;
    outPool.strings.resize(strCount);

    for (uint32_t i = 0u; i < strCount; ++i) {
        const uint32_t rel = ByteIO::RdU32LE(chunk + hdrSz + static_cast<size_t>(i) * 4u);
        if (rel > totSz - stringsOff) continue;
        const uint8_t* sp = chunk + stringsOff + rel;
        const size_t avail = totSz - stringsOff - rel;

        if (isUtf8) {
            size_t a1 = 0u, a2 = 0u;
            (void)DecodeAndroidLength8(sp, avail, a1);
            if (a1 == 0u || a1 >= avail) continue;
            const size_t byteLen = DecodeAndroidLength8(sp + a1, avail - a1, a2);
            if (a2 == 0u || byteLen > avail - a1 - a2) continue;
            outPool.strings[i] = PathUtils::Utf8ToWide(
                std::string_view(reinterpret_cast<const char*>(sp + a1 + a2), std::min<size_t>(byteLen, 4096u)));
        } else {
            size_t a1 = 0u;
            const size_t charLen = DecodeAndroidLength16(sp, avail, a1);
            if (a1 == 0u || charLen > (avail - a1) / 2u) continue;
            outPool.strings[i] = ReaderText::DecodeUtf16Span(sp + a1, std::min<size_t>(charLen, 4096u), false);
        }
    }
    return true;
}

inline std::wstring FormatResValue(uint8_t dataType, uint32_t dataVal, const ResStringPool& strPool) {
    wchar_t buf[64]{};
    switch (dataType) {
    case 0x00u: return (dataVal == 0u) ? L"@null" : L"@empty";
    case 0x01u: swprintf_s(buf, L"@0x%08X", dataVal); return buf;
    case 0x02u: swprintf_s(buf, L"?0x%08X", dataVal); return buf;
    case 0x03u: return strPool.Get(dataVal);
    case 0x04u: {
        float f = 0.0f;
        std::memcpy(&f, &dataVal, 4);
        swprintf_s(buf, L"%.6g", f);
        return buf;
    }
    case 0x05u: {
        static constexpr const wchar_t* kDimUnits[8] = { L"px", L"dp", L"sp", L"pt", L"in", L"mm", L"", L"" };
        static constexpr float kRadixMult[4] = { 1.0f / 1.0f, 1.0f / 128.0f, 1.0f / 32768.0f, 1.0f / 8388608.0f };
        const int32_t mant = static_cast<int32_t>(dataVal & 0xFFFFFF00u) >> 8;
        const uint32_t radix = (dataVal >> 4) & 3u;
        const uint32_t unit  = dataVal & 7u;
        swprintf_s(buf, L"%.4g%ls", static_cast<float>(mant) * kRadixMult[radix], kDimUnits[unit]);
        return buf;
    }
    case 0x10u: return std::to_wstring(static_cast<int32_t>(dataVal));
    case 0x11u: swprintf_s(buf, L"0x%X", dataVal); return buf;
    case 0x12u: return (dataVal != 0u) ? L"true" : L"false";
    case 0x1Cu:
    case 0x1Du:
    case 0x1Eu:
    case 0x1Fu: swprintf_s(buf, L"#%08X", dataVal); return buf;
    default:    swprintf_s(buf, L"(type=0x%02X) 0x%08X", dataType, dataVal); return buf;
    }
}

} // namespace Formats::AndroidResCommon
