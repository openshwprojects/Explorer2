#pragma once
// MediaSniff.h — what the player must know about a film before Media Foundation gets it.
//
// The H.264 decoder of Windows takes 8-bit 4:2:0 video only (the Baseline, Main and High profiles). Given High 10
// (10-bit, usual for anime releases), High 4:2:2 or High 4:4:4 it does not fail: it stops answering, and with it
// every call the player makes afterwards (Pause, SetSource, Shutdown), so the window freezes. Such a file is
// therefore told apart here, from the profile its container records, and never handed over.
//
//   MP4 / MOV / 3GP   the 'avcC' box of the video sample entry (ISO/IEC 14496-15): version 1, then profile_idc
//   Matroska          the CodecPrivate of a V_MPEG4/ISO/AVC track holds the same record
#include <cstdint>
#include <cstring>

namespace Explorer2::MediaSniff {

// profile_idc values the Windows decoder does not take
inline bool IsH264ProfileWindowsCannotDecode(uint8_t profile) {
    return profile == 110 || profile == 122 || profile == 144 || profile == 244;
}

inline const wchar_t* H264ProfileName(uint8_t profile) {
    switch (profile) {
    case 66:  return L"Baseline";
    case 77:  return L"Main";
    case 88:  return L"Extended";
    case 100: return L"High";
    case 110: return L"High 10 (10-bit)";
    case 122: return L"High 4:2:2";
    case 144: return L"High 4:4:4";
    case 244: return L"High 4:4:4 Predictive";
    default:  return L"";
    }
}

// profile_idc in an 'avcC' box found in `data` (the 'moov' box of an MP4 family file, or any part of the file that
// holds it); 0 when there is none
inline uint8_t H264ProfileInMp4Boxes(const uint8_t* data, size_t size) {
    for (size_t i = 4; i + 8 <= size; ++i) {
        if (data[i] != 'a' || std::memcmp(data + i, "avcC", 4) != 0) continue;
        const uint32_t boxSize = (uint32_t(data[i - 4]) << 24) | (uint32_t(data[i - 3]) << 16) | (uint32_t(data[i - 2]) << 8) | data[i - 1];
        if (boxSize >= 15 && boxSize < 65536 && data[i + 4] == 1) return data[i + 5];
    }
    return 0;
}

// profile_idc of the first H.264 track in the head of a Matroska file (the Tracks element lies before the first
// Cluster); 0 when there is none
inline uint8_t H264ProfileInMatroskaHead(const uint8_t* data, size_t size) {
    static const char kCodec[] = "V_MPEG4/ISO/AVC";
    const size_t codecLen = sizeof(kCodec) - 1;
    for (size_t i = 0; i + codecLen <= size; ++i) {
        if (data[i] != 'V' || std::memcmp(data + i, kCodec, codecLen) != 0) continue;
        // CodecPrivate (ID 0x63A2), somewhere in the rest of this TrackEntry: its size, then the avcC record
        const size_t end = (size - i > 65536) ? i + 65536 : size;
        for (size_t p = i + codecLen; p + 10 <= end; ++p) {
            if (data[p] != 0x63 || data[p + 1] != 0xA2) continue;
            size_t at = p + 2;
            const uint8_t first = data[at];
            size_t sizeLen = 1;
            while (sizeLen <= 8 && !(first & (0x80u >> (sizeLen - 1)))) ++sizeLen;
            if (sizeLen > 4 || at + sizeLen + 4 > end) continue;
            uint64_t payload = first & (0xFFu >> sizeLen);
            for (size_t k = 1; k < sizeLen; ++k) payload = (payload << 8) | data[at + k];
            at += sizeLen;
            if (payload >= 7 && payload < 65536 && data[at] == 1 && (data[at + 4] & 0xFC) == 0xFC) return data[at + 1];
        }
        return 0;
    }
    return 0;
}

} // namespace Explorer2::MediaSniff
