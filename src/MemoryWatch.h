#pragma once
// MemoryWatch.h - the virtual memory indicator of the status bar (forum #65). Weaker computers slow down a lot when
// virtual memory is nearly used up and hang once it runs out, most often because of a web browser with many pages
// open; closing that browser gives the memory back. So every window shows how full it is, warns once when it gets
// close, and a click on it lists the programs that hold the most, with a way to close one.
//
// What is measured:
//  - Windows: the commit charge against the commit limit (RAM + page file), what Task Manager calls "Committed".
//    Once it is reached, programs get no more memory.
//  - Linux: RAM + swap in use against RAM + swap (the HAL's GlobalMemoryStatusEx). When both are full the system
//    swaps itself to a standstill until the OOM killer ends something.
// Per program: on Windows the private bytes (commit charge) of its processes, on Linux their anonymous RAM + swap,
// i.e. roughly what closing it gives back. Processes are counted per executable, because a browser runs as many
// processes (Firefox: one per site, named "Web Content", "Isolated Web Co"... on Linux).
//
// Header-only (neither build script has a file to add).
#include <windows.h>
#include "PathUtils.h"
#ifdef _WIN32
#include <tlhelp32.h>
#include <psapi.h>
#else
#include <dirent.h>
#include <signal.h>
#include <unistd.h>
#include <cerrno>
#include <cstdlib>
#include <fstream>
#endif
#include <algorithm>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace Explorer2 {
namespace MemoryWatch {

constexpr int kHighPct = 80;       // the indicator turns amber
constexpr int kCriticalPct = 90;   // red, and one warning
constexpr int kRearmPct = 85;      // the warning comes again only after the usage fell below this in between

struct Usage {
    bool ok = false;
    uint64_t usedBytes = 0;
    uint64_t limitBytes = 0;
    int Pct() const {
        if (!ok || limitBytes == 0) return -1;
        return static_cast<int>(std::min<uint64_t>(100, usedBytes * 100 / limitBytes));
    }
};

// Microseconds on Windows (one call to GlobalMemoryStatusEx), two small /proc reads on Linux
inline Usage Query() {
    Usage u;
    MEMORYSTATUSEX ms = {};
    ms.dwLength = sizeof(ms);
    if (!GlobalMemoryStatusEx(&ms) || ms.ullTotalPageFile == 0) return u;
    u.ok = true;
    u.limitBytes = ms.ullTotalPageFile;
    u.usedBytes = ms.ullTotalPageFile > ms.ullAvailPageFile ? ms.ullTotalPageFile - ms.ullAvailPageFile : 0;
    return u;
}

// 0 normal, 1 high (amber), 2 critical (red)
inline int LevelFor(int pct) {
    return pct >= kCriticalPct ? 2 : pct >= kHighPct ? 1 : 0;
}

// Says once when the usage reaches kCriticalPct, and again only after it fell below kRearmPct in between: a usage
// that hovers around 90 % must not repeat the warning every few seconds
struct Warner {
    bool armed = true;
    bool Step(int pct) {
        if (pct < 0) return false;
        if (pct < kRearmPct) {
            armed = true;
            return false;
        }
        if (pct >= kCriticalPct && armed) {
            armed = false;
            return true;
        }
        return false;
    }
};

struct ProcessRow {
    uint32_t pid = 0;
    std::wstring exe;          // the executable ("firefox.exe", or a path such as "/usr/lib/firefox/firefox")
    uint64_t bytes = 0;
    uint64_t startTicks = 0;   // Windows: creation time (a reused PID is never closed by mistake); 0 on Linux
};

struct Program {
    std::wstring name;                  // without the folder and without ".exe"
    uint64_t bytes = 0;
    std::vector<uint32_t> pids;
    std::vector<uint64_t> startTicks;   // one per PID
};

inline std::wstring ProgramName(const std::wstring& exe) {
    std::wstring n = exe;
    const size_t slash = n.find_last_of(L"\\/");
    if (slash != std::wstring::npos) n.erase(0, slash + 1);
    if (n.size() > 4) {
        std::wstring ext = n.substr(n.size() - 4);
        for (wchar_t& c : ext) if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
        if (ext == L".exe") n.resize(n.size() - 4);
    }
    return n;
}

// The processes counted per program (the name compared without case), the biggest first, at most maxCount.
// selfPid is left out: this window is not offered for closing.
inline std::vector<Program> GroupPrograms(const std::vector<ProcessRow>& rows, uint32_t selfPid, size_t maxCount) {
    std::vector<Program> out;
    std::unordered_map<std::wstring, size_t> index;
    for (const ProcessRow& r : rows) {
        if (r.pid == 0 || r.pid == selfPid || r.exe.empty()) continue;
        const std::wstring name = ProgramName(r.exe);
        if (name.empty()) continue;
        std::wstring key = name;
        for (wchar_t& c : key) if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
        auto it = index.find(key);
        if (it == index.end()) {
            it = index.emplace(key, out.size()).first;
            out.push_back(Program{});
            out.back().name = name;
        }
        Program& p = out[it->second];
        p.bytes += r.bytes;
        p.pids.push_back(r.pid);
        p.startTicks.push_back(r.startTicks);
    }
    std::stable_sort(out.begin(), out.end(), [](const Program& a, const Program& b) { return a.bytes > b.bytes; });
    if (out.size() > maxCount) out.resize(maxCount);
    return out;
}

#ifndef _WIN32
namespace Detail {
inline uint64_t StatusKb(const std::string& line, size_t keyLen) {
    return std::strtoull(line.c_str() + keyLen, nullptr, 10);
}
} // namespace Detail
#endif

// Every process this user may look at, with the memory it holds. Tens of milliseconds: only on a click or a warning.
inline std::vector<ProcessRow> ListProcesses() {
    std::vector<ProcessRow> rows;
#ifdef _WIN32
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return rows;
    PROCESSENTRY32W pe = {};
    pe.dwSize = sizeof(pe);
    for (BOOL more = Process32FirstW(snap, &pe); more; more = Process32NextW(snap, &pe)) {
        if (pe.th32ProcessID <= 4) continue;      // the idle and System processes
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
        if (!h) continue;
        ProcessRow r;
        r.pid = pe.th32ProcessID;
        r.exe = pe.szExeFile;
        PROCESS_MEMORY_COUNTERS_EX pmc = {};
        pmc.cb = sizeof(pmc);
        if (GetProcessMemoryInfo(h, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) r.bytes = pmc.PrivateUsage;
        FILETIME created = {}, exited = {}, kernel = {}, user = {};
        if (GetProcessTimes(h, &created, &exited, &kernel, &user)) {
            r.startTicks = (static_cast<uint64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
        }
        CloseHandle(h);
        if (r.bytes > 0) rows.push_back(std::move(r));
    }
    CloseHandle(snap);
#else
    DIR* d = ::opendir("/proc");
    if (!d) return rows;
    while (dirent* e = ::readdir(d)) {
        const char* n = e->d_name;
        if (*n < '1' || *n > '9') continue;
        bool numeric = true;
        for (const char* c = n; *c; ++c) {
            if (*c < '0' || *c > '9') { numeric = false; break; }
        }
        if (!numeric) continue;
        const std::string base = std::string("/proc/") + n;
        std::ifstream f(base + "/status");
        if (!f) continue;
        std::string line, comm;
        uint64_t anonKb = 0, rssKb = 0, swapKb = 0;
        bool haveAnon = false;
        while (std::getline(f, line)) {
            if (line.compare(0, 5, "Name:") == 0) {
                size_t p = 5;
                while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
                comm = line.substr(p);
            } else if (line.compare(0, 8, "RssAnon:") == 0) {
                anonKb = Detail::StatusKb(line, 8);
                haveAnon = true;
            } else if (line.compare(0, 6, "VmRSS:") == 0) {
                rssKb = Detail::StatusKb(line, 6);
            } else if (line.compare(0, 7, "VmSwap:") == 0) {
                swapKb = Detail::StatusKb(line, 7);
            }
        }
        const uint64_t kb = (haveAnon ? anonKb : rssKb) + swapKb;   // kernel threads have neither
        if (kb == 0) continue;
        // The executable names the program: Firefox's content processes call themselves "Web Content" and so on
        std::string exe;
        char buf[4096];
        const ssize_t len = ::readlink((base + "/exe").c_str(), buf, sizeof(buf) - 1);
        if (len > 0) {
            exe.assign(buf, static_cast<size_t>(len));
            const std::string deleted = " (deleted)";      // the program was updated while it ran
            if (exe.size() > deleted.size() && exe.compare(exe.size() - deleted.size(), deleted.size(), deleted) == 0) {
                exe.resize(exe.size() - deleted.size());
            }
        } else {
            exe = comm;                                     // another user's process
        }
        ProcessRow r;
        r.pid = static_cast<uint32_t>(std::strtoul(n, nullptr, 10));
        r.exe = PathUtils::Utf8ToWide(exe);
        r.bytes = kb * 1024ULL;
        rows.push_back(std::move(r));
    }
    ::closedir(d);
#endif
    return rows;
}

// Whether this user may end at least one of the program's processes (a system service may not be)
inline bool CanClose(const Program& p) {
    for (uint32_t pid : p.pids) {
#ifdef _WIN32
        HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
        if (h) {
            CloseHandle(h);
            return true;
        }
#else
        if (::kill(static_cast<pid_t>(pid), 0) == 0) return true;
#endif
    }
    return false;
}

// Whether the process still runs; startTicks != 0 also requires it to be the same process (not a reused PID)
inline bool ProcessAlive(uint32_t pid, uint64_t startTicks) {
    if (pid == 0) return false;
#ifdef _WIN32
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (!h) h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return GetLastError() == ERROR_ACCESS_DENIED && startTicks == 0;
    DWORD code = 0;
    bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    if (alive && startTicks != 0) {
        FILETIME created = {}, exited = {}, kernel = {}, user = {};
        if (GetProcessTimes(h, &created, &exited, &kernel, &user)) {
            const uint64_t t = (static_cast<uint64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
            alive = (t == startTicks);
        }
    }
    CloseHandle(h);
    return alive;
#else
    (void)startTicks;
    if (::kill(static_cast<pid_t>(pid), 0) == 0) return true;
    return errno == EPERM;                                  // there, but someone else's
#endif
}

} // namespace MemoryWatch
} // namespace Explorer2
