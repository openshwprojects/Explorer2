// FormatTestsMedia.cpp — Stage 15 self-tests of the built-in player ("15.media"): which extensions it takes, the
// check that keeps H.264 video the Windows decoder hangs on away from it, and that a file which cannot be played
// is reported as such instead of looking like a silent player.
#include "SelfTestCommon.h"
#include "FlvAsMp4.h"
#include "MediaConvert.h"
#include "MediaExtensions.h"
#include "MediaPlayer.h"
#include "MediaSniff.h"
#include "PathUtils.h"
#include "ToolProcess.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace Explorer2::SelfTestSuite {

namespace {

using Bytes = std::vector<uint8_t>;

void Put32(Bytes& b, uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8) b.push_back(static_cast<uint8_t>(v >> shift));
}
void PutText(Bytes& b, const char* s) { b.insert(b.end(), s, s + std::strlen(s)); }

// An ISO base media box: size, type, content
Bytes Box(const char* type, const Bytes& content) {
    Bytes b;
    Put32(b, static_cast<uint32_t>(8 + content.size()));
    PutText(b, type);
    b.insert(b.end(), content.begin(), content.end());
    return b;
}
Bytes Joined(std::initializer_list<Bytes> parts) {
    Bytes out;
    for (const Bytes& p : parts) out.insert(out.end(), p.begin(), p.end());
    return out;
}

// The decoder configuration record of an H.264 track: version 1, profile, compatibility, level, NAL length size,
// then one (empty) sequence parameter set and no picture parameter set
Bytes AvcConfig(uint8_t profile) { return Bytes{ 1, profile, 0, 40, 0xFF, 0xE1, 0, 0, 0 }; }

// The skeleton of an MP4 file with one H.264 track: only the boxes on the way to 'avcC' carry anything
Bytes Mp4WithH264(uint8_t profile, bool mediaDataFirst) {
    Bytes ftyp = Box("ftyp", Bytes{ 'i', 's', 'o', 'm', 0, 0, 2, 0, 'i', 's', 'o', 'm', 'a', 'v', 'c', '1' });
    Bytes sampleEntry(78, 0);                       // the fixed part of a visual sample entry
    const Bytes avcC = Box("avcC", AvcConfig(profile));
    sampleEntry.insert(sampleEntry.end(), avcC.begin(), avcC.end());
    Bytes stsdContent(8, 0);
    stsdContent[7] = 1;                             // one entry
    const Bytes avc1 = Box("avc1", sampleEntry);
    stsdContent.insert(stsdContent.end(), avc1.begin(), avc1.end());
    const Bytes moov = Box("moov", Box("trak", Box("mdia", Box("minf", Box("stbl", Box("stsd", stsdContent))))));
    const Bytes mdat = Box("mdat", Bytes(4096, 0x5A));
    return mediaDataFirst ? Joined({ ftyp, mdat, moov }) : Joined({ ftyp, moov, mdat });
}

// The head of a Matroska file with one video track: EBML header, then a TrackEntry with its codec and its
// CodecPrivate (element sizes are one byte; the readers of the test do not need more)
Bytes MatroskaWithVideo(const char* codecId, const Bytes& codecPrivate) {
    Bytes b{ 0x1A, 0x45, 0xDF, 0xA3, 0x83, 0x42, 0x82, 0x80 };           // EBML { DocType "" }
    b.insert(b.end(), { 0x18, 0x53, 0x80, 0x67, 0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF });   // Segment, size unknown
    b.insert(b.end(), { 0x16, 0x54, 0xAE, 0x6B, 0xFF, 0xAE, 0xFF });       // Tracks, TrackEntry (sizes unknown)
    b.insert(b.end(), { 0xD7, 0x81, 0x01, 0x83, 0x81, 0x01 });             // TrackNumber 1, TrackType video
    b.push_back(0x86);                                                      // CodecID
    b.push_back(static_cast<uint8_t>(0x80 | std::strlen(codecId)));
    PutText(b, codecId);
    b.insert(b.end(), { 0x23, 0xE3, 0x83, 0x84, 0x02, 0x62, 0x5A, 0x00 });  // DefaultDuration
    b.insert(b.end(), { 0x63, 0xA2, static_cast<uint8_t>(0x80 | codecPrivate.size()) });
    b.insert(b.end(), codecPrivate.begin(), codecPrivate.end());
    b.insert(b.end(), 64, 0);
    return b;
}

// One second of silence: 8 kHz, 8-bit, mono
Bytes SilentWav() {
    const uint32_t samples = 8000;
    Bytes b;
    const auto le32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back(static_cast<uint8_t>(v >> (8 * i))); };
    const auto le16 = [&](uint16_t v) { b.push_back(static_cast<uint8_t>(v)); b.push_back(static_cast<uint8_t>(v >> 8)); };
    PutText(b, "RIFF"); le32(36 + samples); PutText(b, "WAVEfmt "); le32(16);
    le16(1); le16(1); le32(8000); le32(8000); le16(1); le16(8);
    PutText(b, "data"); le32(samples);
    b.insert(b.end(), samples, 0x80);
    return b;
}

bool WriteBytes(const std::wstring& path, const Bytes& bytes) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL ok = WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
    CloseHandle(h);
    return ok && written == bytes.size();
}

void TestExtensions(TestCounter& tc) {
    bool videoOk = true;
    for (const wchar_t* ext : { L".mp4", L".m4v", L".mov", L".qt", L".f4v", L".3gp", L".3gpp", L".3g2", L".3gp2", L".mkv",
                                L".webm", L".avi", L".divx", L".wmv", L".m2ts", L".flv" }) {
        videoOk = videoOk && IsVideoExtension(ext) && !IsAudioExtension(ext);
    }
    tc.Record(videoOk, L"Stage15.Media.Extensions_Video");
    bool audioOk = true;
    for (const wchar_t* ext : { L".mp3", L".mp2", L".wav", L".flac", L".ogg", L".oga", L".opus", L".m4a", L".aac", L".ac3",
                                L".wma", L".mka", L".weba" }) {
        audioOk = audioOk && IsAudioExtension(ext) && !IsVideoExtension(ext);
    }
    tc.Record(audioOk, L"Stage15.Media.Extensions_Audio");
    // What Windows cannot play, and what is another format here, does not open the player
    bool restOk = true;
    for (const wchar_t* ext : { L".rm", L".rmvb", L".mxf", L".ogv", L".mpg", L".vob", L".ts", L".mts", L".asf",
                                L".mod", L".amr", L".txt", L"" }) {
        restOk = restOk && !IsVideoExtension(ext) && !IsAudioExtension(ext);
    }
    tc.Record(restOk, L"Stage15.Media.Extensions_NotForThePlayer");
    // ... except where ffmpeg can convert the first of them; the others stay what they are
    const bool before = MediaConverterPresent().exchange(true);
    bool withConverter = true;
    for (const wchar_t* ext : { L".rm", L".rmvb", L".mxf", L".ogv", L".mpg", L".vob" }) withConverter = withConverter && IsVideoExtension(ext) && !IsAudioExtension(ext);
    for (const wchar_t* ext : { L".ts", L".mts", L".asf", L".mod", L".amr", L".txt", L"" }) withConverter = withConverter && !IsVideoExtension(ext);
    MediaConverterPresent() = before;
    for (const wchar_t* ext : { L".rm", L".rmvb", L".mxf", L".ogv", L".ogm", L".dv" }) withConverter = withConverter && IsUnknownToWindows(ext) && IsConvertibleVideoExtension(ext);
    for (const wchar_t* ext : { L".mp4", L".mkv", L".mpg", L".flv" }) withConverter = withConverter && !IsUnknownToWindows(ext);
    tc.Record(withConverter && !before, L"Stage15.Media.Extensions_MoreWithAConverter");
}

// What ffmpeg is told and how its answers are read (MediaConvert.h). Its own work is not tested here: it is not part
// of Explorer2, and may not be installed. `--probe-media-convert` does that.
void TestConversionPlans(TestCounter& tc) {
    using namespace MediaConvert;
    const SourceInfo hdr = ParseSourceInfo(
        "Input #0, matroska,webm, from 'a: Video: h264.mkv':\r\n"
        "  Duration: 01:02:03.50, start: 0.000000, bitrate: 289 kb/s\r\n"
        "  Stream #0:0(eng): Video: hevc (Main 10), yuv420p10le(tv, bt2020nc/bt2020/smpte2084, progressive), 3840x2160 [SAR 1:1 DAR 16:9], 25 fps\r\n"
        "  Stream #0:1(eng): Audio: dts (dca) (DTS), 48000 Hz, 5.1(side), fltp, 1536 kb/s (default)\r\n"
        "  Stream #0:2: Audio: aac (LC), 48000 Hz, stereo, fltp\r\n");
    tc.Record(hdr.hasVideo && hdr.hasAudio && hdr.videoCodec == "hevc" && hdr.pixelFormat == "yuv420p10le" && hdr.audioCodec == "dts" &&
              hdr.width == 3840 && hdr.height == 2160 && hdr.highDynamicRange && hdr.durationSec > 3723.4 && hdr.durationSec < 3723.6 && !CanCopyVideo(hdr), L"Stage15.Media.Convert_ReadsDescription");
    const SourceInfo h264 = ParseSourceInfo(
        "  Duration: N/A, start: 0.000000\n"
        "  Stream #0:0[0x1](und): Video: h264 (High) (avc1 / 0x31637661), yuv420p(progressive), 320x240, 25 fps\n"
        "  Stream #0:1[0x2](und): Audio: aac (LC) (mp4a / 0x6134706D), 44100 Hz, stereo, fltp\n");
    tc.Record(CanCopyVideo(h264) && h264.width == 320 && h264.height == 240 && h264.audioCodec == "aac" && h264.durationSec == 0.0, L"Stage15.Media.Convert_CopiesPlainH264");
    const SourceInfo hi10 = ParseSourceInfo("  Stream #0:0: Video: h264 (High 10), yuv420p10le(progressive), 320x240\n");
    const SourceInfo song = ParseSourceInfo("  Stream #0:0: Audio: ac3, 48000 Hz, stereo, fltp, 192 kb/s\n"
                                            "  Stream #0:1: Video: mjpeg (Baseline), yuvj420p(pc), 500x500, 90k tbr (attached pic)\n");
    tc.Record(!CanCopyVideo(hi10) && !song.hasVideo && song.hasAudio, L"Stage15.Media.Convert_TenBitAndCoverNotCopied");
    const SourceInfo nothing = ParseSourceInfo("junk.mkv: Invalid data found when processing input\n");
    tc.Record(!nothing.hasVideo && !nothing.hasAudio, L"Stage15.Media.Convert_NoMediaNoPlan");

    using E = Encoder;
    tc.Record(WaysToConvert(h264, true) == std::vector<Way>{ { E::Copy }, { E::X264 }, { E::MediaFoundation } } &&
              WaysToConvert(h264, false) == std::vector<Way>{ { E::X264 }, { E::MediaFoundation } } &&
              WaysToConvert(hdr, true) == std::vector<Way>{ { E::QuickSync, true }, { E::Nvenc, true }, { E::Amf, true }, { E::X264, true },
                                                            { E::QuickSync }, { E::Nvenc }, { E::Amf }, { E::X264 }, { E::MediaFoundation } } &&
              WaysToConvert(song, true) == std::vector<Way>{ { E::Copy } }, L"Stage15.Media.Convert_WaysInOrder");

    // The source is never the target, and only local files may be opened
    const auto pairIn = [](const std::vector<std::wstring>& a, const wchar_t* name, const wchar_t* value) {
        for (size_t i = 0; i + 1 < a.size(); ++i) if (a[i] == name && a[i + 1] == value) return true;
        return false;
    };
    bool safe = true;
    for (const Way& way : { Way{ E::Copy }, Way{ E::QuickSync, true }, Way{ E::Nvenc }, Way{ E::Amf }, Way{ E::X264, true }, Way{ E::MediaFoundation } }) {
        const auto a = Arguments(L"-odd name.mkv", L"out.mp4", hdr, way);
        size_t whitelist = 0, input = 0;
        for (size_t i = 0; i < a.size(); ++i) {
            if (a[i] == L"-protocol_whitelist") whitelist = i;
            if (a[i] == L"-i") input = i;
        }
        safe = safe && pairIn(a, L"-protocol_whitelist", L"file") && whitelist < input && pairIn(a, L"-i", L"-odd name.mkv") &&
               a.back() == L"out.mp4" && std::count(a.begin(), a.end(), L"-odd name.mkv") == 1;
    }
    tc.Record(safe, L"Stage15.Media.Convert_LocalFilesOnly");
    tc.Record(pairIn(Arguments(L"a", L"b", h264, { E::Copy }), L"-c:a", L"copy") && pairIn(Arguments(L"a", L"b", hdr, { E::Copy }), L"-c:a", L"aac"),
              L"Stage15.Media.Convert_SoundCopiedOnlyWhenAac");

    const double at = ProgressSeconds("out_time=00:00:01.000000\nprogress=continue\nout_time=00:01:02.500000\nprogress=continue\nout_time=00:0");
    tc.Record(at > 62.4 && at < 62.6 && ProgressSeconds("out_time=N/A\n") < 0.0 && ProgressSeconds("") < 0.0, L"Stage15.Media.Convert_Progress");

    // Without a converter, and for a file that is not there, nothing starts
    tc.Record(Start(L"C:\\no such folder\\film.rmvb", true) == nullptr, L"Stage15.Media.Convert_MissingFileNotStarted");

#ifdef _WIN32
    // A long run tells what it has printed so far
    std::atomic<bool> stop{ false };
    ToolProcess::Options opt;
    opt.background = true;
    size_t calls = 0, last = 0;
    opt.onOutput = [&](const std::string& soFar) { ++calls; last = soFar.size(); };
    const auto r = ToolProcess::Run(ToolProcess::GetEnv(L"SystemRoot") + L"\\System32\\cmd.exe", { L"/c", L"echo progress" }, opt, stop);
    tc.Record(r.ok() && calls > 0 && last == r.out.size() && r.out.rfind("progress", 0) == 0, L"Stage15.Media.Convert_OutputWhileRunning");
#endif
}

void TestH264Profiles(TestCounter& tc, const std::wstring& work) {
    using namespace MediaSniff;
    tc.Record(IsH264ProfileWindowsCannotDecode(110) && IsH264ProfileWindowsCannotDecode(122) && IsH264ProfileWindowsCannotDecode(244) &&
              !IsH264ProfileWindowsCannotDecode(66) && !IsH264ProfileWindowsCannotDecode(77) && !IsH264ProfileWindowsCannotDecode(100) &&
              !IsH264ProfileWindowsCannotDecode(0), L"Stage15.Media.H264_ProfilesTheDecoderTakes");

    const struct { const wchar_t* name; Bytes bytes; uint8_t want; } kFiles[] = {
        { L"high_moov_first.mp4",    Mp4WithH264(100, false), 100 },
        { L"high10_moov_first.mp4",  Mp4WithH264(110, false), 110 },
        { L"high10_moov_last.mp4",   Mp4WithH264(110, true),  110 },     // as a camera or ffmpeg writes it
        { L"high444_moov_last.mov",  Mp4WithH264(244, true),  244 },
        { L"high10.mkv",             MatroskaWithVideo("V_MPEG4/ISO/AVC", AvcConfig(110)), 110 },
        { L"main.mkv",               MatroskaWithVideo("V_MPEG4/ISO/AVC", AvcConfig(77)),  77 },
        { L"hevc.mkv",               MatroskaWithVideo("V_MPEGH/ISO/HEVC", AvcConfig(110)), 0 },   // not H.264: not ours to judge
        { L"vp9.webm",               MatroskaWithVideo("V_VP9", Bytes{ 1, 110, 0, 40, 0xFF, 0, 0 }), 0 },
        { L"not_media.mp4",          Bytes(512, 0x41), 0 },
        { L"empty.mkv",              Bytes{}, 0 },
    };
    for (const auto& f : kFiles) {
        const std::wstring path = work + L"\\" + f.name;
        WriteBytes(path, f.bytes);
        const uint8_t got = MediaPlayer::H264ProfileOfFile(path);
        tc.Record(got == f.want, (std::wstring(L"Stage15.Media.H264_ProfileOf_") + f.name).c_str(),
                  L"profile " + std::to_wstring(got) + L", expected " + std::to_wstring(f.want));
        DeleteFileW(path.c_str());
    }
    tc.Record(MediaPlayer::H264ProfileOfFile(work + L"\\no_such_file.mp4") == 0, L"Stage15.Media.H264_MissingFile");
}

void TestFailureTexts(TestCounter& tc) {
    const std::wstring noCodec = MediaPlayer::DescribeEngineError(4, 0xC00D5212u, false);
    const std::wstring noCodecPl = MediaPlayer::DescribeEngineError(4, 0xC00D5212u, true);
    const std::wstring noReader = MediaPlayer::DescribeEngineError(4, 0xC00D36C4u, false);
    const std::wstring other = MediaPlayer::DescribeEngineError(2, 0x80070005u, false);
    const std::wstring damaged = MediaPlayer::DescribeEngineError(3, 0xC00DA7FCu, false);
    tc.Record(noCodec.find(L"decoder") != std::wstring::npos && noCodecPl.find(L"dekodera") != std::wstring::npos &&
              noReader.find(L"kind of media file") != std::wstring::npos && noCodec != noReader,
              L"Stage15.Media.Failure_KnownReasonsInWords", noCodec + L" | " + noCodecPl + L" | " + noReader);
    tc.Record(other.find(L"0x80070005") != std::wstring::npos && damaged.find(L"damaged") != std::wstring::npos &&
              damaged.find(L"0xC00DA7FC") != std::wstring::npos, L"Stage15.Media.Failure_OtherErrorsKeepTheirCode", other + L" | " + damaged);
}

// ---- Flash Video shown to Windows as MP4 (FlvAsMp4.h) ----

void PutBe24(Bytes& b, uint32_t v) { b.push_back(uint8_t(v >> 16)); b.push_back(uint8_t(v >> 8)); b.push_back(uint8_t(v)); }

// One FLV tag: type, body size, time in milliseconds, stream 0, the body, the size of all of it
void PutFlvTag(Bytes& flv, uint8_t type, uint32_t timeMs, const Bytes& body) {
    flv.push_back(type);
    PutBe24(flv, static_cast<uint32_t>(body.size()));
    PutBe24(flv, timeMs & 0xFFFFFF);
    flv.push_back(static_cast<uint8_t>(timeMs >> 24));
    PutBe24(flv, 0);
    flv.insert(flv.end(), body.begin(), body.end());
    Put32(flv, static_cast<uint32_t>(11 + body.size()));
}
Bytes FlvHead() { return Bytes{ 'F', 'L', 'V', 1, 5, 0, 0, 0, 9, 0, 0, 0, 0 }; }
// An H.264 video tag: frame type and codec, packet kind (0 configuration, 1 frame), composition offset, content
Bytes AvcTagBody(bool key, uint8_t packet, uint32_t showAfterMs, const Bytes& content) {
    Bytes b{ static_cast<uint8_t>((key ? 0x10 : 0x20) | 7), packet };
    PutBe24(b, showAfterMs);
    b.insert(b.end(), content.begin(), content.end());
    return b;
}
Bytes AacTagBody(uint8_t packet, const Bytes& content) {
    Bytes b{ 0xAF, packet };
    b.insert(b.end(), content.begin(), content.end());
    return b;
}
Bytes Filled(size_t n, uint8_t first) {
    Bytes b(n);
    for (size_t i = 0; i < n; ++i) b[i] = static_cast<uint8_t>(first + i);
    return b;
}

// A made-up FLV file: metadata, configuration tags, three video frames (B-frame order) and two of sound
Bytes SyntheticFlv() {
    Bytes flv = FlvHead();
    Bytes meta{ 2, 0, 10 };
    PutText(meta, "onMetaData");
    meta.insert(meta.end(), { 8, 0, 0, 0, 2 });
    for (const auto& [key, bits] : { std::pair<const char*, uint64_t>{ "width", 0x4074000000000000ull },     // 320.0
                                     std::pair<const char*, uint64_t>{ "height", 0x406E000000000000ull } }) { // 240.0
        meta.push_back(0);
        meta.push_back(static_cast<uint8_t>(std::strlen(key)));
        PutText(meta, key);
        meta.push_back(0);
        for (int shift = 56; shift >= 0; shift -= 8) meta.push_back(static_cast<uint8_t>(bits >> shift));
    }
    meta.insert(meta.end(), { 0, 0, 9 });
    PutFlvTag(flv, 18, 0, meta);
    PutFlvTag(flv, 9, 0, AvcTagBody(true, 0, 0, AvcConfig(100)));
    PutFlvTag(flv, 8, 0, AacTagBody(0, Bytes{ 0x12, 0x10 }));              // AAC LC, 44100 Hz, stereo
    PutFlvTag(flv, 9, 0, AvcTagBody(true, 1, 80, Filled(300, 0x10)));
    PutFlvTag(flv, 8, 0, AacTagBody(1, Filled(40, 0x80)));
    PutFlvTag(flv, 9, 40, AvcTagBody(false, 1, 0, Filled(120, 0x40)));
    PutFlvTag(flv, 8, 23, AacTagBody(1, Filled(41, 0xA0)));
    PutFlvTag(flv, 9, 80, AvcTagBody(false, 1, 0, Filled(90, 0x70)));
    return flv;
}

size_t FindTag(const Bytes& bytes, const char* fourcc, size_t from = 0) {
    for (size_t i = from; i + 4 <= bytes.size(); ++i) {
        if (std::memcmp(&bytes[i], fourcc, 4) == 0) return i;
    }
    return std::wstring::npos;
}
uint64_t ReadBe(const Bytes& bytes, size_t at, int count) {
    uint64_t v = 0;
    for (int i = 0; i < count && at + i < bytes.size(); ++i) v = (v << 8) | bytes[at + i];
    return v;
}

bool IndexOf(const Bytes& flv, FlvAsMp4::Index& index) {
    const auto readAt = [&](uint64_t offset, uint8_t* into, size_t want) -> size_t {
        if (offset >= flv.size()) return 0;
        const size_t part = std::min<size_t>(want, flv.size() - static_cast<size_t>(offset));
        std::memcpy(into, flv.data() + offset, part);
        return part;
    };
    return FlvAsMp4::ReadIndex(readAt, flv.size(), index);
}

bool ReadWholeFile(const std::wstring& path, Bytes& bytes) {
    return PathUtils::ReadFileBytes(path, 64u << 20, bytes);
}

void TestFlvAsMp4(TestCounter& tc) {
    using namespace FlvAsMp4;
    const Bytes flv = SyntheticFlv();
    Index index;
    const bool read = IndexOf(flv, index);
    tc.Record(read && index.videoCodec == 7 && index.audioFormat == 10 && index.video.size() == 3 && index.audio.size() == 2 &&
              index.avcConfig == AvcConfig(100) && index.aacConfig == Bytes{ 0x12, 0x10 } && index.width == 320 && index.height == 240,
              L"Stage15.Media.Flv_TagsIndexed", std::to_wstring(index.video.size()) + L" video, " + std::to_wstring(index.audio.size()) +
              L" sound, " + std::to_wstring(index.width) + L"x" + std::to_wstring(index.height));
    bool framesOk = read && index.video.size() == 3;
    if (framesOk) {
        const VideoSample& first = index.video[0];
        framesOk = first.keyFrame && first.size == 300 && first.showAfterMs == 80 && first.decodeMs == 0 &&
                   first.offset + 300 <= flv.size() && flv[static_cast<size_t>(first.offset)] == 0x10 &&
                   !index.video[1].keyFrame && index.video[1].decodeMs == 40 && index.video[2].size == 90 &&
                   flv[static_cast<size_t>(index.video[2].offset)] == 0x70 && flv[static_cast<size_t>(index.audio[1].offset)] == 0xA0;
    }
    tc.Record(framesOk, L"Stage15.Media.Flv_FramesWhereTheyLie");

    // The header and the file together are an MP4 file whose tables point at the frames inside the FLV part
    Bytes header;
    const bool built = BuildMp4Header(index, flv.size(), header);
    Bytes whole = header;
    whole.insert(whole.end(), flv.begin(), flv.end());
    const size_t moov = FindTag(header, "moov"), mdat = FindTag(header, "mdat");
    bool boxesOk = built && header.size() > 32 && FindTag(header, "ftyp") == 4 && moov != std::wstring::npos && mdat != std::wstring::npos &&
                   mdat + 12 == header.size() && ReadBe(header, mdat - 4, 4) == 1 && ReadBe(header, mdat + 4, 8) == 16 + flv.size() &&
                   ReadBe(header, moov - 4, 4) == mdat - 4 - (moov - 4);
    tc.Record(boxesOk, L"Stage15.Media.Flv_Mp4HeaderBoxes", L"header of " + std::to_wstring(header.size()) + L" bytes");
    bool pointsOk = built;
    const size_t videoOffsets = FindTag(header, "co64");
    const size_t soundOffsets = videoOffsets == std::wstring::npos ? videoOffsets : FindTag(header, "co64", videoOffsets + 4);
    if (pointsOk && videoOffsets != std::wstring::npos && soundOffsets != std::wstring::npos) {
        pointsOk = ReadBe(header, videoOffsets + 8, 4) == 3 && ReadBe(header, soundOffsets + 8, 4) == 2;
        const uint64_t thirdFrame = ReadBe(header, videoOffsets + 12 + 16, 8), secondSound = ReadBe(header, soundOffsets + 12 + 8, 8);
        pointsOk = pointsOk && thirdFrame + 90 <= whole.size() && whole[static_cast<size_t>(thirdFrame)] == 0x70 &&
                   whole[static_cast<size_t>(thirdFrame) + 89] == static_cast<uint8_t>(0x70 + 89) &&
                   secondSound + 41 <= whole.size() && whole[static_cast<size_t>(secondSound)] == 0xA0;
    } else {
        pointsOk = false;
    }
    tc.Record(pointsOk, L"Stage15.Media.Flv_Mp4TablesPointIntoTheFlv");
    // Key frames, and the frames shown later than decoded, are in the tables
    const size_t keys = FindTag(header, "stss"), shifts = FindTag(header, "ctts"), sizes = FindTag(header, "stsz");
    tc.Record(built && keys != std::wstring::npos && ReadBe(header, keys + 8, 4) == 1 && ReadBe(header, keys + 12, 4) == 1 &&
              shifts != std::wstring::npos && ReadBe(header, shifts + 8, 4) == 2 && ReadBe(header, shifts + 16, 4) == 80 &&
              sizes != std::wstring::npos && ReadBe(header, sizes + 12, 4) == 3 && ReadBe(header, sizes + 16, 4) == 300 &&
              FindTag(header, "avcC") != std::wstring::npos && FindTag(header, "esds") != std::wstring::npos,
              L"Stage15.Media.Flv_Mp4KeyFramesAndOrder");

    // A recording that was cut off in the middle of a frame: what came whole is kept
    Bytes cut(flv.begin(), flv.end() - 60);
    Index cutIndex;
    tc.Record(IndexOf(cut, cutIndex) && cutIndex.video.size() == 2 && cutIndex.audio.size() == 2 && CanBePresentedAsMp4(cutIndex),
              L"Stage15.Media.Flv_CutOffFileKeepsWholeFrames");

    // Video Windows has no decoder for, a file with sound only, and a file that is not FLV
    Bytes sorenson = FlvHead();
    PutFlvTag(sorenson, 9, 0, Bytes{ 0x12, 0, 0, 0x84, 0, 1, 2, 3 });
    PutFlvTag(sorenson, 8, 0, Bytes{ 0x2E, 0xFF, 0xFB, 0x90, 0 });
    Index other;
    Bytes none;
    const bool sorensonSeen = IndexOf(sorenson, other) && other.videoCodec == 2 && other.audioFormat == 2 && !CanBePresentedAsMp4(other) &&
                              !BuildMp4Header(other, sorenson.size(), none) && none.empty();
    Bytes soundOnly = FlvHead();
    PutFlvTag(soundOnly, 8, 0, AacTagBody(0, Bytes{ 0x12, 0x10 }));
    PutFlvTag(soundOnly, 8, 0, AacTagBody(1, Filled(30, 1)));
    const bool soundOnlySeen = IndexOf(soundOnly, other) && other.videoCodec == -1 && other.audio.size() == 1 && !CanBePresentedAsMp4(other);
    const bool notFlv = !IndexOf(Bytes(64, 'F'), other) && !IndexOf(Bytes{}, other) && !IndexOf(Mp4WithH264(100, false), other);
    tc.Record(sorensonSeen && soundOnlySeen && notFlv, L"Stage15.Media.Flv_WhatCannotBeShownAsMp4",
              std::wstring(sorensonSeen ? L"" : L"sorenson ") + (soundOnlySeen ? L"" : L"sound-only ") + (notFlv ? L"" : L"not-flv"));
    tc.Record(std::wstring(VideoCodecName(2)) == L"Sorenson H.263" && std::wstring(VideoCodecName(4)) == L"On2 VP6" &&
              std::wstring(VideoCodecName(7)) == L"H.264", L"Stage15.Media.Flv_CodecNames");

    // The sample files (ffmpeg wrote them: testdata/media/README.md)
    Bytes real;
    Index realIndex;
    Bytes realHeader;
    const bool realRead = ReadWholeFile(TestDataDir() + L"\\media\\flash_h264_aac.flv", real) && IndexOf(real, realIndex);
    // (the verdict first: the arguments of a call are not worked out in the order they are written)
    const bool realOk = realRead && realIndex.video.size() == 15 && realIndex.videoCodec == 7 && realIndex.audioFormat == 10 &&
                        !realIndex.audio.empty() && realIndex.width == 64 && realIndex.height == 48 && realIndex.avcConfig.size() > 8 &&
                        realIndex.avcConfig[1] == 77 && BuildMp4Header(realIndex, real.size(), realHeader) && realIndex.video[0].keyFrame;
    tc.Record(realOk, L"Stage15.Media.Flv_SampleH264Aac", std::to_wstring(realIndex.video.size()) + L" frames, " + std::to_wstring(realIndex.audio.size()) +
              L" of sound, header " + std::to_wstring(realHeader.size()) + L" bytes");
    const bool oldRead = ReadWholeFile(TestDataDir() + L"\\media\\flash_sorenson_mp3.flv", real) && IndexOf(real, realIndex);
    tc.Record(oldRead && realIndex.videoCodec == 2 && realIndex.audioFormat == 2 && !CanBePresentedAsMp4(realIndex),
              L"Stage15.Media.Flv_SampleSorensonMp3");

    // MP3 sound beside H.264: the frame headers give the rate and how long each tag plays
    Mp3Frame loud, low, none3;
    const uint8_t kMpeg1[4] = { 0xFF, 0xFB, 0x90, 0x00 }, kMpeg2[4] = { 0xFF, 0xF3, 0x40, 0xC4 };
    const uint8_t kLayer2[4] = { 0xFF, 0xFD, 0x90, 0x00 }, kNoFrame[4] = { 0x49, 0x44, 0x33, 0x04 };
    const bool headersOk = ReadMp3FrameHeader(kMpeg1, loud) && loud.rate == 44100 && loud.channels == 2 && loud.samples == 1152 &&
                           loud.bytes == 417 && ReadMp3FrameHeader(kMpeg2, low) && low.rate == 22050 && low.channels == 1 &&
                           low.samples == 576 && low.bytes == 104 && !ReadMp3FrameHeader(kLayer2, none3) && !ReadMp3FrameHeader(kNoFrame, none3);
    tc.Record(headersOk, L"Stage15.Media.Flv_Mp3FrameHeader", std::to_wstring(loud.bytes) + L" and " + std::to_wstring(low.bytes) + L" bytes a frame");
    const bool mp3Read = ReadWholeFile(TestDataDir() + L"\\media\\flash_h264_mp3.flv", real) && IndexOf(real, realIndex);
    uint64_t mp3Samples = 0;
    for (const AudioSample& s : realIndex.audio) mp3Samples += s.duration;
    realHeader.clear();
    tc.Record(mp3Read && realIndex.videoCodec == 7 && realIndex.audioFormat == 2 && realIndex.mp3Rate == 22050 && realIndex.mp3Channels == 1 &&
              mp3Samples > 22050 * 14 / 10 && mp3Samples < 22050 * 17 / 10 && BuildMp4Header(realIndex, real.size(), realHeader) &&
              FindTag(realHeader, "esds") != std::wstring::npos, L"Stage15.Media.Flv_SampleH264Mp3",
              std::to_wstring(realIndex.audio.size()) + L" tags of sound, " + std::to_wstring(mp3Samples) + L" samples");
}

// The player itself, on files written here. Media Foundation answers from its own threads, so each case waits
// (up to ten seconds) for the answer it expects.
void TestPlayer(TestCounter& tc, const std::wstring& work) {
    MediaPlayer player;
    if (!player.Initialize(nullptr)) {
        tc.Record(true, L"Stage15.Media.Player_SkippedNoMediaFoundation");
        return;
    }
    player.SetMuted(true);
    const auto waitFor = [&](auto&& reached) {
        const ULONGLONG start = GetTickCount64();
        while (GetTickCount64() - start < 10000) {
            player.ContinueOpening();       // (what the window's media timer does)
            if (reached()) return true;
            Sleep(30);
        }
        return false;
    };

    // 10-bit H.264: refused before Windows sees it, at once, with the profile named
    const std::wstring hi10 = work + L"\\anime_high10.mp4";
    WriteBytes(hi10, Mp4WithH264(110, true));
    const ULONGLONG before = GetTickCount64();
    const bool opened = player.OpenAndPlay(hi10);
    const bool refusedAtOnce = player.Failed() && GetTickCount64() - before < 2000;
    const std::wstring why = player.FailureText(false);
    tc.Record(opened && refusedAtOnce && player.HasMedia() && !player.IsPlaying() && why.find(L"High 10") != std::wstring::npos &&
              player.FailureText(true).find(L"8-bitowy") != std::wstring::npos, L"Stage15.Media.Player_High10RefusedNotHung", why);
    player.CloseMedia();
    tc.Record(!player.Failed() && !player.HasMedia() && player.FailureText(false).empty(), L"Stage15.Media.Player_ClosingClearsTheFailure");

    // A sound file plays: no failure, the clock runs, the length is known
    const std::wstring wav = work + L"\\silence_1s.wav";
    WriteBytes(wav, SilentWav());
    player.OpenAndPlay(wav);
    const bool played = waitFor([&] { return player.Failed() || player.GetCurrentTimeSec() > 0.1; });
    if (!played || player.Failed()) {
        // A machine where not even a WAV file plays (a build server without sound output or codecs): what needs
        // real playback cannot be judged there
        tc.Record(true, L"Stage15.Media.Player_SkippedNothingPlaysHere", player.FailureText(false));
        player.Shutdown();
        DeleteFileW(hi10.c_str());
        DeleteFileW(wav.c_str());
        return;
    }
    const double length = player.GetDurationSec();
    tc.Record(played && !player.Failed() && !player.HasVideo() && length > 0.9 && length < 1.1,
              L"Stage15.Media.Player_WavPlays", L"length " + std::to_wstring(length) + L" s; " + player.FailureText(false));
    // The file was read into memory and is not held: it can be opened for writing while it plays
    HANDLE exclusive = CreateFileW(wav.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    tc.Record(exclusive != INVALID_HANDLE_VALUE, L"Stage15.Media.Player_PlayingFileIsNotHeldOpen");
    if (exclusive != INVALID_HANDLE_VALUE) CloseHandle(exclusive);
    player.CloseMedia();

    // Bytes that are no media at all: the player says so, and does not claim to be playing
    const std::wstring junk = work + L"\\not_a_film.mp4";
    WriteBytes(junk, Bytes(4096, 0x41));
    player.OpenAndPlay(junk);
    const bool failed = waitFor([&] { return player.Failed(); });
    tc.Record(failed && !player.IsPlaying() && !player.FailureText(false).empty() && !player.FailureText(true).empty(),
              L"Stage15.Media.Player_JunkIsReportedAsUnplayable", player.FailureText(false));
    // ... and the next file plays again
    player.OpenAndPlay(wav);
    const bool playedAgain = waitFor([&] { return player.Failed() || player.GetCurrentTimeSec() > 0.1; });
    tc.Record(playedAgain && !player.Failed(), L"Stage15.Media.Player_PlaysAfterAFailure", player.FailureText(false));
    player.CloseMedia();

    // Flash Video with H.264 and AAC plays: picture, running clock, the length of the recording
    const std::wstring flash = TestDataDir() + L"\\media\\flash_h264_aac.flv";
    player.OpenAndPlay(flash);
    const bool flashPlayed = waitFor([&] { return player.Failed() || (player.HasVideo() && player.GetCurrentTimeSec() > 0.1); });
    const double flashLength = player.GetDurationSec();
    tc.Record(flashPlayed && !player.Failed() && flashLength > 1.3 && flashLength < 1.7, L"Stage15.Media.Player_FlashH264AacPlays",
              L"length " + std::to_wstring(flashLength) + L" s; " + player.FailureText(false));
    player.OpenAndPlay(TestDataDir() + L"\\media\\flash_h264_mp3.flv");
    const bool mp3Played = waitFor([&] { return player.Failed() || (player.HasVideo() && player.GetCurrentTimeSec() > 0.1); });
    tc.Record(mp3Played && !player.Failed() && player.GetDurationSec() > 1.3 && player.GetDurationSec() < 1.7,
              L"Stage15.Media.Player_FlashH264Mp3Plays", L"length " + std::to_wstring(player.GetDurationSec()) + L" s; " + player.FailureText(false));
    // ... and while it plays the file can be renamed (the player holds it open, but shares it)
    const std::wstring flashCopy = work + L"\\recording.flv", flashMoved = work + L"\\recording_renamed.flv";
    CopyFileW(flash.c_str(), flashCopy.c_str(), FALSE);
    player.OpenAndPlay(flashCopy);
    const bool copyPlayed = waitFor([&] { return player.Failed() || player.GetCurrentTimeSec() > 0.1; });
    const bool renamed = MoveFileExW(flashCopy.c_str(), flashMoved.c_str(), 0) != FALSE;
    tc.Record(copyPlayed && !player.Failed() && renamed, L"Stage15.Media.Player_FlashFileCanBeRenamedWhilePlaying");
    player.CloseMedia();
    const bool removed = DeleteFileW(flashMoved.c_str()) != FALSE || DeleteFileW(flashCopy.c_str()) != FALSE;
    tc.Record(removed, L"Stage15.Media.Player_FlashFileFreeAfterClosing");

    // A kind of file Windows does not know at all: said at once, without asking its media engine
    const std::wstring dv = work + L"\\camera.dv";
    WriteBytes(dv, Bytes(64 * 1024, 0x1F));
    player.OpenAndPlay(dv);
    tc.Record(player.Failed() && !player.IsPlaying() && !player.FailureText(false).empty() && !player.CanConvert() && !player.Converting(),
              L"Stage15.Media.Player_KindUnknownToWindowsNotTried", player.FailureText(false));
    player.CloseMedia();
    tc.Record(!player.Failed(), L"Stage15.Media.Player_NothingLeftAfterClosing");
    DeleteFileW(dv.c_str());

    // Flash Video as it was before H.264 (Sorenson video, MP3 sound): named as what it is, not played
    player.OpenAndPlay(TestDataDir() + L"\\media\\flash_sorenson_mp3.flv");
    const bool oldSaid = waitFor([&] { return player.Failed(); });
    tc.Record(oldSaid && !player.IsPlaying() && player.FailureText(false).find(L"Sorenson") != std::wstring::npos &&
              player.FailureText(true).find(L"Sorenson") != std::wstring::npos, L"Stage15.Media.Player_FlashSorensonSaidNotPlayed",
              player.FailureText(false));
    player.CloseMedia();
    player.Shutdown();

    DeleteFileW(hi10.c_str());
    DeleteFileW(wav.c_str());
    DeleteFileW(junk.c_str());
}

} // namespace

void RunFormatTestsMedia(TestCounter& tc) {
    const std::wstring work = ScratchTestDir() + L"\\fmt_media";
    CreateDirectoryW(work.c_str(), nullptr);

    TestExtensions(tc);
    TestConversionPlans(tc);
    TestH264Profiles(tc, work);
    TestFailureTexts(tc);
    TestFlvAsMp4(tc);
    TestPlayer(tc, work);

    RemoveDirectoryW(work.c_str());
}

} // namespace Explorer2::SelfTestSuite
