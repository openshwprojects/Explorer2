#pragma once
// ComicBook.h — comic book archives (.cbz .cbr .cb7 .cbt .cba): a ZIP, RAR, 7z, TAR or ACE archive whose entries are
// the pages, one picture each. The archive is read by the reader of its container, whatever the extension says (a
// RAR named .cbz is common). This header knows which entries are pages, in what order they are read and which one
// is the cover.

#include "../../ArchiveTypes.h"

#include <algorithm>
#include <cwctype>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace Explorer2::Formats {

inline bool IsComicBookExtension(std::wstring_view extLower) {
    return extLower == L".cbz" || extLower == L".cbr" || extLower == L".cb7" || extLower == L".cbt" ||
           extLower == L".cba";
}

namespace DetailComicBook {

inline std::wstring LowerExtension(std::wstring_view path) {
    const size_t slash = path.find_last_of(L'/');
    const size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring_view::npos || (slash != std::wstring_view::npos && dot < slash)) return {};
    std::wstring ext(path.substr(dot));
    for (wchar_t& ch : ext) ch = static_cast<wchar_t>(std::towlower(ch));
    return ext;
}

// What scanners and comic tools write as pages (the pictures inside a comic; not formats this reader opens, hence
// a table and not the comparisons tools/audit_formats.py counts as claimed extensions)
inline bool IsPagePictureExtension(std::wstring_view lowerSuffix) {
    static constexpr std::wstring_view kPictures[] = {
        L".jpg", L".jpeg", L".jpe", L".jfif", L".png", L".gif", L".bmp", L".webp",
        L".avif", L".jxl", L".jp2", L".j2k", L".tif", L".tiff", L".heic", L".heif",
    };
    return std::find(std::begin(kPictures), std::end(kPictures), lowerSuffix) != std::end(kPictures);
}

// What macOS and Windows leave behind in a folder that was packed: "__MACOSX/", ".DS_Store", "._page1.jpg"
inline bool HasJunkComponent(std::wstring_view path) {
    size_t start = 0;
    while (start <= path.size()) {
        size_t slash = path.find(L'/', start);
        if (slash == std::wstring_view::npos) slash = path.size();
        const std::wstring_view part = path.substr(start, slash - start);
        if (!part.empty() && part[0] == L'.') return true;
        if (part == L"__MACOSX") return true;
        start = slash + 1;
    }
    return false;
}

// Reading order of two paths: folder by folder in natural order, the pictures of a folder before its subfolders
// (a loose "cover.jpg" beside "Chapter 1/" is read first)
inline bool ReadsBefore(std::wstring_view a, std::wstring_view b) {
    size_t i = 0, j = 0;
    for (;;) {
        const size_t sa = a.find(L'/', i), sb = b.find(L'/', j);
        const bool lastA = (sa == std::wstring_view::npos), lastB = (sb == std::wstring_view::npos);
        if (lastA != lastB) return lastA;
        const std::wstring_view pa = a.substr(i, lastA ? std::wstring_view::npos : sa - i);
        const std::wstring_view pb = b.substr(j, lastB ? std::wstring_view::npos : sb - j);
        const int cmp = ArchivePath::NaturalCompare(pa, pb);
        if (cmp != 0) return cmp < 0;
        if (lastA) return false;
        i = sa + 1;
        j = sb + 1;
    }
}

} // namespace DetailComicBook

inline bool IsComicPagePath(std::wstring_view pathInArchive) {
    return DetailComicBook::IsPagePictureExtension(DetailComicBook::LowerExtension(pathInArchive)) &&
           !DetailComicBook::HasJunkComponent(pathInArchive);
}

inline size_t CountComicPages(const ArchiveSummaryInfo& summary) {
    size_t pages = 0;
    for (const ArchiveItemEntry& entry : summary.entries) {
        if (!entry.isDirectory && IsComicPagePath(entry.pathInArchive)) ++pages;
    }
    return pages;
}

// The pages of a comic (paths inside the archive), in the order in which they are read
inline std::vector<std::wstring> ComicPagesInReadingOrder(const ArchiveSummaryInfo& summary) {
    std::vector<std::wstring> pages;
    for (const ArchiveItemEntry& entry : summary.entries) {
        if (!entry.isDirectory && IsComicPagePath(entry.pathInArchive)) pages.push_back(entry.pathInArchive);
    }
    std::sort(pages.begin(), pages.end(),
              [](const std::wstring& a, const std::wstring& b) { return DetailComicBook::ReadsBefore(a, b); });
    return pages;
}

// The cover: the first page. Empty for an archive without pictures.
inline std::wstring ComicCoverPath(const ArchiveSummaryInfo& summary) {
    const std::wstring* best = nullptr;
    for (const ArchiveItemEntry& entry : summary.entries) {
        if (entry.isDirectory || !IsComicPagePath(entry.pathInArchive)) continue;
        if (!best || DetailComicBook::ReadsBefore(entry.pathInArchive, *best)) best = &entry.pathInArchive;
    }
    return best ? *best : std::wstring();
}

} // namespace Explorer2::Formats
