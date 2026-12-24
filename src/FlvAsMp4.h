#pragma once
// FlvAsMp4.h — lets Media Foundation play Flash Video (.flv) files that hold H.264 video, with AAC or MP3 sound.
//
// Windows has no reader for the FLV container, but it has the decoders for what most FLV files of the last
// fifteen years hold (the files OBS records, old web video downloads). The same compressed frames are legal
// in an MP4 file, which Windows does read. So the tags of the FLV file are indexed, and an MP4 header is built
// whose sample tables point at the frames where they lie inside the FLV file:
//
//     [ftyp] [moov: sample tables made from the FLV tags] [mdat header] [the FLV file, byte for byte]
//
// No media byte is moved or copied; the player hands Windows a stream that serves the header and then the file.
// FLV with Sorenson H.263, VP6 or Screen Video cannot be helped this way: Windows has no decoder for those.
// Sound that is neither AAC nor MP3 (Speex, Nellymoser, ADPCM) is left out: such a file plays without sound.
//
// Formats: Adobe Flash Video File Format Specification 10.1 (tags), ISO/IEC 14496-12 and -14 (boxes).
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

namespace Explorer2::FlvAsMp4 {

struct VideoSample {
    uint64_t offset = 0;        // of the frame's bytes in the FLV file (after the 5-byte AVC tag header)
    uint32_t size = 0;
    uint32_t decodeMs = 0;
    int32_t showAfterMs = 0;    // composition time offset
    bool keyFrame = false;
};

struct AudioSample {
    uint64_t offset = 0;
    uint32_t size = 0;
    uint32_t duration = 0;      // in samples of sound (1024 for a frame of AAC)
};

struct Index {
    std::vector<VideoSample> video;
    std::vector<AudioSample> audio;     // AAC or MP3 frames; empty for any other sound
    std::vector<uint8_t> avcConfig;     // AVCDecoderConfigurationRecord (what an 'avcC' box holds)
    std::vector<uint8_t> aacConfig;     // AudioSpecificConfig
    uint32_t mp3Rate = 0;               // of MP3 sound: samples a second, and channels
    uint32_t mp3Channels = 0;
    uint32_t width = 0, height = 0;     // from the onMetaData tag
    int videoCodec = -1;                // FLV CodecID of the first video tag (7 = AVC); -1: no video
    int audioFormat = -1;               // FLV SoundFormat of the first audio tag (2 = MP3, 10 = AAC); -1: no sound
};

// The header of an MPEG audio Layer III frame: what the four bytes say. False for anything else.
struct Mp3Frame {
    uint32_t rate = 0, channels = 0, samples = 0, bytes = 0;
};
inline bool ReadMp3FrameHeader(const uint8_t* h, Mp3Frame& out) {
    if (h[0] != 0xFF || (h[1] & 0xE0) != 0xE0) return false;
    const int version = (h[1] >> 3) & 3;            // 3: MPEG-1, 2: MPEG-2, 0: MPEG-2.5
    const int layer = (h[1] >> 1) & 3;              // 1: Layer III
    const int bitrateIndex = h[2] >> 4, rateIndex = (h[2] >> 2) & 3;
    if (version == 1 || layer != 1 || bitrateIndex == 0 || bitrateIndex == 15 || rateIndex == 3) return false;
    static const uint32_t kRates[3] = { 44100, 48000, 32000 };
    static const uint32_t kKbps1[15] = { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320 };
    static const uint32_t kKbps2[15] = { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 };
    const bool first = (version == 3);
    out.rate = kRates[rateIndex] >> (first ? 0 : (version == 2 ? 1 : 2));
    out.channels = ((h[3] >> 6) == 3) ? 1 : 2;
    out.samples = first ? 1152 : 576;
    out.bytes = (first ? 144000u : 72000u) * (first ? kKbps1 : kKbps2)[bitrateIndex] / out.rate + ((h[2] >> 1) & 1);
    return true;
}

inline bool LooksLikeFlv(const uint8_t* head, size_t size) {
    return size >= 9 && head[0] == 'F' && head[1] == 'L' && head[2] == 'V' && head[3] == 1;
}

inline const wchar_t* VideoCodecName(int codec) {
    switch (codec) {
    case 2:  return L"Sorenson H.263";
    case 3:  return L"Screen Video";
    case 4:  return L"On2 VP6";
    case 5:  return L"On2 VP6 (alpha)";
    case 6:  return L"Screen Video 2";
    case 7:  return L"H.264";
    case 100: return L"HEVC / AV1 / VP9 (Enhanced FLV)";
    default: return L"?";
    }
}

// Reads the tags of an FLV file through readAt(offset, buffer, count) -> bytes read. False when the file is not FLV.
template <class ReadAt>
inline bool ReadIndex(ReadAt&& readAt, uint64_t fileSize, Index& out) {
    out = Index{};
    uint8_t head[16];
    if (readAt(0, head, 9) != 9 || !LooksLikeFlv(head, 9)) return false;
    uint64_t pos = ((uint64_t(head[5]) << 24) | (uint64_t(head[6]) << 16) | (uint64_t(head[7]) << 8) | head[8]) + 4;
    std::vector<uint8_t> scratch;
    while (pos + 11 <= fileSize) {
        // The tag header and the first bytes of its body in one read
        uint8_t t[16];
        const size_t got = readAt(pos, t, 16);
        if (got < 11) break;
        const int type = t[0] & 0x1F;
        const uint32_t size = (uint32_t(t[1]) << 16) | (uint32_t(t[2]) << 8) | t[3];
        const uint32_t time = (uint32_t(t[4]) << 16) | (uint32_t(t[5]) << 8) | t[6] | (uint32_t(t[7]) << 24);
        const uint64_t body = pos + 11;
        if (body + size > fileSize) break;          // a recording that was cut off: what came before still plays
        const size_t bodyHave = got - 11;           // up to 5 bytes of the body
        if (type == 9 && size >= 1 && bodyHave >= 1) {
            const bool enhanced = (t[11] & 0x80) != 0;
            const int codec = enhanced ? 100 : (t[11] & 0x0F);
            if (out.videoCodec < 0) out.videoCodec = codec;
            if (codec == 7 && size >= 5 && bodyHave >= 5) {
                const int packet = t[12];
                int32_t shift = (int32_t(t[13]) << 16) | (int32_t(t[14]) << 8) | t[15];
                if (shift & 0x800000) shift -= 0x1000000;
                if (packet == 0 && out.avcConfig.empty() && size > 5 && size < 65536) {
                    out.avcConfig.resize(size - 5);
                    if (readAt(body + 5, out.avcConfig.data(), out.avcConfig.size()) != out.avcConfig.size()) out.avcConfig.clear();
                } else if (packet == 1 && size > 5) {
                    out.video.push_back({ body + 5, size - 5, time, shift, (t[11] >> 4) == 1 });
                }
            }
        } else if (type == 8 && size >= 2 && bodyHave >= 2) {
            const int format = t[11] >> 4;
            if (out.audioFormat < 0) out.audioFormat = format;
            if (format == 10) {
                if (t[12] == 0 && out.aacConfig.empty() && size < 4096) {
                    out.aacConfig.resize(size - 2);
                    if (readAt(body + 2, out.aacConfig.data(), out.aacConfig.size()) != out.aacConfig.size()) out.aacConfig.clear();
                } else if (t[12] == 1 && size > 2) {
                    out.audio.push_back({ body + 2, size - 2, 1024 });
                }
            } else if ((format == 2 || format == 14) && size > 4 && bodyHave >= 5) {
                // MP3: a tag holds one frame, or a few of one size; the first frame's header says how long they play
                Mp3Frame frame;
                if (ReadMp3FrameHeader(t + 12, frame) && (out.mp3Rate == 0 || out.mp3Rate == frame.rate)) {
                    out.mp3Rate = frame.rate;
                    if (out.mp3Channels == 0) out.mp3Channels = frame.channels;
                    const uint32_t frames = frame.bytes > 0 ? (size - 1 + frame.bytes / 2) / frame.bytes : 1;
                    out.audio.push_back({ body + 1, size - 1, frame.samples * (frames > 0 ? frames : 1) });
                }
            }
        } else if (type == 18 && size > 0 && size < (1u << 20) && out.width == 0) {
            // onMetaData: an AMF array of named values; width and height are numbers (type 0, a big-endian double)
            scratch.resize(size);
            if (readAt(body, scratch.data(), size) == size) {
                const auto number = [&](const char* key) -> uint32_t {
                    const size_t keyLen = std::strlen(key);
                    for (size_t i = 0; i + 2 + keyLen + 9 <= scratch.size(); ++i) {
                        if (scratch[i] != 0 || scratch[i + 1] != keyLen || std::memcmp(&scratch[i + 2], key, keyLen) != 0 ||
                            scratch[i + 2 + keyLen] != 0) continue;
                        uint64_t bits = 0;
                        for (int k = 0; k < 8; ++k) bits = (bits << 8) | scratch[i + 3 + keyLen + k];
                        double value = 0;
                        std::memcpy(&value, &bits, 8);
                        return (value >= 1 && value <= 16384) ? static_cast<uint32_t>(value) : 0;
                    }
                    return 0;
                };
                out.width = number("width");
                out.height = number("height");
            }
        }
        pos = body + size + 4;
    }
    return true;
}

// Whether the index describes something an MP4 header can be made for: H.264 frames and their configuration
inline bool CanBePresentedAsMp4(const Index& index) {
    return index.videoCodec == 7 && !index.video.empty() && index.avcConfig.size() >= 7 && index.avcConfig[0] == 1;
}

namespace Detail {

using Bytes = std::vector<uint8_t>;

inline void Put16(Bytes& b, uint32_t v) { b.push_back(uint8_t(v >> 8)); b.push_back(uint8_t(v)); }
inline void Put32(Bytes& b, uint32_t v) { Put16(b, v >> 16); Put16(b, v & 0xFFFF); }
inline void Put64(Bytes& b, uint64_t v) { Put32(b, uint32_t(v >> 32)); Put32(b, uint32_t(v)); }
inline void PutZeros(Bytes& b, size_t n) { b.insert(b.end(), n, 0); }
inline void PutBytes(Bytes& b, const Bytes& more) { b.insert(b.end(), more.begin(), more.end()); }
inline void PutTag(Bytes& b, const char* fourcc) { b.insert(b.end(), fourcc, fourcc + 4); }

inline Bytes Box(const char* type, const Bytes& content) {
    Bytes b;
    Put32(b, static_cast<uint32_t>(8 + content.size()));
    PutTag(b, type);
    PutBytes(b, content);
    return b;
}
inline Bytes FullBox(const char* type, uint32_t versionAndFlags, const Bytes& content) {
    Bytes c;
    Put32(c, versionAndFlags);
    PutBytes(c, content);
    return Box(type, c);
}
inline Bytes Concat(std::initializer_list<Bytes> parts) {
    Bytes out;
    for (const Bytes& p : parts) PutBytes(out, p);
    return out;
}

// Runs of equal values, as the time tables of MP4 store them: (count, value) pairs after their number
template <class Values>
inline Bytes RunTable(const Values& values) {
    Bytes runs;
    uint32_t runCount = 0, count = 0, last = 0;
    for (uint32_t v : values) {
        if (count > 0 && v == last) { ++count; continue; }
        if (count > 0) { Put32(runs, count); Put32(runs, last); ++runCount; }
        last = v;
        count = 1;
    }
    if (count > 0) { Put32(runs, count); Put32(runs, last); ++runCount; }
    Bytes table;
    Put32(table, runCount);
    PutBytes(table, runs);
    return table;
}

inline Bytes UnityMatrix() {
    Bytes m;
    for (uint32_t v : { 0x10000u, 0u, 0u, 0u, 0x10000u, 0u, 0u, 0u, 0x40000000u }) Put32(m, v);
    return m;
}

// One sample per chunk: sizes, and the offset of each in the finished stream
template <class Samples>
inline Bytes SizeAndOffsetTables(const Samples& samples, uint64_t base) {
    Bytes stsc;
    for (uint32_t v : { 1u, 1u, 1u, 1u }) Put32(stsc, v);
    Bytes stsz, co64;
    Put32(stsz, 0);
    Put32(stsz, static_cast<uint32_t>(samples.size()));
    Put32(co64, static_cast<uint32_t>(samples.size()));
    for (const auto& s : samples) {
        Put32(stsz, s.size);
        Put64(co64, base + s.offset);
    }
    return Concat({ FullBox("stsc", 0, stsc), FullBox("stsz", 0, stsz), FullBox("co64", 0, co64) });
}

inline Bytes Track(uint32_t id, bool video, uint32_t timescale, uint64_t duration, uint64_t movieDuration,
                   const Bytes& sampleDescription, const Bytes& tables, uint32_t width, uint32_t height) {
    Bytes tkhd;
    for (uint32_t v : { 0u, 0u, id, 0u, static_cast<uint32_t>(movieDuration) }) Put32(tkhd, v);
    PutZeros(tkhd, 8);
    Put16(tkhd, 0); Put16(tkhd, 0); Put16(tkhd, video ? 0 : 0x0100); Put16(tkhd, 0);
    PutBytes(tkhd, UnityMatrix());
    Put32(tkhd, width << 16);
    Put32(tkhd, height << 16);

    Bytes mdhd;
    for (uint32_t v : { 0u, 0u, timescale, static_cast<uint32_t>(duration) }) Put32(mdhd, v);
    Put16(mdhd, 0x55C4);        // language: undetermined
    Put16(mdhd, 0);

    Bytes hdlr;
    Put32(hdlr, 0);
    PutTag(hdlr, video ? "vide" : "soun");
    PutZeros(hdlr, 12);
    const char name[] = "Explorer2";
    hdlr.insert(hdlr.end(), name, name + sizeof(name));

    const Bytes mediaHeader = video ? FullBox("vmhd", 1, Bytes(8, 0)) : FullBox("smhd", 0, Bytes(4, 0));
    Bytes dref;
    Put32(dref, 1);
    PutBytes(dref, FullBox("url ", 1, {}));       // the media is in this file
    const Bytes dinf = Box("dinf", FullBox("dref", 0, dref));
    const Bytes stbl = Box("stbl", Concat({ sampleDescription, tables }));
    return Box("trak", Concat({ FullBox("tkhd", 7, tkhd),
                                Box("mdia", Concat({ FullBox("mdhd", 0, mdhd), FullBox("hdlr", 0, hdlr),
                                                     Box("minf", Concat({ mediaHeader, dinf, stbl })) })) }));
}

// An MPEG-4 descriptor: tag, length (four bytes, as most writers do), content
inline Bytes Descriptor(uint8_t tag, const Bytes& content) {
    Bytes d{ tag, 0x80, 0x80, 0x80, static_cast<uint8_t>(content.size()) };
    PutBytes(d, content);
    return d;
}

inline Bytes Movie(const Index& index, uint64_t base) {
    // Video: times in milliseconds, as the FLV tags give them
    std::vector<uint32_t> steps, shifts;
    steps.reserve(index.video.size());
    bool anyShift = false;
    for (size_t i = 0; i < index.video.size(); ++i) {
        const uint32_t now = index.video[i].decodeMs;
        const uint32_t next = (i + 1 < index.video.size()) ? index.video[i + 1].decodeMs : now;
        steps.push_back(i + 1 < index.video.size() ? (next > now ? next - now : 0) : (steps.empty() ? 40 : steps.back()));
        shifts.push_back(index.video[i].showAfterMs > 0 ? static_cast<uint32_t>(index.video[i].showAfterMs) : 0);
        anyShift = anyShift || shifts.back() != 0;
    }
    uint64_t videoDuration = 0;
    for (uint32_t s : steps) videoDuration += s;

    Bytes entry;                                    // visual sample entry 'avc1'
    PutZeros(entry, 6); Put16(entry, 1); PutZeros(entry, 16);
    Put16(entry, index.width); Put16(entry, index.height);
    Put32(entry, 0x00480000); Put32(entry, 0x00480000);
    PutZeros(entry, 4); Put16(entry, 1); PutZeros(entry, 32);
    Put16(entry, 0x18); Put16(entry, 0xFFFF);
    PutBytes(entry, Box("avcC", index.avcConfig));
    Bytes stsd;
    Put32(stsd, 1);
    PutBytes(stsd, Box("avc1", entry));

    Bytes keys;
    uint32_t keyCount = 0;
    for (size_t i = 0; i < index.video.size(); ++i) {
        if (index.video[i].keyFrame) { Put32(keys, static_cast<uint32_t>(i + 1)); ++keyCount; }
    }
    Bytes stss;
    Put32(stss, keyCount);
    PutBytes(stss, keys);

    Bytes videoTables = FullBox("stts", 0, RunTable(steps));
    if (anyShift) PutBytes(videoTables, FullBox("ctts", 0, RunTable(shifts)));
    PutBytes(videoTables, FullBox("stss", 0, stss));
    PutBytes(videoTables, SizeAndOffsetTables(index.video, base));
    Bytes tracks = Track(1, true, 1000, videoDuration, videoDuration, FullBox("stsd", 0, stsd), videoTables, index.width, index.height);

    // Sound: AAC or MP3, times in samples of sound
    const bool aac = index.audioFormat == 10 && index.aacConfig.size() >= 2 && index.aacConfig.size() < 64;
    const bool mp3 = (index.audioFormat == 2 || index.audioFormat == 14) && index.mp3Rate != 0;
    if ((aac || mp3) && !index.audio.empty()) {
        static const uint32_t kRates[] = { 96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350 };
        const uint32_t rateIndex = aac ? ((index.aacConfig[0] & 7u) << 1) | (index.aacConfig[1] >> 7) : 0;
        const uint32_t rate = mp3 ? index.mp3Rate : (rateIndex < 13 ? kRates[rateIndex] : 44100);
        const uint32_t channels = mp3 ? index.mp3Channels : ((index.aacConfig[1] >> 3) & 0x0F);
        std::vector<uint32_t> lengths;
        lengths.reserve(index.audio.size());
        uint64_t audioDuration = 0;
        for (const AudioSample& s : index.audio) {
            lengths.push_back(s.duration);
            audioDuration += s.duration;
        }

        // The kind of sound, as MPEG-4 numbers it: AAC, MPEG-1 audio (MP3 from 32 kHz up), MPEG-2 audio (below)
        Bytes decoderConfig{ static_cast<uint8_t>(aac ? 0x40 : (rate >= 32000 ? 0x6B : 0x69)), 0x15, 0, 0, 0 };
        Put32(decoderConfig, 0);
        Put32(decoderConfig, 0);
        if (aac) PutBytes(decoderConfig, Descriptor(0x05, index.aacConfig));
        Bytes es;
        Put16(es, 2);
        es.push_back(0);
        PutBytes(es, Descriptor(0x04, decoderConfig));
        PutBytes(es, Descriptor(0x06, Bytes{ 0x02 }));

        Bytes sound;                                    // audio sample entry 'mp4a'
        PutZeros(sound, 6); Put16(sound, 1); PutZeros(sound, 8);
        Put16(sound, channels ? channels : 2); Put16(sound, 16); Put16(sound, 0); Put16(sound, 0);
        Put32(sound, rate << 16);
        PutBytes(sound, FullBox("esds", 0, Descriptor(0x03, es)));
        Bytes soundStsd;
        Put32(soundStsd, 1);
        PutBytes(soundStsd, Box("mp4a", sound));

        Bytes soundTables = FullBox("stts", 0, RunTable(lengths));
        PutBytes(soundTables, SizeAndOffsetTables(index.audio, base));
        PutBytes(tracks, Track(2, false, rate, audioDuration, audioDuration * 1000 / rate, FullBox("stsd", 0, soundStsd), soundTables, 0, 0));
    }

    Bytes mvhd;
    for (uint32_t v : { 0u, 0u, 1000u, static_cast<uint32_t>(videoDuration), 0x10000u }) Put32(mvhd, v);
    Put16(mvhd, 0x0100);
    PutZeros(mvhd, 10);
    PutBytes(mvhd, UnityMatrix());
    PutZeros(mvhd, 24);
    Put32(mvhd, 3);                                 // next track ID
    return Box("moov", Concat({ FullBox("mvhd", 0, mvhd), tracks }));
}

} // namespace Detail

// The bytes to put in front of the FLV file so that the two together are an MP4 file. False when the index holds
// nothing that can be presented that way (CanBePresentedAsMp4).
inline bool BuildMp4Header(const Index& index, uint64_t flvSize, std::vector<uint8_t>& header) {
    using namespace Detail;
    header.clear();
    if (!CanBePresentedAsMp4(index)) return false;
    Bytes brands;
    PutTag(brands, "isom");
    Put32(brands, 0x200);
    for (const char* b : { "isom", "iso2", "avc1", "mp41" }) PutTag(brands, b);
    const Bytes ftyp = Box("ftyp", brands);
    // (the size of 'moov' does not depend on the offsets in it: they are 64-bit whatever their value)
    const uint64_t base = ftyp.size() + Movie(index, 0).size() + 16;
    Bytes mdatHeader;
    Put32(mdatHeader, 1);
    PutTag(mdatHeader, "mdat");
    Put64(mdatHeader, 16 + flvSize);
    header = Concat({ ftyp, Movie(index, base), mdatHeader });
    return header.size() == base;
}

} // namespace Explorer2::FlvAsMp4
