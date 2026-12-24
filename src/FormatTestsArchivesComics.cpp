// FormatTestsArchivesComics.cpp — Stage 15 self-tests for comic book archives (.cbz .cbr .cb7 .cbt .cba):
// which entries are pages, their reading order, the cover, and that each container unpacks its pages.
// The samples come from tools/generate_samples_comics.py.
#include "SelfTestCommon.h"
#include "ArchiveReaders.h"
#include "ReaderGuard.h"
#include "PathUtils.h"
#include "formats/archives/ComicBook.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace Explorer2::SelfTestSuite {

namespace {

using Bytes = std::vector<uint8_t>;
using Names = std::vector<std::wstring>;

std::wstring Join(const std::wstring& dir, const wchar_t* name) { return dir + L"\\" + name; }

bool StartsWith(const Bytes& b, std::string_view magic) {
    return b.size() >= magic.size() && std::memcmp(b.data(), magic.data(), magic.size()) == 0;
}

std::wstring Listed(const Names& names) {
    std::wstring out;
    for (const auto& n : names) out += (out.empty() ? L"" : L" | ") + n;
    return out;
}

// What is wrong with a comic sample, empty when nothing is: it lists as `container` with its count of pages, the
// pages come in `wantOrder`, the first of them is the cover, and every page unpacks to a PNG or JPEG picture
std::wstring ComicFault(const std::wstring& path, std::wstring_view container, const Names& wantOrder) {
    ArchiveSummaryInfo info;
    if (!ArchiveReaders::InspectArchiveFile(path, info) || !info.valid) return L"not read";
    const std::wstring wantName = std::wstring(container) + L", comic book of " + std::to_wstring(wantOrder.size()) + L" pages";
    if (info.formatName != wantName) return L"named \"" + info.formatName + L"\"";
    const Names order = Formats::ComicPagesInReadingOrder(info);
    if (order != wantOrder) return L"order: " + Listed(order);
    std::wstring cover;
    if (!ArchiveReaders::FindComicFirstPage(path, cover) || cover != wantOrder.front()) return L"cover: " + cover;
    for (const auto& page : order) {
        Bytes picture;
        if (!ArchiveReaders::ExtractSingleEntryToMemory(path, page, picture)) return L"not unpacked: " + page;
        if (!StartsWith(picture, "\x89PNG\r\n") && !StartsWith(picture, "\xFF\xD8\xFF")) return L"not a picture: " + page;
    }
    return {};
}

Names RootNames(const std::wstring& path) {
    std::vector<ArchiveItemEntry> children;
    Names names;
    if (ArchiveReaders::EnumerateArchiveFolder(path, L"", children)) {
        for (const auto& c : children) names.push_back(c.name);
    }
    return names;
}

void TestNaturalOrder(TestCounter& tc) {
    using ArchivePath::NaturalCompare;
    tc.Record(NaturalCompare(L"page2", L"page10") < 0 && NaturalCompare(L"page10", L"page2") > 0 &&
              NaturalCompare(L"x9", L"x10") < 0 && NaturalCompare(L"10", L"9") > 0 &&
              NaturalCompare(L"img12a", L"img12b") < 0 && NaturalCompare(L"Chapter 2", L"Chapter 10") < 0,
              L"Stage15.Archives.Comics.NaturalOrder_NumbersByValue");
    tc.Record(NaturalCompare(L"Page2", L"page10") < 0 && NaturalCompare(L"COVER", L"page") < 0 &&
              NaturalCompare(L"abc", L"abd") < 0 && NaturalCompare(L"", L"a") < 0 && NaturalCompare(L"ab", L"a") > 0,
              L"Stage15.Archives.Comics.NaturalOrder_LettersWithoutCase");
    // names that read the same are still told apart, one way round only
    tc.Record(NaturalCompare(L"a", L"a") == 0 && NaturalCompare(L"a01", L"a1") != 0 &&
              (NaturalCompare(L"a01", L"a1") < 0) == (NaturalCompare(L"a1", L"a01") > 0) &&
              NaturalCompare(L"Page", L"page") != 0 && (NaturalCompare(L"Page", L"page") < 0) == (NaturalCompare(L"page", L"Page") > 0),
              L"Stage15.Archives.Comics.NaturalOrder_TotalOrder");
}

void TestPagesAndLeftovers(TestCounter& tc) {
    using Formats::IsComicPagePath;
    tc.Record(IsComicPagePath(L"001.JPG") && IsComicPagePath(L"Chapter 1/page.webp") && IsComicPagePath(L"a/b/c.jxl") &&
              !IsComicPagePath(L"ComicInfo.xml") && !IsComicPagePath(L"Thumbs.db") && !IsComicPagePath(L"readme") &&
              !IsComicPagePath(L"folder.with.dot/readme"),
              L"Stage15.Archives.Comics.PagesArePictures");
    tc.Record(!IsComicPagePath(L"__MACOSX/._cover.png") && !IsComicPagePath(L"._page1.jpg") &&
              !IsComicPagePath(L"Chapter 1/.thumb.png") && !IsComicPagePath(L".hidden/page.png"),
              L"Stage15.Archives.Comics.LeftoversOfPackingAreNotPages");

    // a loose cover is read before the chapters, a chapter before its sub-chapters
    ArchiveSummaryInfo made;
    for (const wchar_t* p : { L"Vol 2/1.png", L"Vol 1/Extras/1.png", L"Vol 1/2.png", L"zz_back.png", L"Vol 1/1.png" }) {
        ArchiveItemEntry e;
        e.pathInArchive = p;
        made.entries.push_back(e);
    }
    const Names want = { L"zz_back.png", L"Vol 1/1.png", L"Vol 1/2.png", L"Vol 1/Extras/1.png", L"Vol 2/1.png" };
    const Names got = Formats::ComicPagesInReadingOrder(made);
    tc.Record(got == want && Formats::ComicCoverPath(made) == L"zz_back.png" && Formats::CountComicPages(made) == 5 &&
              Formats::ComicCoverPath(ArchiveSummaryInfo()).empty(),
              L"Stage15.Archives.Comics.ReadingOrder_FolderBeforeItsSubfolders", Listed(got));
}

void TestSamples(TestCounter& tc, const std::wstring& samples, const std::wstring& work) {
    tc.Record(ArchiveReaders::IsArchiveExtension(L".cbz") && ArchiveReaders::IsArchiveExtension(L".cbr") &&
              ArchiveReaders::IsArchiveExtension(L".cb7") && ArchiveReaders::IsArchiveExtension(L".cbt") &&
              ArchiveReaders::IsArchiveExtension(L".cba") && ArchiveReaders::IsComicBookExtension(L".cb7") &&
              !ArchiveReaders::IsComicBookExtension(L".zip"),
              L"Stage15.Archives.Comics.ExtensionsRegistered");

    if (GetFileAttributesW(Join(samples, L"comic_pages_out_of_order.cbz").c_str()) == INVALID_FILE_ATTRIBUTES) return;

    const Names flat = { L"cover.jpg", L"page1.png", L"page2.png", L"page3.jpg", L"page9.png", L"page10.png", L"page11.png" };
    const Names chapters = { L"cover.png", L"Chapter 1/1.png", L"Chapter 2/1.png", L"Chapter 2/2.png",
                             L"Chapter 10/1.png", L"Chapter 10/2.png", L"Chapter 10/10.png" };
    const Names oneFolder = { L"The Probe 007 (2026)/001.jpg", L"The Probe 007 (2026)/002.jpg", L"The Probe 007 (2026)/003.jpg",
                              L"The Probe 007 (2026)/004.jpg", L"The Probe 007 (2026)/005.jpg" };
    const Names world = { L"Zażółć gęślą jaźń/strona 1.png", L"Zażółć gęślą jaźń/strona 2.png", L"日本語/ページ01.png" };

    struct Case { const wchar_t* file; const wchar_t* container; const Names* order; const wchar_t* test; };
    const Case cases[] = {
        { L"comic_pages_out_of_order.cbz",      L"ZIP",   &flat,      L"Stage15.Archives.Comics.Cbz_PagesOutOfOrder" },
        { L"comic_chapters_and_leftovers.cbz",  L"ZIP",   &chapters,  L"Stage15.Archives.Comics.Cbz_ChaptersAndLeftovers" },
        { L"comic_one_folder.cbt",              L"TAR",   &oneFolder, L"Stage15.Archives.Comics.Cbt_OneFolder" },
        { L"comic_polish_japanese_names.cbt",   L"TAR",   &world,     L"Stage15.Archives.Comics.Cbt_PaxNamesBeyondAscii" },
        { L"comic_solid_lzma2.cb7",             L"7-Zip", &flat,      L"Stage15.Archives.Comics.Cb7_SolidLzma2" },
        { L"comic_stored_rar5.cbr",             L"RAR5",  &flat,      L"Stage15.Archives.Comics.Cbr_Rar5" },
        { L"comic_stored_rar4.cbr",             L"RAR4",  &flat,      L"Stage15.Archives.Comics.Cbr_Rar4" },
        { L"comic_rar5_named_cbz.cbz",          L"RAR5",  &oneFolder, L"Stage15.Archives.Comics.Cbz_ThatIsARar" },
    };
    for (const Case& c : cases) {
        const std::wstring fault = ComicFault(Join(samples, c.file), c.container, *c.order);
        tc.Record(fault.empty(), c.test, fault);
    }

    // The archive pane lists the pages as they are read, not page10 before page2
    const Names rootFlat = RootNames(Join(samples, L"comic_pages_out_of_order.cbz"));
    tc.Record(rootFlat == flat, L"Stage15.Archives.Comics.ArchivePane_NaturalOrder", Listed(rootFlat));
    const Names rootChapters = RootNames(Join(samples, L"comic_chapters_and_leftovers.cbz"));
    const auto at = [&](const wchar_t* name) {
        for (size_t i = 0; i < rootChapters.size(); ++i) {
            if (rootChapters[i] == name) return static_cast<int>(i);
        }
        return -1;
    };
    tc.Record(at(L"Chapter 1") >= 0 && at(L"Chapter 1") < at(L"Chapter 2") && at(L"Chapter 2") < at(L"Chapter 10") &&
              at(L"Chapter 10") < at(L"cover.png"),
              L"Stage15.Archives.Comics.ArchivePane_FoldersFirstInNaturalOrder", Listed(rootChapters));

    // .cba is an ACE archive: one without pictures lists, and has no cover
    Bytes ace;
    if (PathUtils::ReadFileBytes(Join(samples, L"ace_modes.ace"), 64u << 20, ace) && !ace.empty()) {
        const std::wstring cba = Join(work, L"ace_as_comic.cba");
        PathUtils::WriteFileBytes(cba, ace.data(), ace.size());
        ArchiveSummaryInfo info;
        std::wstring cover;
        const bool listed = ArchiveReaders::InspectArchiveFile(cba, info) && info.valid && !info.entries.empty();
        tc.Record(listed && info.formatName.find(L", comic book of 0 pages") != std::wstring::npos &&
                  !ArchiveReaders::FindComicFirstPage(cba, cover) && cover.empty(),
                  L"Stage15.Archives.Comics.Cba_AceWithoutPictures", info.formatName);
        DeleteFileW(cba.c_str());
    }
}

} // namespace

void RunFormatTestsArchivesComics(TestCounter& tc) {
    const std::wstring work = Join(ScratchTestDir(), L"fmt_archives_comics");
    CreateDirectoryW(work.c_str(), nullptr);
    const uint64_t guardBefore = ReaderGuard::StoppedCount();

    TestNaturalOrder(tc);
    TestPagesAndLeftovers(tc);
    TestSamples(tc, Join(TestDataDir(), L"archives"), work);

    tc.Record(ReaderGuard::StoppedCount() == guardBefore, L"Stage15.Archives.Comics.ZeroReaderFaults");
    RemoveDirectoryW(work.c_str());
}

} // namespace Explorer2::SelfTestSuite
