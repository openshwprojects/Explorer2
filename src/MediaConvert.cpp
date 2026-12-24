#include "MediaConvert.h"
#include "MediaExtensions.h"
#include "PathUtils.h"
#include "ToolProcess.h"

#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <string_view>
#include <thread>

namespace Explorer2::MediaConvert {

namespace {

// The word at `at`: up to a comma, a space, a bracket or the end of the line
std::string WordAt(std::string_view line, size_t at) {
    size_t end = at;
    while (end < line.size() && line[end] != ',' && line[end] != ' ' && line[end] != '(' && line[end] != '\r') ++end;
    return std::string(line.substr(at, end - at));
}

bool StartsWith(const std::string& s, std::string_view start) { return s.compare(0, start.size(), start) == 0; }

// "00:01:02.50" -> 62.5; negative when it is something else ("N/A")
double ClockSeconds(std::string_view text) {
    if (text.size() < 8 || text[2] != ':' || text[5] != ':') return -1.0;
    for (size_t i : { 0, 1, 3, 4, 6, 7 }) if (text[i] < '0' || text[i] > '9') return -1.0;
    const auto two = [&](size_t i) { return (text[i] - '0') * 10 + (text[i + 1] - '0'); };
    double seconds = two(0) * 3600.0 + two(3) * 60.0 + two(6);
    double unit = 0.1;
    for (size_t i = 9; text.size() > 8 && text[8] == '.' && i < text.size() && text[i] >= '0' && text[i] <= '9'; ++i, unit /= 10) {
        seconds += (text[i] - '0') * unit;
    }
    return seconds;
}

} // namespace

SourceInfo ParseSourceInfo(const std::string& ffmpegText) {
    SourceInfo info;
    const std::string_view all(ffmpegText);
    for (size_t at = 0; at < all.size();) {
        size_t end = all.find('\n', at);
        if (end == std::string_view::npos) end = all.size();
        const std::string_view line = all.substr(at, end - at);
        at = end + 1;
        const size_t first = line.find_first_not_of(" \t");
        if (first == std::string_view::npos) continue;
        const std::string_view body = line.substr(first);
        if (body.rfind("Duration: ", 0) == 0) {
            if (info.durationSec <= 0.0) info.durationSec = std::max(0.0, ClockSeconds(body.substr(10)));
            continue;
        }
        if (body.rfind("Stream #0:", 0) != 0) continue;
        const size_t video = body.find(": Video: "), audio = body.find(": Audio: ");
        if (video != std::string_view::npos && !info.hasVideo) {
            if (body.find("(attached pic)") != std::string_view::npos) continue;       // the cover of a song
            info.hasVideo = true;
            info.videoCodec = WordAt(body, video + 9);
            const size_t comma = body.find(", ", video);
            if (comma != std::string_view::npos) info.pixelFormat = WordAt(body, comma + 2);
            // ", 1920x1080 [SAR ..." or ", 1920x1080, ..."
            for (size_t part = comma; part != std::string_view::npos && info.width == 0; part = body.find(", ", part + 2)) {
                const std::string word = WordAt(body, part + 2);
                char* end = nullptr;
                const unsigned long w = std::strtoul(word.c_str(), &end, 10);
                if (w == 0 || *end != 'x') continue;
                const unsigned long h = std::strtoul(end + 1, &end, 10);
                if (h == 0 || *end != 0) continue;
                info.width = static_cast<unsigned>(w);
                info.height = static_cast<unsigned>(h);
            }
            info.highDynamicRange = body.find("smpte2084") != std::string_view::npos || body.find("arib-std-b67") != std::string_view::npos;
        } else if (audio != std::string_view::npos && !info.hasAudio) {
            info.hasAudio = true;
            info.audioCodec = WordAt(body, audio + 9);
        }
    }
    return info;
}

bool CanCopyVideo(const SourceInfo& info) {
    return info.videoCodec == "h264" && (info.pixelFormat == "yuv420p" || info.pixelFormat == "yuvj420p");
}

std::vector<Way> WaysToConvert(const SourceInfo& info, bool allowCopy) {
    std::vector<Way> ways;
    if (allowCopy && (CanCopyVideo(info) || !info.hasVideo)) ways.push_back({ Encoder::Copy });
    if (!info.hasVideo) return ways;
    // Small pictures are quick for x264 too, and it makes better ones (some graphics cards refuse tiny ones as well)
    const bool large = static_cast<uint64_t>(info.width) * info.height >= 1280u * 720u;
    for (bool toneMap : { true, false }) {
        if (toneMap && !info.highDynamicRange) continue;
        if (large) for (Encoder e : { Encoder::QuickSync, Encoder::Nvenc, Encoder::Amf }) ways.push_back({ e, toneMap });
        ways.push_back({ Encoder::X264, toneMap });
    }
    ways.push_back({ Encoder::MediaFoundation });       // an ffmpeg built without x264
    return ways;
}

std::vector<std::wstring> Arguments(const std::wstring& source, const std::wstring& target, const SourceInfo& info, Way way) {
    std::vector<std::wstring> a = {
        L"-hide_banner", L"-nostdin", L"-v", L"error", L"-progress", L"pipe:1",
        L"-max_error_rate", L"1",                   // a damaged film: what can be decoded is better than nothing
        L"-protocol_whitelist", L"file", L"-fflags", L"+genpts", L"-i", source,
        L"-map", L"0:V:0?", L"-map", L"0:a:0?", L"-sn", L"-dn",
    };
    const auto add = [&](std::initializer_list<const wchar_t*> more) { a.insert(a.end(), more.begin(), more.end()); };
    if (way.encoder == Encoder::Copy) {
        add({ L"-c:v", L"copy" });
    } else {
        // Interlaced pictures (DVD, TV) made whole; at most 1920x1080, so that a 4K film converts in bearable time;
        // square pixels, because the player shows a picture by its pixel count; even sides, which 4:2:0 needs
        std::wstring filter = L"yadif=deint=interlaced,"
                              L"scale=w='max(2,trunc(iw*sar*min(1,min(1920/(iw*sar),1080/ih))/2)*2)':"
                              L"h='max(2,trunc(ih*min(1,min(1920/(iw*sar),1080/ih))/2)*2)',setsar=1";
        if (way.toneMap) {
            filter += L",zscale=t=linear:npl=100,format=gbrpf32le,zscale=p=bt709,tonemap=hable:desat=0,"
                      L"zscale=t=bt709:m=bt709:r=tv";
        }
        a.push_back(L"-vf");
        a.push_back(filter);
        switch (way.encoder) {
        case Encoder::QuickSync:       add({ L"-c:v", L"h264_qsv", L"-global_quality", L"23", L"-pix_fmt", L"nv12" }); break;
        case Encoder::Nvenc:           add({ L"-c:v", L"h264_nvenc", L"-cq", L"23", L"-b:v", L"0", L"-pix_fmt", L"yuv420p" }); break;
        case Encoder::Amf:             add({ L"-c:v", L"h264_amf", L"-rc", L"cqp", L"-qp_i", L"22", L"-qp_p", L"24", L"-pix_fmt", L"yuv420p" }); break;
        case Encoder::MediaFoundation: add({ L"-c:v", L"h264_mf", L"-b:v", L"6M", L"-pix_fmt", L"yuv420p" }); break;
        default:                       add({ L"-c:v", L"libx264", L"-preset", L"veryfast", L"-crf", L"21", L"-pix_fmt", L"yuv420p" }); break;
        }
    }
    if (way.encoder == Encoder::Copy && info.audioCodec == "aac") {
        add({ L"-c:a", L"copy" });
    } else {
        // Early RealAudio comes without usable times: its samples are simply counted
        if (StartsWith(info.audioCodec, "ra_")) add({ L"-af", L"asetpts=N/SR/TB,aresample=48000" });
        add({ L"-c:a", L"aac", L"-b:a", L"192k", L"-ac", L"2", L"-ar", L"48000" });
    }
    add({ L"-f", L"mp4", L"-y" });
    a.push_back(target);
    return a;
}

double ProgressSeconds(const std::string& progressText) {
    // The last complete "out_time=" line
    size_t at = progressText.rfind("out_time=");
    while (at != std::string::npos) {
        const size_t end = progressText.find('\n', at);
        if (end != std::string::npos) {
            const double seconds = ClockSeconds(std::string_view(progressText).substr(at + 9, end - at - 9));
            if (seconds >= 0.0) return seconds;
        }
        if (at == 0) break;
        at = progressText.rfind("out_time=", at - 1);
    }
    return -1.0;
}

#ifdef _WIN32

namespace {

constexpr size_t kKeptFiles = 6;                            // converted films kept for going back to them
constexpr DWORD kLongestConversionMs = 12u * 3600u * 1000u;
constexpr wchar_t kFolderPrefix[] = L"Explorer2_converted_";

struct Converted {
    std::wstring key, file;
    bool copiedVideo = false;
};

std::mutex g_mutex;
std::wstring g_ffmpeg;
std::vector<Converted> g_converted;                         // oldest first
std::vector<std::weak_ptr<Job>> g_running;
unsigned g_nextNumber = 0;

std::wstring TempFolder() {
    wchar_t temp[MAX_PATH + 1] = {};
    const DWORD n = GetTempPathW(MAX_PATH + 1, temp);
    return (n > 0 && n <= MAX_PATH) ? std::wstring(temp, n) : std::wstring();
}
std::wstring OwnFolder() { return TempFolder() + kFolderPrefix + std::to_wstring(GetCurrentProcessId()); }

void RemoveConvertedFolder(const std::wstring& folder) {
    WIN32_FIND_DATAW found{};
    HANDLE h = FindFirstFileW((folder + L"\\*.mp4").c_str(), &found);
    if (h != INVALID_HANDLE_VALUE) {
        do { DeleteFileW((folder + L"\\" + found.cFileName).c_str()); } while (FindNextFileW(h, &found));
        FindClose(h);
    }
    RemoveDirectoryW(folder.c_str());                       // (only when nothing else is in it)
}

// Whether the program that made a folder still runs. Its number alone does not tell: Windows gives it to a later
// program, which is then younger than the folder, and an ended process can be opened as long as someone watches it.
bool MakerStillRuns(DWORD pid, const FILETIME& folderMade) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return GetLastError() != ERROR_INVALID_PARAMETER;     // (that error: no such process)
    DWORD code = STILL_ACTIVE;
    FILETIME started{}, ended{}, kernel{}, user{};
    const bool ownerLives = !GetExitCodeProcess(process, &code) || code == STILL_ACTIVE;
    const bool younger = GetProcessTimes(process, &started, &ended, &kernel, &user) && CompareFileTime(&started, &folderMade) > 0;
    CloseHandle(process);
    return ownerLives && !younger;
}

// The folders of runs that ended without cleaning up: their process is gone
void RemoveLeftovers() {
    const std::wstring temp = TempFolder();
    if (temp.empty()) return;
    WIN32_FIND_DATAW found{};
    HANDLE h = FindFirstFileW((temp + kFolderPrefix + L"*").c_str(), &found);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring number = std::wstring(found.cFileName).substr(std::size(kFolderPrefix) - 1);
        if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            number.empty() || number.size() > 9 || number.find_first_not_of(L"0123456789") != std::wstring::npos) continue;
        const DWORD pid = static_cast<DWORD>(std::wcstoul(number.c_str(), nullptr, 10));
        if (pid != GetCurrentProcessId() && !MakerStillRuns(pid, found.ftCreationTime)) RemoveConvertedFolder(temp + found.cFileName);
    } while (FindNextFileW(h, &found));
    FindClose(h);
}

// Tells a file from a later version of itself; empty when it is not a file on disk
std::wstring FileKey(const std::wstring& path, uint64_t& size) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) || (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return {};
    size = (static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    return PathUtils::ToLower(path) + L"|" + std::to_wstring(size) + L"|" + std::to_wstring(data.ftLastWriteTime.dwHighDateTime) + L"." +
           std::to_wstring(data.ftLastWriteTime.dwLowDateTime);
}

std::wstring LastLine(const std::string& bytes) {
    std::wstring text = PathUtils::Trim(ToolProcess::DecodeOutput(bytes));
    const size_t nl = text.find_last_of(L"\r\n");
    if (nl != std::wstring::npos) text.erase(0, nl + 1);
    if (text.size() > 200) text = text.substr(0, 200) + L"\x2026";
    return text;
}

void Convert(const std::shared_ptr<Job>& job, const std::wstring& ffmpeg, const std::wstring& target, const std::wstring& key,
             uint64_t sourceSize, bool allowCopy) {
    // Room for the result: about the size of the source, and the disk is not to be filled to the brim
    ULARGE_INTEGER freeBytes{};
    if (GetDiskFreeSpaceExW(TempFolder().c_str(), &freeBytes, nullptr, nullptr) && freeBytes.QuadPart < sourceSize + (1ull << 30)) {
        job->notEnoughSpace = true;
        return;
    }
    ToolProcess::Options ask;
    ask.mergeStderr = true;
    ask.maxBytes = 1u << 20;
    ask.timeoutMs = 60 * 1000;
    const ToolProcess::Result described = ToolProcess::Run(
        ffmpeg, { L"-hide_banner", L"-nostdin", L"-protocol_whitelist", L"file", L"-i", job->source }, ask, job->stop);
    const SourceInfo info = ParseSourceInfo(described.out);
    if (!info.hasVideo && !info.hasAudio) {
        job->error = LastLine(described.out);
        return;
    }
    for (const Way& way : WaysToConvert(info, allowCopy)) {
        ToolProcess::Options opt;
        opt.background = true;
        opt.timeoutMs = kLongestConversionMs;
        opt.onOutput = [&](const std::string& text) {
            const double seconds = ProgressSeconds(text);
            if (seconds >= 0.0 && info.durationSec > 0.0) {
                job->permille = static_cast<int>(std::clamp(seconds / info.durationSec, 0.0, 1.0) * 1000.0);
            }
        };
        job->permille = info.durationSec > 0.0 ? 0 : -1;
        const ToolProcess::Result r = ToolProcess::Run(ffmpeg, Arguments(job->source, target, info, way), opt, job->stop);
        if (job->stop) break;
        if (r.ok()) {
            job->copiedVideo = (way.encoder == Encoder::Copy);
            job->output = target;
            break;
        }
        if (!r.err.empty()) job->error = LastLine(r.err);
        if (r.timedOut) break;
    }
    if (job->output.empty()) {
        DeleteFileW(target.c_str());
        return;
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    g_converted.push_back({ key, target, job->copiedVideo });
    if (g_converted.size() > kKeptFiles) {
        // (a file still open in the player stays on disk until CleanUp)
        DeleteFileW(g_converted.front().file.c_str());
        g_converted.erase(g_converted.begin());
    }
}

} // namespace

bool FindConverter() {
    std::vector<std::wstring> usual;
    wchar_t exe[MAX_PATH + 1] = {};
    if (GetModuleFileNameW(nullptr, exe, MAX_PATH) > 0) usual.push_back(PathUtils::GetParentPath(exe) + L"\\ffmpeg.exe");
    const std::wstring local = ToolProcess::GetEnv(L"LOCALAPPDATA"), programs = ToolProcess::GetEnv(L"ProgramFiles");
    if (!local.empty()) usual.push_back(local + L"\\Microsoft\\WinGet\\Links\\ffmpeg.exe");
    if (!programs.empty()) usual.push_back(programs + L"\\ffmpeg\\bin\\ffmpeg.exe");
    const std::wstring found = ToolProcess::FindExecutable(L"ffmpeg.exe", usual);
    if (found.empty()) return false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_ffmpeg = found;
    }
    RemoveLeftovers();
    MediaConverterPresent() = true;
    return true;
}

bool ConverterFound() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return !g_ffmpeg.empty();
}

std::shared_ptr<Job> Start(const std::wstring& source, bool allowCopy) {
    uint64_t size = 0;
    const std::wstring key = FileKey(source, size);
    if (key.empty()) return nullptr;
    auto job = std::make_shared<Job>();
    job->source = source;
    std::wstring ffmpeg, target;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_ffmpeg.empty()) return nullptr;
        for (const Converted& c : g_converted) {
            if (c.key != key || (c.copiedVideo && !allowCopy) || GetFileAttributesW(c.file.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
            job->output = c.file;
            job->copiedVideo = c.copiedVideo;
            job->finished = true;
            return job;
        }
        ffmpeg = g_ffmpeg;
        const std::wstring folder = OwnFolder();
        CreateDirectoryW(folder.c_str(), nullptr);
        target = folder + L"\\" + std::to_wstring(++g_nextNumber) + L".mp4";
        g_running.erase(std::remove_if(g_running.begin(), g_running.end(), [](const auto& w) { return w.expired(); }), g_running.end());
        g_running.push_back(job);
    }
    std::thread([job, ffmpeg, target, key, size, allowCopy] {
        Convert(job, ffmpeg, target, key, size, allowCopy);
        job->finished = true;
    }).detach();
    return job;
}

void CleanUp() {
    std::vector<std::shared_ptr<Job>> running;
    bool any = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        any = g_nextNumber > 0;
        for (const auto& weak : g_running) if (auto job = weak.lock()) { job->stop = true; running.push_back(job); }
        g_running.clear();
        g_converted.clear();
    }
    if (!any) return;
    const ULONGLONG start = GetTickCount64();
    for (const auto& job : running) while (!job->finished && GetTickCount64() - start < 3000) Sleep(5);
    // Windows lets go of a film that was playing a moment after the player closed it
    const std::wstring folder = OwnFolder();
    for (int i = 0; i < 20; ++i) {
        RemoveConvertedFolder(folder);
        if (GetFileAttributesW(folder.c_str()) == INVALID_FILE_ATTRIBUTES) return;
        Sleep(50);
    }
}

#else   // The Linux build has no media engine that could play the result

bool FindConverter() { return false; }
bool ConverterFound() { return false; }
std::shared_ptr<Job> Start(const std::wstring&, bool) { return nullptr; }
void CleanUp() {}

#endif

} // namespace Explorer2::MediaConvert
