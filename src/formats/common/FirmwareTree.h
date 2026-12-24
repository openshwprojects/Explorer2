#pragma once
// FirmwareTree.h — What a firmware reader finds in an image: parts of the file as they are, and files made from what
// was read (tables, settings, a summary). One pass over the image serves the listing and the unpacking of one entry.

#include "ArchiveFormatCommon.h"
#include <cstdarg>
#include <set>

namespace Explorer2::Formats {

class FirmwareTree {
public:
    // `want`: the entry to unpack; nullptr lists everything
    explicit FirmwareTree(const std::wstring* want = nullptr) : m_unpacking(want != nullptr) {
        if (want) m_want = ArchivePath::Normalize(*want);
    }

    std::wstring title;

    bool Full() const { return m_entries.size() >= 100000u; }

    void AddFolder(const std::wstring& path) {
        const std::wstring norm = ArchivePath::Normalize(path);
        if (norm.empty() || Full() || !m_paths.insert(norm).second) return;
        ArchiveItemEntry item;
        item.pathInArchive = norm;
        item.name          = ArchivePath::BaseName(norm);
        item.isDirectory   = true;
        m_entries.push_back(std::move(item));
    }

    // Bytes that are in the image as they are
    void AddPart(const std::wstring& path, const uint8_t* p, size_t n, uint64_t unixTime = 0) {
        AddMade(path, n, [p, n](std::vector<uint8_t>& out) { out.assign(p, p + n); return true; }, unixTime);
    }

    void AddText(const std::wstring& path, const std::string& utf8) {
        AddMade(path, utf8.size(), [&utf8](std::vector<uint8_t>& out) { out.assign(utf8.begin(), utf8.end()); return true; });
    }

    // `make(bytes)` puts the content together; it runs only when this very entry is unpacked
    template <class Make>
    void AddMade(const std::wstring& path, uint64_t size, Make&& make, uint64_t unixTime = 0) {
        std::wstring norm = ArchivePath::Normalize(path);
        if (norm.empty() || Full()) return;
        if (!m_paths.insert(norm).second) {
            const size_t slash = norm.find_last_of(L'/');
            const size_t dot = norm.find_last_of(L'.');
            const size_t cut = (dot != std::wstring::npos && (slash == std::wstring::npos || dot > slash + 1u)) ? dot : norm.size();
            std::wstring other;
            for (int n = 2; n < 1000; ++n) {
                other = norm.substr(0, cut) + L" (" + std::to_wstring(n) + L")" + norm.substr(cut);
                if (m_paths.insert(other).second) break;
                other.clear();
            }
            if (other.empty()) return;
            norm = std::move(other);
        }
        if (m_unpacking && !m_exact) {
            // Names that differ only in their capitals may both be there: the exact one wins
            const bool exact = norm == m_want;
            if (exact || (!m_found && _wcsicmp(norm.c_str(), m_want.c_str()) == 0)) {
                std::vector<uint8_t> bytes;
                if (make(bytes)) {
                    m_bytes = std::move(bytes);
                    m_found = true;
                }
                m_exact = exact;
            }
        }
        ArchiveItemEntry item;
        item.pathInArchive    = norm;
        item.name             = ArchivePath::BaseName(norm);
        item.uncompressedSize = size;
        item.compressedSize   = size;
        if (unixTime != 0u) DetailDiskAndGameArc::UnixSecondsToDosDateTime(unixTime, item.dosDate, item.dosTime);
        m_entries.push_back(std::move(item));
    }

    size_t Count() const { return m_entries.size(); }

    bool List(ArchiveSummaryInfo& out) {
        if (m_entries.empty()) return false;
        out = {};
        out.formatName = title;
        out.entries    = std::move(m_entries);
        out.valid      = true;
        return true;
    }

    bool Take(std::vector<uint8_t>& out) {
        if (!m_found) return false;
        out = std::move(m_bytes);
        return true;
    }

private:
    bool m_unpacking = false;
    bool m_found = false;
    bool m_exact = false;
    std::wstring m_want;
    std::set<std::wstring> m_paths;
    std::vector<ArchiveItemEntry> m_entries;
    std::vector<uint8_t> m_bytes;
};

namespace DetailFirmware {

// Text files made from an image: "Name:            value" lines
class InfoText {
public:
    void Line(const std::string& s) { m_text += s + "\n"; }
    void Row(std::string_view name, const std::string& value) {
        std::string line(name);
        line += ':';
        line.append(line.size() < 22u ? 22u - line.size() : 1u, ' ');
        Line(line + value);
    }
    void Gap() { if (!m_text.empty()) m_text += "\n"; }
    const std::string& Text() const { return m_text; }

private:
    std::string m_text;
};

inline std::string Printf(const char* fmt, ...) {
    char buf[512];
    va_list args;
    va_start(args, fmt);
    const int n = std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    return n > 0 ? std::string(buf, std::min<size_t>(static_cast<size_t>(n), sizeof(buf) - 1u)) : std::string();
}

inline std::string HexText(const uint8_t* p, size_t n) {
    static const char digits[] = "0123456789abcdef";
    std::string s;
    s.reserve(n * 2u);
    for (size_t i = 0; i < n; ++i) {
        s += digits[p[i] >> 4];
        s += digits[p[i] & 15u];
    }
    return s;
}

// A name field of fixed length: up to its first zero byte, without control characters
inline std::string FixedText(const uint8_t* p, size_t n) {
    std::string s;
    for (size_t i = 0; i < n && p[i] != 0u; ++i) s += (p[i] >= 32u && p[i] != 127u) ? static_cast<char>(p[i]) : ' ';
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

inline bool IsPrintableField(const uint8_t* p, size_t n) {
    size_t i = 0;
    for (; i < n && p[i] != 0u; ++i) {
        if (p[i] < 32u || p[i] > 126u) return false;
    }
    for (; i < n; ++i) {
        if (p[i] != 0u) return false;
    }
    return true;
}

// A name that comes from the image, made fit for one level of a path
inline std::wstring PathPart(const std::string& utf8) {
    std::wstring w = PathUtils::Utf8ToWide(utf8);
    for (wchar_t& c : w) {
        if (c < 32 || c == L'/' || c == L'\\' || c == L':' || c == L'*' || c == L'?' || c == L'"' || c == L'<' || c == L'>' || c == L'|') c = L'_';
    }
    if (w.empty() || w == L"." || w == L"..") w = L"_";
    return w;
}

} // namespace DetailFirmware

} // namespace Explorer2::Formats
