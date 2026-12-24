#pragma once
// MediaConvert.h — films Windows has no decoder for, made playable with ffmpeg.exe when the user has it.
//
// Explorer2 brings no ffmpeg and needs none. When ffmpeg.exe is found (in PATH, next to Explorer2.exe, or where
// winget and the usual installers put it), the player can have a file it cannot play converted into an MP4 file
// (H.264 and AAC) in the temporary folder, and plays that. The original is only ever read.
//
//   - H.264 video that merely sits in a container or beside sound Windows cannot read is copied, not converted:
//     that takes about as long as copying the file.
//   - ffmpeg may open local files only (-protocol_whitelist file): a playlist dressed up as a film cannot make it
//     fetch anything from the network.
//   - The converted files live as long as the program; what a crashed run left behind is removed by the next one.
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Explorer2::MediaConvert {

// ---- What ffmpeg says and is told (no process involved) ----

// The first film and the first sound track of a file, as `ffmpeg -i <file>` describes them
struct SourceInfo {
    bool hasVideo = false, hasAudio = false;
    std::string videoCodec, pixelFormat, audioCodec;    // "hevc", "yuv420p10le", "aac"
    unsigned width = 0, height = 0;
    bool highDynamicRange = false;                      // PQ or HLG brightness: needs tone mapping
    double durationSec = 0.0;                           // 0: not known
};
SourceInfo ParseSourceInfo(const std::string& ffmpegText);

// H.264 the Windows decoder takes as it is, so that the pictures can be copied
bool CanCopyVideo(const SourceInfo& info);

// What makes the H.264 pictures. The encoders of the graphics card (Intel, NVIDIA, AMD) take a third of the time x264
// needs on a small processor; one that is not there fails within a second, and the next way is tried.
enum class Encoder { Copy, QuickSync, Nvenc, Amf, X264, MediaFoundation };
struct Way {
    Encoder encoder = Encoder::Copy;
    bool toneMap = false;                               // needs an ffmpeg built with zimg
    bool operator==(const Way&) const = default;
};
// The ways to try, best first. `allowCopy` false: the copied pictures did not play.
std::vector<Way> WaysToConvert(const SourceInfo& info, bool allowCopy);
std::vector<std::wstring> Arguments(const std::wstring& source, const std::wstring& target, const SourceInfo& info, Way way);

// Seconds of film written so far, from the output of -progress; negative when it does not say yet
double ProgressSeconds(const std::string& progressText);

// ---- The tool and the conversion ----

// Looks for ffmpeg.exe and remembers it. PATH may name slow drives: not for the window's thread.
bool FindConverter();
bool ConverterFound();

// A conversion on a thread of its own. The fields after `finished` are written before it is set.
struct Job {
    std::wstring source;
    std::atomic<bool> stop{ false };        // set by the player to give up; ffmpeg is ended and its file removed
    std::atomic<int> permille{ -1 };        // progress; -1: not known
    std::atomic<bool> finished{ false };
    std::wstring output;                    // empty: it failed
    std::wstring error;                     // what ffmpeg said last
    bool notEnoughSpace = false;
    bool copiedVideo = false;
};
// A file converted before (and not changed since) is finished at once. nullptr when there is no converter or the
// source is not a file on disk.
std::shared_ptr<Job> Start(const std::wstring& source, bool allowCopy);

// Ends running conversions and removes the converted files; for the end of the program
void CleanUp();

} // namespace Explorer2::MediaConvert
