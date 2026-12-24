#pragma once
// UnixCompressLzw.h — UNIX compress (.Z) LZW streams, and telling a TAR block
// Part of EdaFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailSiliconAndBusEda {

// Decompresses UNIX compress (.Z, 0x1F 0x9D) streams found in legacy ODB++ layer features.Z
inline bool DecompressUnixLzw(const uint8_t* src, size_t srcLen, std::vector<uint8_t>& out, size_t maxOut = 32 * 1024 * 1024) {
    out.clear();
    if (!src || srcLen < 3 || src[0] != 0x1F || src[1] != 0x9D) return false;
    int maxBits = src[2] & 0x1F;
    bool blockMode = (src[2] & 0x80) != 0;
    if (maxBits < 9 || maxBits > 16) return false;

    const int maxCodeLimit = 1 << maxBits;
    std::vector<uint16_t> prefix(maxCodeLimit, 0);
    std::vector<uint8_t> suffix(maxCodeLimit, 0);
    std::vector<uint8_t> stack;
    stack.reserve(4096);
    for (int i = 0; i < 256; ++i) suffix[i] = static_cast<uint8_t>(i);

    int nBits = 9;
    int maxCode = (1 << nBits) - 1;
    int freeEnt = blockMode ? 257 : 256;
    size_t bitPos = 24;
    size_t clearBitPos = 24;

    auto readCode = [&]() -> int {
        size_t byteOff = bitPos >> 3;
        if (byteOff >= srcLen) return -1;
        uint32_t raw = src[byteOff];
        if (byteOff + 1 < srcLen) raw |= static_cast<uint32_t>(src[byteOff + 1]) << 8;
        if (byteOff + 2 < srcLen) raw |= static_cast<uint32_t>(src[byteOff + 2]) << 16;
        int shift = static_cast<int>(bitPos & 7);
        if ((bitPos + static_cast<size_t>(nBits)) > srcLen * 8) return -1;
        bitPos += static_cast<size_t>(nBits);
        return static_cast<int>((raw >> shift) & ((1u << nBits) - 1u));
    };

    int oldCode = readCode();
    if (oldCode < 0 || oldCode >= 256) return oldCode < 0;
    uint8_t finChar = static_cast<uint8_t>(oldCode);
    out.push_back(finChar);

    while (out.size() < maxOut) {
        if (freeEnt > maxCode && nBits < maxBits) {
            // Align to nBits*8 block boundary per UNIX compress spec
            size_t bitsSinceClear = bitPos - clearBitPos;
            size_t blockBits = static_cast<size_t>(nBits) * 8;
            size_t rem = bitsSinceClear % blockBits;
            if (rem != 0) bitPos += (blockBits - rem);
            clearBitPos = bitPos;
            ++nBits;
            maxCode = (nBits == maxBits) ? maxCodeLimit : ((1 << nBits) - 1);
        }
        int code = readCode();
        if (code < 0) break;
        if (code == 256 && blockMode) {
            size_t bitsSinceClear = bitPos - clearBitPos;
            size_t blockBits = static_cast<size_t>(nBits) * 8;
            size_t rem = bitsSinceClear % blockBits;
            if (rem != 0) bitPos += (blockBits - rem);
            clearBitPos = bitPos;
            nBits = 9;
            maxCode = (1 << nBits) - 1;
            freeEnt = 257;
            oldCode = readCode();
            if (oldCode < 0) break;
            if (oldCode >= 256) return false;
            finChar = static_cast<uint8_t>(oldCode);
            out.push_back(finChar);
            continue;
        }
        int inCode = code;
        stack.clear();
        if (code >= freeEnt) {
            if (code > freeEnt) return false;
            stack.push_back(finChar);
            code = oldCode;
        }
        int guard = 0;
        while (code >= 256 && guard++ < maxCodeLimit) {
            stack.push_back(suffix[code]);
            code = prefix[code];
        }
        finChar = suffix[code];
        stack.push_back(finChar);
        for (size_t k = stack.size(); k > 0 && out.size() < maxOut; --k) {
            out.push_back(stack[k - 1]);
        }
        if (freeEnt < maxCodeLimit) {
            prefix[freeEnt] = static_cast<uint16_t>(oldCode);
            suffix[freeEnt] = finChar;
            ++freeEnt;
        }
        oldCode = inCode;
    }
    return !out.empty();
}

inline std::string UnpackMaybeCompressedText(const uint8_t* bytes, size_t len) {
    if (!bytes || len == 0) return {};
    std::vector<uint8_t> dec;
    if (len >= 10 && bytes[0] == 0x1F && bytes[1] == 0x8B) {
        if (ZipDeflate::InflateGzip(bytes, len, dec, 32 * 1024 * 1024)) {
            return std::string(reinterpret_cast<const char*>(dec.data()), dec.size());
        }
    }
    if (len >= 3 && bytes[0] == 0x1F && bytes[1] == 0x9D) {
        if (DecompressUnixLzw(bytes, len, dec, 32 * 1024 * 1024)) {
            return std::string(reinterpret_cast<const char*>(dec.data()), dec.size());
        }
    }
    if (len >= 6 && (bytes[0] & 0x0F) == 0x08 && ((static_cast<uint16_t>(bytes[0]) * 256u + bytes[1]) % 31u) == 0) {
        if (ZipDeflate::InflateZlib(bytes, len, dec, 32 * 1024 * 1024)) {
            return std::string(reinterpret_cast<const char*>(dec.data()), dec.size());
        }
    }
    return std::string(reinterpret_cast<const char*>(bytes), len);
}

inline bool LooksLikeTarBlock(const uint8_t* data, size_t size) {
    if (size < 512) return false;
    if (std::memcmp(data + 257, "ustar", 5) == 0) return true;
    // Also accept classic V7 tar headers with valid octal checksum and printable ASCII path
    if (data[0] < 32 || data[0] >= 127) return false;
    uint32_t storedChk = 0;
    bool hasOct = false;
    for (size_t i = 148; i < 156; ++i) {
        if (data[i] >= '0' && data[i] <= '7') {
            storedChk = (storedChk << 3) | static_cast<uint32_t>(data[i] - '0');
            hasOct = true;
        }
    }
    if (!hasOct) return false;
    uint32_t sumU = 0;
    int32_t sumS = 0;
    for (size_t i = 0; i < 512; ++i) {
        uint8_t b = (i >= 148 && i < 156) ? 0x20u : data[i];
        sumU += b;
        sumS += static_cast<int8_t>(b);
    }
    return (storedChk == sumU || static_cast<int32_t>(storedChk) == sumS);
}

} // namespace DetailSiliconAndBusEda
} // namespace Formats
