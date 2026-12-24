#pragma once
// Digest.h — SHA-256 and MD5, for the checksums that files carry

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace Explorer2::Digest {

namespace Detail {

inline uint32_t Rotr(uint32_t v, int n) { return (v >> n) | (v << (32 - n)); }
inline uint32_t Rotl(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }

// Both hash blocks of 64 bytes and end with a 1 bit, zeros and the length in bits
template <class Block>
inline void Blocks(const uint8_t* p, size_t n, bool bigEndianLength, Block&& block) {
    size_t at = 0;
    for (; n - at >= 64u; at += 64u) block(p + at);
    uint8_t tail[128] = {};
    const size_t rest = n - at;
    if (rest > 0u) std::memcpy(tail, p + at, rest);
    tail[rest] = 0x80u;
    const size_t total = rest + 9u <= 64u ? 64u : 128u;
    const uint64_t bits = static_cast<uint64_t>(n) * 8u;
    for (size_t i = 0; i < 8u; ++i) {
        tail[total - 8u + i] = static_cast<uint8_t>(bits >> (8u * (bigEndianLength ? 7u - i : i)));
    }
    for (size_t t = 0; t < total; t += 64u) block(tail + t);
}

} // namespace Detail

inline std::array<uint8_t, 32> Sha256(const uint8_t* p, size_t n) {
    static constexpr uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };
    uint32_t h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    Detail::Blocks(p, n, true, [&h](const uint8_t* b) {
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = (uint32_t(b[4 * i]) << 24) | (uint32_t(b[4 * i + 1]) << 16) | (uint32_t(b[4 * i + 2]) << 8) | b[4 * i + 3];
        }
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = Detail::Rotr(w[i - 15], 7) ^ Detail::Rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = Detail::Rotr(w[i - 2], 17) ^ Detail::Rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t s[8];
        std::memcpy(s, h, sizeof(s));
        for (int i = 0; i < 64; ++i) {
            const uint32_t t1 = s[7] + (Detail::Rotr(s[4], 6) ^ Detail::Rotr(s[4], 11) ^ Detail::Rotr(s[4], 25)) +
                                ((s[4] & s[5]) ^ (~s[4] & s[6])) + k[i] + w[i];
            const uint32_t t2 = (Detail::Rotr(s[0], 2) ^ Detail::Rotr(s[0], 13) ^ Detail::Rotr(s[0], 22)) +
                                ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
            for (int j = 7; j > 0; --j) s[j] = s[j - 1];
            s[4] += t1;
            s[0] = t1 + t2;
        }
        for (int i = 0; i < 8; ++i) h[i] += s[i];
    });
    std::array<uint8_t, 32> out{};
    for (size_t i = 0; i < 32u; ++i) out[i] = static_cast<uint8_t>(h[i / 4u] >> (24u - 8u * (i % 4u)));
    return out;
}

inline std::array<uint8_t, 16> Md5(const uint8_t* p, size_t n) {
    static constexpr uint32_t k[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391 };
    static constexpr int turns[4][4] = { { 7, 12, 17, 22 }, { 5, 9, 14, 20 }, { 4, 11, 16, 23 }, { 6, 10, 15, 21 } };
    uint32_t h[4] = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476 };
    Detail::Blocks(p, n, false, [&h](const uint8_t* b) {
        uint32_t w[16];
        for (int i = 0; i < 16; ++i) {
            w[i] = b[4 * i] | (uint32_t(b[4 * i + 1]) << 8) | (uint32_t(b[4 * i + 2]) << 16) | (uint32_t(b[4 * i + 3]) << 24);
        }
        uint32_t s[4] = { h[0], h[1], h[2], h[3] };
        for (int i = 0; i < 64; ++i) {
            uint32_t f = 0;
            int g = 0;
            switch (i / 16) {
            case 0:  f = (s[1] & s[2]) | (~s[1] & s[3]); g = i; break;
            case 1:  f = (s[3] & s[1]) | (~s[3] & s[2]); g = (5 * i + 1) % 16; break;
            case 2:  f = s[1] ^ s[2] ^ s[3]; g = (3 * i + 5) % 16; break;
            default: f = s[2] ^ (s[1] | ~s[3]); g = (7 * i) % 16; break;
            }
            const uint32_t sum = f + s[0] + k[i] + w[g];
            s[0] = s[3];
            s[3] = s[2];
            s[2] = s[1];
            s[1] += Detail::Rotl(sum, turns[i / 16][i % 4]);
        }
        for (int i = 0; i < 4; ++i) h[i] += s[i];
    });
    std::array<uint8_t, 16> out{};
    for (size_t i = 0; i < 16u; ++i) out[i] = static_cast<uint8_t>(h[i / 4u] >> (8u * (i % 4u)));
    return out;
}

} // namespace Explorer2::Digest
