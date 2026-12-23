#pragma once
// SolidProgress.h - where the last extraction from a solid archive stopped. A file of such an archive needs all files
// before it, so that unpacking them one by one would start over from the first one each time.
#include "../common/ArchiveFormatCommon.h"

#include <memory>
#include <mutex>

namespace Explorer2::Formats {

template <class Unpacker>
struct SolidProgress {
    std::unique_ptr<Unpacker> unpacker;
    size_t next = 0; // the first file that has not been through the unpacker

    // What was kept, if it is from this archive and stands after file "first" and not after file "last"; else empty
    static SolidProgress Take(const std::wstring& archivePath, size_t archiveSize, size_t first, size_t last) {
        SolidProgress taken;
        if (archivePath.empty()) return taken;
        const std::wstring key = PathUtils::NormalizePathKey(archivePath);
        std::lock_guard<std::mutex> lock(s_mutex);
        if (s_kept.unpacker && s_key == key && s_size == archiveSize && s_kept.next > first && s_kept.next <= last) std::swap(taken, s_kept);
        return taken;
    }
    void Keep(const std::wstring& archivePath, size_t archiveSize) {
        if (archivePath.empty()) return;
        std::wstring key = PathUtils::NormalizePathKey(archivePath);
        std::lock_guard<std::mutex> lock(s_mutex);
        std::swap(*this, s_kept);
        s_key = std::move(key);
        s_size = archiveSize;
    }

private:
    static std::mutex s_mutex;
    static SolidProgress s_kept;
    static std::wstring s_key;
    static size_t s_size;
};

template <class Unpacker> std::mutex SolidProgress<Unpacker>::s_mutex;
template <class Unpacker> SolidProgress<Unpacker> SolidProgress<Unpacker>::s_kept;
template <class Unpacker> std::wstring SolidProgress<Unpacker>::s_key;
template <class Unpacker> size_t SolidProgress<Unpacker>::s_size = 0;

} // namespace Explorer2::Formats
