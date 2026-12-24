#include "SelfTestSuite.h"
#include "PathUtils.h"
#include "ZipDeflate.h"
#include "Crc32.h"
#include "Lz4Block.h"
#include "HexViewer.h"
#include "Model3DViewer.h"
#include "NotepadViewer.h"
#include "EdaViewer.h"
#include "SpreadsheetDocViewer.h"
#include "ImageFormatLoader.h"
#include "ArchiveExplorer.h"
#include "PdfViewer.h"
#include "HardwareInfo.h"
#include "LanScanner.h"
#include "EdaTrackDraw.h"
#include "BackupManager.h"
#include "FtpClient.h"
#include "FileEngine.h"
#include "TransferManager.h"
#include "ReaderGuard.h"
#include "TextLayoutCache.h"
#include "ImageCache.h"
#include "FileContentPane.h"
#include "FileLockInspector.h"
#include "GitIntegration.h"
#include "NetShares.h"
#include "OsCompat.h"
#include "ProgramsInfo.h"
#include "ReaderInspect.h"
#include "SelfTestCommon.h"
#include "TestBytes.h"
#include "Version.h"
#include "DetailsColumns.h"
#include "DragRules.h"
#include "ShareRules.h"
#include "RibbonTabLayout.h"
#include "LinuxStorage.h"
#include "ImageOrientation.h"
#include "ViewerCrop.h"
#include "WidePrintf.h"
#include "JpegSegments.h"
#include "ClipboardHistory.h"
#include "Blowfish.h"
#include "UpdateCheck.h"
#include "WinEOverride.h"
#include "Utf16LeText.h"
#include "NavTreeRules.h"
#include "MemoryWatch.h"
#include <winver.h>
#include <winioctl.h>
#include <wincodec.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <sddl.h>
#include <stdexcept>
#include <vector>
#include <string>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#ifndef _WIN32
#include <csignal>
#include <dlfcn.h>
#include <ucontext.h>
#include <unistd.h>
#include "LinuxTrash.h"
#endif

namespace Explorer2::SelfTestSuite {

namespace {

static std::wstring GetScratchTestDir() {
    wchar_t tmp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmp);
    std::wstring dir = std::wstring(tmp) + L"Explorer2_SelfTest";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

// Folder that holds the running executable (the repository root for a normal build).
static std::wstring GetExeDir() {
    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    return PathUtils::GetParentPath(exePath);
}

// Tests that need a private, machine-specific input file take its path from an environment
// variable and report themselves as skipped when it is not set.
static std::wstring GetTestEnvVar(const wchar_t* name) {
    wchar_t buf[1024] = {};
    DWORD n = GetEnvironmentVariableW(name, buf, static_cast<DWORD>(std::size(buf)));
    return (n > 0 && n < std::size(buf)) ? std::wstring(buf, n) : std::wstring();
}

// The repository's testdata folder: next to the executable, or in the current directory when the
// executable was built somewhere else (build\...).
static std::wstring GetTestDataDir() {
    std::wstring dir = GetExeDir() + L"\\testdata";
    if (GetFileAttributesW(dir.c_str()) == INVALID_FILE_ATTRIBUTES) {
        wchar_t cwd[MAX_PATH] = {};
        GetCurrentDirectoryW(MAX_PATH, cwd);
        dir = std::wstring(cwd) + L"\\testdata";
    }
    return dir;
}

} // namespace

// For the per-area test files (SelfTestCommon.h)
std::wstring ScratchTestDir() { return GetScratchTestDir(); }
std::wstring TestDataDir() { return GetTestDataDir(); }
std::wstring TestEnvVar(const wchar_t* name) { return GetTestEnvVar(name); }

namespace {

// Writes a minimal one-page PDF (200 x 200 pt, one filled square) with a cross-reference table, which
// Windows.Data.Pdf accepts and renders.
static bool WriteRenderablePdfForTest(const std::wstring& path) {
    const char* validPdf =
        "%PDF-1.4\n"
        "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n"
        "2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n"
        "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents 4 0 R >>\nendobj\n"
        "4 0 obj\n<< /Length 35 >>\nstream\n0.1 0.4 0.8 rg 20 20 160 160 re f\nendstream\nendobj\n"
        "xref\n0 5\n"
        "0000000000 65535 f \n"
        "0000000009 00000 n \n"
        "0000000058 00000 n \n"
        "0000000115 00000 n \n"
        "0000000202 00000 n \n"
        "trailer\n<< /Size 5 /Root 1 0 R >>\n"
        "startxref\n287\n%%EOF\n";
    return PathUtils::WriteFileBytes(path, validPdf, std::strlen(validPdf));
}

// Runs in a process of its own, started by Stage13.Test26 as `--self-test pdf-exit-child <report>`.
// Does what the program does when a PDF is selected, and returns. What is under test happens after that:
// the process then ends the way the program normally ends (wWinMain releases the PDF renderer, closes COM
// and returns), and it has to end with exit code 0.
//
// The order of events is the program's: its window is drawn with Direct2D first, which loads Windows'
// graphics libraries (DXGI, Direct3D), and only later a PDF page is rendered, which loads Windows' PDF
// library. In that order, and without PdfViewer::ReleaseRenderer, the process ends with exception 0x87A.
static int RunPdfExitChild(const std::wstring& reportPath) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);

    // A window that is never shown, drawn once with a Direct2D render target
    bool drew = false;
    HWND hwnd = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPED, 0, 0, 64, 64, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Microsoft::WRL::ComPtr<ID2D1Factory> d2dFactory;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> target;
    if (hwnd && SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2dFactory.GetAddressOf())) &&
        SUCCEEDED(d2dFactory->CreateHwndRenderTarget(D2D1::RenderTargetProperties(),
            D2D1::HwndRenderTargetProperties(hwnd, D2D1::SizeU(64, 64)), &target))) {
        target->BeginDraw();
        target->Clear(D2D1::ColorF(D2D1::ColorF::White));
        drew = SUCCEEDED(target->EndDraw());
    }

    wchar_t tmpDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmpDir);
    const std::wstring pdfPath = std::wstring(tmpDir) + L"e2_pdf_exit_child_" + std::to_wstring(GetCurrentProcessId()) + L".pdf";
    std::vector<uint8_t> bgra;
    uint32_t w = 0, h = 0, pages = 0;
    const bool rendered = WriteRenderablePdfForTest(pdfPath) &&
                          PdfViewer::RenderPdfPageToBgra(pdfPath, 0, 300, bgra, w, h, &pages) && w == 300 && h == 300;
    DeleteFileW(pdfPath.c_str());
    const bool libraryLoaded = GetModuleHandleW(L"Windows.Data.Pdf.dll") != nullptr;

    // The program lets go of its drawing resources and its window before it ends
    target.Reset();
    d2dFactory.Reset();
    if (hwnd) DestroyWindow(hwnd);

    char report[96] = {};
    const int n = sprintf_s(report, "drew=%d rendered=%d libraryLoaded=%d\r\n", drew ? 1 : 0, rendered ? 1 : 0, libraryLoaded ? 1 : 0);
    PathUtils::WriteFileBytes(reportPath, report, static_cast<size_t>(n));
    return (drew && rendered) ? 0 : 1;
}

// Stage 1: DRY PathUtils, File I/O, UTF-8/UTF-16, RFC 1951 DEFLATE & ZIP/TAR core stability (5 tests)
static void RunStage1Tests(TestCounter& tc) {
    std::wstring testDir = GetScratchTestDir();

    // Test 1.1: PathUtils normalization, extension extraction, parent & stem handling
    {
        bool ok = true;
        ok = ok && (PathUtils::GetExtension(L"C:\\dir\\Board.KiCad_PCB") == L".kicad_pcb");
        ok = ok && (PathUtils::ToUpper(L"abc_123") == L"ABC_123");
        ok = ok && (PathUtils::NormalizePathKey(L"W:/GIT/Explorer2/src/") == L"w:\\git\\explorer2\\src");
        ok = ok && (PathUtils::GetParentPath(L"C:\\Folder\\Sub\\") == L"C:\\Folder");
        ok = ok && (PathUtils::GetStem(L"archive.tar.gz", false) == L"archive.tar");
        tc.Record(ok, L"Stage1.Test1_PathUtils_DRY_Normalization");
    }

    // Test 1.2: UTF-8 <-> UTF-16 lossless round-trip with Polish diacritics & symbols
    {
        std::wstring orig = L"Zażółć gęślą jaźń — Explorer2 120.5 KB ✓";
        std::string u8 = PathUtils::WideToUtf8(orig);
        std::wstring back = PathUtils::Utf8ToWide(u8);
        bool ok = (!u8.empty() && back == orig);
        tc.Record(ok, L"Stage1.Test2_Utf8_Wide_RoundTrip", back);
    }

    // Test 1.3: Non-locking ReadFileBytes & WriteFileBytes round-trip
    {
        std::wstring fpath = testDir + L"\\stage1_io_test.bin";
        std::vector<uint8_t> payload(4096);
        for (size_t i = 0; i < payload.size(); ++i) payload[i] = static_cast<uint8_t>((i * 73 + 19) & 0xFF);
        bool wrote = PathUtils::WriteFileBytes(fpath, payload.data(), payload.size());
        std::vector<uint8_t> readBack;
        uint64_t totalSz = 0;
        bool readOk = PathUtils::ReadFileBytes(fpath, 1024 * 1024, readBack, &totalSz);
        DeleteFileW(fpath.c_str());
        bool ok = wrote && readOk && totalSz == 4096 && readBack == payload;
        tc.Record(ok, L"Stage1.Test3_SharedFileIO_NonLocking");
    }

    // Test 1.4: RFC 1951 Raw & Fixed Huffman DEFLATE decompression
    {
        // Stored DEFLATE block (BFINAL=1, BTYPE=00, LEN=5, NLEN=~5, "HELLO")
        const uint8_t storedDeflate[] = { 0x01, 0x05, 0x00, 0xFA, 0xFF, 'H', 'E', 'L', 'L', 'O' };
        std::vector<uint8_t> outStored;
        bool ok1 = ZipDeflate::InflateRaw(storedDeflate, sizeof(storedDeflate), outStored) &&
                   outStored.size() == 5 && std::memcmp(outStored.data(), "HELLO", 5) == 0;

        // Fixed Huffman DEFLATE stream for "Explorer2_Explorer2"
        // Let's also test Gzip header + DEFLATE block
        const uint8_t gzipHello[] = {
            0x1F, 0x8B, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0B,
            0x01, 0x05, 0x00, 0xFA, 0xFF, 'H', 'E', 'L', 'L', 'O',
            0x00, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00
        };
        std::vector<uint8_t> outGzip;
        bool ok2 = ZipDeflate::InflateGzip(gzipHello, sizeof(gzipHello), outGzip) &&
                   outGzip.size() == 5 && std::memcmp(outGzip.data(), "HELLO", 5) == 0;
        tc.Record(ok1 && ok2, L"Stage1.Test4_RFC1951_Deflate_And_Gzip");
    }

    // Test 1.4b: Deflate with Huffman codes longer than the decoder's 10-bit lookup table (slow path),
    // CRC-32 / CRC-32C known-answer values, running CRC continuation, and the shared LZ4 block decoder
    {
        // zlib level 9 raw stream of 3000 skewed bytes: literal/length codes up to 11 bits
        static const uint8_t longCodeDeflate[] = {
            0x3D, 0x96, 0xBB, 0xCB, 0x6D, 0x57, 0x15, 0xC5, 0xE7, 0x63, 0xBD, 0xF6, 0xDE, 0xE7, 0x9C, 0x9B, 0xEB, 0x4D, 0xA5, 0xE0, 0x5F, 0x70, 0x0B, 0x09,
            0x58, 0x59, 0x2A, 0x4A, 0x4C, 0x61, 0x65, 0x97, 0x4A, 0xB0, 0xF0, 0x51, 0xD8, 0xA4, 0x10, 0x09, 0x36, 0x9A, 0x22, 0x90, 0x4E, 0x08, 0x0A, 0xA2,
            0x90, 0xC2, 0x46, 0x52, 0xA8, 0x85, 0x95, 0x48, 0xEC, 0x04, 0xB5, 0xB7, 0xB5, 0x8B, 0xC4, 0xCA, 0xC6, 0x2E, 0xBF, 0x31, 0xD7, 0x87, 0xE7, 0x3B,
            0xE7, 0x3B, 0x67, 0xEF, 0xBD, 0xD6, 0x7C, 0x8C, 0x39, 0xE6, 0x98, 0xCB, 0x5A, 0xF8, 0x1B, 0xDE, 0xDD, 0xDC, 0xC2, 0xA3, 0xB9, 0xD9, 0xCD, 0x2C,
            0x4C, 0x9F, 0xE4, 0x5E, 0x9B, 0x1E, 0x17, 0x0F, 0xFD, 0x8C, 0x0C, 0x5F, 0xB1, 0xD2, 0xEC, 0x6F, 0xF6, 0xDA, 0xF4, 0x8C, 0xCE, 0xC3, 0xE6, 0xEE,
            0xED, 0x65, 0x1C, 0xAC, 0xEE, 0x6F, 0x74, 0x76, 0x59, 0x66, 0x6D, 0xEF, 0x7C, 0xB1, 0x5D, 0x5F, 0x58, 0x4D, 0x0F, 0x7D, 0xDB, 0x8B, 0xBA, 0xD9,
            0xAC, 0x07, 0x1F, 0xEE, 0x87, 0x45, 0x84, 0xF9, 0xEA, 0x91, 0x2C, 0x39, 0x02, 0xEF, 0x36, 0x23, 0x8F, 0xCF, 0x24, 0xDE, 0xD9, 0xED, 0xDC, 0x88,
            0xD3, 0xD3, 0x62, 0xF0, 0xE3, 0x62, 0xAF, 0xFF, 0x5B, 0x51, 0x99, 0x1E, 0x94, 0xF1, 0x70, 0x1F, 0x04, 0x8F, 0x21, 0x9B, 0xDC, 0x8C, 0xE8, 0xCB,
            0x5A, 0x8B, 0x94, 0xB7, 0xE8, 0xDE, 0x9B, 0xB5, 0x88, 0xEF, 0x6A, 0x81, 0x9D, 0xD9, 0x2D, 0x3B, 0x9B, 0x76, 0x76, 0x38, 0x5E, 0xC9, 0x73, 0x77,
            0x39, 0xC7, 0x24, 0x91, 0x47, 0xA5, 0xE0, 0xD9, 0x7D, 0xB8, 0x0D, 0xD6, 0x03, 0x09, 0x6F, 0x96, 0xB4, 0x1E, 0x04, 0x89, 0x8B, 0xCE, 0x0D, 0x1B,
            0xFC, 0x3D, 0x04, 0x9A, 0x01, 0xCA, 0x08, 0x6F, 0xB8, 0xF4, 0xE8, 0x19, 0xA7, 0xB5, 0x0B, 0xA0, 0xE4, 0x43, 0xD1, 0xD4, 0xBF, 0x1F, 0xCC, 0x57,
            0xB9, 0x85, 0xD5, 0x66, 0x97, 0xDF, 0xD9, 0x3D, 0xCD, 0x47, 0xAB, 0x3D, 0xA0, 0xE6, 0xC0, 0x3C, 0x1C, 0x97, 0x66, 0x7F, 0xC1, 0x6F, 0x60, 0x99,
            0xB4, 0x23, 0xDE, 0x62, 0xE1, 0x7B, 0x15, 0xDA, 0x51, 0x40, 0x7A, 0x8E, 0xA1, 0x6C, 0x95, 0xBD, 0x09, 0x0F, 0xFF, 0xAB, 0xF2, 0xD0, 0x0A, 0x2B,
            0xC8, 0xC7, 0x06, 0x05, 0x58, 0x58, 0x32, 0xA2, 0x9D, 0x42, 0xE3, 0x48, 0xF2, 0x37, 0x55, 0x52, 0x35, 0x0C, 0xCA, 0xC6, 0xD7, 0x54, 0x06, 0x8B,
            0x0A, 0x36, 0x2F, 0x13, 0xB3, 0xAD, 0xAE, 0xAA, 0x44, 0xEA, 0x43, 0xA4, 0x4D, 0x16, 0x15, 0x18, 0x6F, 0x02, 0x35, 0xEA, 0x77, 0xAB, 0x5C, 0xEC,
            0x7B, 0xA3, 0xE5, 0x4A, 0xA1, 0x33, 0x65, 0xD7, 0x3B, 0x61, 0xB7, 0x68, 0x42, 0x19, 0xB7, 0xE4, 0xA1, 0xD2, 0xF7, 0x67, 0x21, 0x43, 0xFC, 0x6E,
            0xB3, 0x83, 0x0B, 0x56, 0xEE, 0x7C, 0x92, 0x5C, 0x54, 0x32, 0x6D, 0x1C, 0x3E, 0x7E, 0x91, 0x50, 0xAA, 0x29, 0x2E, 0xD0, 0xF2, 0x96, 0x9B, 0x80,
            0xF9, 0xA7, 0x96, 0x7D, 0x28, 0x49, 0x2C, 0xA7, 0x2B, 0x08, 0xC0, 0x02, 0x27, 0x55, 0xAD, 0x2E, 0x59, 0x7B, 0xA8, 0x7A, 0x49, 0x06, 0x8A, 0x1A,
            0x48, 0x41, 0x94, 0x88, 0x96, 0x90, 0x25, 0x18, 0x0C, 0xB2, 0xF0, 0x63, 0x6B, 0xEB, 0x5D, 0x76, 0xA4, 0x7F, 0x5D, 0xAB, 0x78, 0x2D, 0x5D, 0xA5,
            0x40, 0xDF, 0x2F, 0x57, 0x42, 0x43, 0x68, 0xA9, 0x52, 0x6D, 0x83, 0xE7, 0xE4, 0xEB, 0x95, 0xBB, 0x7F, 0x8B, 0xC8, 0x9F, 0xE0, 0xD6, 0xAB, 0xDD,
            0x82, 0xFC, 0xE0, 0xAA, 0x77, 0x5B, 0xCB, 0xB4, 0x81, 0x1C, 0x8F, 0x37, 0x71, 0x38, 0x1B, 0xF4, 0x50, 0x82, 0x62, 0xED, 0xF9, 0x8C, 0x2A, 0xBD,
            0x59, 0x35, 0x99, 0x5E, 0x26, 0xE4, 0xC5, 0xA7, 0xBD, 0x82, 0xF1, 0xF4, 0x47, 0x0E, 0xDB, 0x14, 0xAC, 0x4E, 0xB0, 0xCF, 0xAA, 0x98, 0x47, 0x08,
            0xBF, 0x14, 0xD5, 0xBA, 0x88, 0xFF, 0xC0, 0xD3, 0x6D, 0x07, 0x18, 0x83, 0x64, 0xDB, 0xA6, 0x80, 0xEE, 0xC0, 0xC0, 0xDA, 0x3A, 0xB2, 0xD2, 0xAC,
            0x2A, 0xBD, 0xAA, 0xFC, 0xC6, 0xAC, 0x76, 0x00, 0x35, 0xD8, 0x79, 0x87, 0x9C, 0xDF, 0x07, 0x7B, 0xD8, 0x5A, 0xE4, 0x12, 0x84, 0xC1, 0x06, 0x30,
            0xB8, 0xD2, 0x7E, 0x08, 0x57, 0xBF, 0x49, 0xA3, 0x44, 0xBE, 0x34, 0xB1, 0x78, 0x68, 0xB7, 0x28, 0x94, 0x62, 0xFB, 0xF3, 0x89, 0xFD, 0x93, 0x22,
            0xC0, 0x67, 0xAC, 0xB5, 0xFC, 0x44, 0x05, 0x16, 0xAA, 0x5A, 0x98, 0x45, 0x99, 0xE5, 0x47, 0xF5, 0x9C, 0xEB, 0x92, 0x02, 0x9E, 0x02, 0xB7, 0x4A,
            0x46, 0x3F, 0x7C, 0x75, 0xE4, 0x5B, 0xCD, 0x0E, 0x9A, 0x81, 0x3D, 0x4D, 0xCD, 0x75, 0x27, 0x6C, 0x85, 0x36, 0xF2, 0xF8, 0x51, 0xC4, 0x87, 0x0A,
            0x7D, 0xAE, 0x36, 0x56, 0xCC, 0x77, 0xC1, 0x31, 0x59, 0xBB, 0x8A, 0x09, 0x9D, 0x30, 0x07, 0x02, 0xD0, 0xBA, 0x0A, 0x8C, 0xC9, 0xE7, 0x5D, 0xEE,
            0x30, 0xCA, 0xC5, 0x14, 0xE0, 0x4A, 0x31, 0x3A, 0xC1, 0xB6, 0x75, 0x8F, 0x4F, 0xFA, 0xDF, 0x8B, 0x9F, 0xF1, 0x9C, 0x6B, 0xE2, 0x6D, 0x6A, 0x6A,
            0x61, 0xB6, 0xB9, 0x64, 0xEA, 0xB4, 0xF4, 0x57, 0x10, 0x04, 0x69, 0x01, 0xDD, 0x37, 0x8F, 0x28, 0xF2, 0x62, 0xF9, 0xC7, 0x39, 0x05, 0x36, 0x71,
            0x2D, 0x31, 0x52, 0xB4, 0xA9, 0x7E, 0xF5, 0xDC, 0x3F, 0x90, 0x13, 0x2D, 0xDB, 0x64, 0x89, 0xA9, 0xF2, 0x00, 0xC2, 0xF9, 0xF3, 0xA5, 0xFB, 0x2D,
            0x4E, 0xA8, 0x7B, 0x65, 0x67, 0x33, 0x62, 0xB6, 0x1E, 0x14, 0x56, 0x14, 0x26, 0xB0, 0x35, 0x76, 0x83, 0xE6, 0x00, 0xF9, 0xD8, 0xCD, 0x96, 0x9D,
            0xC7, 0x7E, 0xAF, 0x7A, 0xB2, 0xB2, 0x95, 0x67, 0x39, 0x44, 0xBB, 0x8A, 0x8E, 0x33, 0xA4, 0x57, 0x54, 0x0A, 0x45, 0x12, 0x9C, 0xAA, 0xA3, 0xE4,
            0xE6, 0x0F, 0xF0, 0xCA, 0x0E, 0xEC, 0xC4, 0xDB, 0x36, 0x57, 0x1E, 0xBB, 0x8D, 0x8B, 0xA5, 0x94, 0x8A, 0x48, 0xDA, 0x51, 0x0A, 0x10, 0x3B, 0x5D,
            0xD5, 0x42, 0xFF, 0xC4, 0x30, 0x2B, 0x40, 0x16, 0x30, 0x0A, 0x90, 0x0F, 0xC2, 0x7F, 0x87, 0xCF, 0x2E, 0xD5, 0xF5, 0x43, 0x9A, 0x51, 0x9A, 0xB6,
            0x19, 0x86, 0x26, 0xFD, 0xCC, 0xEC, 0x3B, 0xBF, 0xFC, 0x18, 0x7B, 0xDE, 0xFF, 0xBB, 0x3D, 0x68, 0x8D, 0xDD, 0xEE, 0x93, 0x35, 0x2F, 0x48, 0xC9,
            0xE7, 0xD9, 0x9F, 0xD8, 0xA6, 0xAE, 0xF3, 0xEA, 0xEA, 0xB1, 0x7B, 0x87, 0xB0, 0x71, 0xDA, 0x44, 0x12, 0xF2, 0x18, 0x7A, 0xFA, 0x35, 0x51, 0xE5,
            0x20, 0xD7, 0xA3, 0x20, 0x0C, 0xB1, 0x4B, 0x5A, 0x2A, 0x39, 0x4A, 0xA5, 0x2E, 0x8D, 0x84, 0x21, 0xDC, 0xB2, 0x07, 0x41, 0xE1, 0x85, 0x49, 0x43,
            0xA1, 0x43, 0x2D, 0x94, 0xD5, 0xF9, 0x85, 0x4C, 0x93, 0xF8, 0xC6, 0x6E, 0xE9, 0x52, 0x55, 0x02, 0x90, 0xEE, 0xBA, 0xC6, 0x8A, 0x5C, 0xEF, 0x90,
            0xD0, 0xFD, 0xBC, 0x64, 0x7F, 0x56, 0xFA, 0x76, 0xA7, 0xCD, 0x13, 0x01, 0x3F, 0x52, 0x32, 0x07, 0x93, 0x31, 0xA0, 0x6D, 0x94, 0x42, 0x82, 0xF3,
            0xED, 0x21, 0x69, 0x4F, 0x91, 0x2B, 0xE3, 0x41, 0x7C, 0xFD, 0xCB, 0xD5, 0xF2, 0x87, 0xD2, 0x9A, 0x34, 0x72, 0x2F, 0xBA, 0xE3, 0xFD, 0xC1, 0xF2,
            0x16, 0x95, 0xBA, 0x6F, 0x12, 0x2B, 0x7B, 0x4C, 0x66, 0x3B, 0xD9, 0x9B, 0x7B, 0x60, 0xD4, 0x94, 0x6A, 0x72, 0x3C, 0x91, 0xBD, 0x3D, 0x01, 0x7D,
            0xD4, 0x54, 0x11, 0x0A, 0x62, 0xA6, 0x62, 0xFF, 0x92, 0xDB, 0x69, 0x95, 0x58, 0x54, 0xCE, 0xF5, 0xAB, 0xF8, 0x72, 0x4C, 0x96, 0xFF, 0xA3, 0xD5,
            0xD0, 0x55, 0xD6, 0xC5, 0xCA, 0x5D, 0xCD, 0xDF, 0x5C, 0x2A, 0xBA, 0xA6, 0x59, 0xF8, 0xCB, 0x59, 0xFC, 0x6E, 0xC2, 0x89, 0xC0, 0x4F, 0x41, 0x01,
            0xC8, 0xFF, 0xAB, 0x26, 0x61, 0x42, 0xD8, 0x0E, 0x1D, 0x01, 0x41, 0xDB, 0xA5, 0x56, 0x2E, 0xD5, 0x13, 0x86, 0x53, 0x4A, 0x57, 0xD5, 0x9F, 0x6A,
            0x33, 0xF7, 0xCF, 0xA3, 0x12, 0xF9, 0x20, 0x68, 0x0A, 0x16, 0x5B, 0x7C, 0x29, 0x21, 0x9B, 0x7F, 0x82, 0x11, 0x9A, 0xFB, 0x9E, 0xB1, 0x6E, 0x6A,
            0x61, 0x24, 0x21, 0xAB, 0xD5, 0x4B, 0x3E, 0xCF, 0xA5, 0x89, 0xAF, 0x8E, 0x69, 0x25, 0xA1, 0x26, 0x89, 0x79, 0x3F, 0x3E, 0x94, 0xEE, 0xC0, 0x38,
            0xA1, 0xD3, 0xFB, 0xC8, 0x3D, 0xFD, 0xD4, 0x1D, 0x5A, 0xEC, 0xFE, 0xC7, 0x42, 0x51, 0x43, 0x00, 0xE9, 0xB8, 0x24, 0x09, 0x6A, 0x89, 0x8F, 0x70,
            0x57, 0x2D, 0x8A, 0x73, 0x42, 0xDB, 0x45, 0x17, 0x49, 0x4A, 0x88, 0x7F, 0x5F, 0xA8, 0x1F, 0x76, 0x50, 0xF3, 0xE7, 0x48, 0x80, 0xFF, 0x0A, 0x98,
            0x86, 0xE4, 0x59, 0xD4, 0x5C, 0x74, 0x7C, 0xC6, 0xB8, 0xB9, 0xBA, 0xFC, 0x56, 0x2A, 0xBE, 0xA5, 0xA8, 0x1C, 0x4F, 0x49, 0x2D, 0xCC, 0x6A, 0xC5,
            0x1A, 0xE9, 0x42, 0x3E, 0xF4, 0xAB, 0xEF, 0x0A, 0xF2, 0xEB, 0xAA, 0x21, 0xA7, 0x79, 0xA7, 0xC7, 0xA6, 0x49, 0x59, 0xCD, 0xB0, 0xB1, 0xE6, 0x6C,
            0xA0, 0xB5, 0x62, 0x6B, 0x14, 0xC3, 0x85, 0x4E, 0xD4, 0x21, 0x66, 0x54, 0x6A, 0xBD, 0x44, 0x39, 0xE2, 0xFF, 0x3D, 0x10, 0xA8, 0x59, 0xAB, 0x79,
            0x36, 0xA4, 0x57, 0xFD, 0x9D, 0x28, 0x12, 0x33, 0x02, 0xAB, 0x93, 0x00, 0x71, 0x2A, 0x33, 0x44, 0x57, 0xD3, 0xAC, 0x4C, 0x59, 0x29, 0x39, 0x13,
            0xEB, 0x51, 0x41, 0xF9, 0xB8, 0x96, 0x3F, 0x4D, 0x9C, 0x63, 0x1F, 0x2D, 0x54, 0x57, 0x6A, 0x71, 0xA8, 0x2B, 0x44, 0x99, 0xB0, 0x6B, 0xEF, 0xBB,
            0xD5, 0xA2, 0x2B, 0x47, 0x55, 0x81, 0xA7, 0x88, 0x13, 0x0D, 0x38, 0x35, 0xC5, 0x5F, 0x14, 0x98, 0x0A, 0x4A, 0x67, 0x15, 0x60, 0xC8, 0x43, 0x4C,
            0x38, 0x76, 0x13, 0x5D, 0xB0, 0xA1, 0x7D, 0xE3, 0xF8, 0xC2, 0x50, 0x28, 0x38, 0xFB, 0xE9, 0x9F, 0x19, 0x18, 0x57, 0xD8, 0xBF, 0x84, 0x9D, 0xC6,
            0x23, 0x55, 0x44, 0x5C, 0x95, 0xDD, 0x66, 0x7D, 0x61, 0x5D, 0x87, 0x2B, 0xCD, 0x24, 0x69, 0x78, 0xE4, 0x47, 0x7E, 0x0E, 0xB2, 0xC9, 0xF6, 0x34,
            0x1B, 0x21, 0x52, 0x89, 0x9E, 0x71, 0xEA, 0xA0, 0x7D, 0x6A, 0x96, 0x8A, 0x38, 0x9A, 0x90, 0x16, 0xBF, 0x3E, 0xF1, 0x74, 0x47, 0xF7, 0xCE, 0x5E,
            0x03, 0xEA, 0x2B, 0xFF, 0xE4, 0x18, 0xD0, 0xE6, 0xCD, 0xD6, 0xCC, 0xB7, 0x49, 0x4D, 0x83, 0xAB, 0x86, 0xEE, 0xFB, 0x3A, 0xE6, 0x54, 0x43, 0xDB,
            0x53, 0xE8, 0xC2, 0x47, 0x3A, 0x53, 0x90, 0xC9, 0x56, 0x6C, 0x81, 0x86, 0x65, 0xCF, 0x7C, 0x8B, 0x35, 0x19, 0xFF, 0x56, 0x00, 0x64, 0xD6, 0x01,
            0x10, 0x7E, 0x0C, 0xD0, 0x43, 0xE3, 0x62, 0x55, 0xC7, 0x57, 0xE3, 0xCE, 0xA2, 0x81, 0x54, 0x6A, 0xD5, 0x7C, 0xA7, 0xB8, 0x62, 0xB5, 0x57, 0x25,
            0x52, 0x17, 0xC2, 0x2C, 0x90, 0x75, 0x29, 0xF1, 0x5C, 0x36, 0xE1, 0x72, 0x93, 0x16, 0xEC, 0x16, 0x52, 0xB5, 0xC7, 0x3E, 0x36, 0x76, 0x9D, 0x57,
            0xA2, 0x4C, 0x74, 0x39, 0xFF, 0x9C, 0x58, 0x1D, 0xF9, 0xBA, 0x50, 0x97, 0xE0, 0xD3, 0xC8, 0xA9, 0x7D, 0x55, 0x2F, 0x9A, 0x8B, 0x11, 0x16, 0x25,
            0x62, 0xDE, 0x9E, 0x8E, 0x67, 0x30, 0xE1, 0xF5, 0xFF, 0x14, 0xD7, 0xD4, 0xA4, 0xA8, 0xD0, 0x90, 0x05, 0xDE, 0x08, 0x16, 0x24, 0xB9, 0xE4, 0x45,
            0x59, 0x8B, 0xE8, 0x2B, 0x0E, 0xC5, 0xF5, 0x45, 0xD5, 0x57, 0xB4, 0xE0, 0x30, 0x38, 0x07, 0x27, 0xC7, 0xEB, 0x53,
        };
        std::vector<uint8_t> inflated;
        bool okLong = ZipDeflate::InflateRaw(longCodeDeflate, sizeof(longCodeDeflate), inflated) &&
                      inflated.size() == 3000 && Checksum::Crc32(inflated.data(), inflated.size()) == 0xEB7D81F5u;
        // Truncated copy must fail instead of producing output from missing bits
        std::vector<uint8_t> truncatedOut;
        bool okTrunc = !ZipDeflate::InflateRaw(longCodeDeflate, sizeof(longCodeDeflate) - 40, truncatedOut);

        const uint8_t check[] = { '1', '2', '3', '4', '5', '6', '7', '8', '9' };
        bool okCrc = Checksum::Crc32(check, 9) == 0xCBF43926u && Checksum::Crc32C(check, 9) == 0xE3069283u &&
                     Checksum::Crc32(check + 4, 5, Checksum::Crc32(check, 4)) == 0xCBF43926u &&
                     Checksum::Crc32(check, 0) == 0u;

        // LZ4 block: literals "abcd", then a match of 8 at offset 4 (overlapping copy), then final literal "Z"
        const uint8_t lz4Blk[] = { 0x44, 'a', 'b', 'c', 'd', 0x04, 0x00, 0x10, 'Z' };
        std::vector<uint8_t> lz4Out;
        bool okLz4 = Lz4::DecodeBlockExact(lz4Blk, sizeof(lz4Blk), 13, lz4Out) &&
                     std::string(lz4Out.begin(), lz4Out.end()) == "abcdabcdabcdZ";
        std::vector<uint8_t> lz4Bad;
        const uint8_t lz4BadOff[] = { 0x44, 'a', 'b', 'c', 'd', 0x09, 0x00, 0x10, 'Z' }; // offset reaches before the block
        bool okLz4Reject = !Lz4::DecodeBlockExact(lz4BadOff, sizeof(lz4BadOff), 13, lz4Bad);
        std::vector<uint8_t> lz4Capped;
        bool okLz4Cap = !Lz4::DecodeBlockAppend(lz4Blk, sizeof(lz4Blk), lz4Capped, 0, 10);

        tc.Record(okLong && okTrunc && okCrc && okLz4 && okLz4Reject && okLz4Cap,
                  L"Stage1.Test4b_LongHuffmanCodes_Crc32_Lz4Block",
                  L"long=" + std::to_wstring(okLong) + L" trunc=" + std::to_wstring(okTrunc) +
                  L" crc=" + std::to_wstring(okCrc) + L" lz4=" + std::to_wstring(okLz4) +
                  L" lz4Reject=" + std::to_wstring(okLz4Reject) + L" lz4Cap=" + std::to_wstring(okLz4Cap));
    }

    // Test 1.5: In-Memory & File ZIP Central Directory + Extraction verification
    {
        // Construct a valid minimal ZIP archive with 1 file "folder/test.txt" ("DATA1234")
        std::wstring zipPath = testDir + L"\\stage1_test.zip";
        const char* fn = "folder/test.txt";
        const char* content = "DATA1234";
        uint16_t fnLen = 15;
        uint32_t dataLen = 8;
        std::vector<uint8_t> zipBytes;
        auto push16 = [&](uint16_t v) { zipBytes.push_back(v & 0xFF); zipBytes.push_back((v >> 8) & 0xFF); };
        auto push32 = [&](uint32_t v) {
            zipBytes.push_back(v & 0xFF); zipBytes.push_back((v >> 8) & 0xFF);
            zipBytes.push_back((v >> 16) & 0xFF); zipBytes.push_back((v >> 24) & 0xFF);
        };
        // Local file header @ 0
        push32(0x04034B50u); push16(20); push16(0); push16(0); push16(0); push16(0);
        push32(0); push32(dataLen); push32(dataLen); push16(fnLen); push16(0);
        zipBytes.insert(zipBytes.end(), fn, fn + fnLen);
        zipBytes.insert(zipBytes.end(), content, content + dataLen);
        uint32_t cdOffset = static_cast<uint32_t>(zipBytes.size());
        // Central directory header
        push32(0x02014B50u); push16(20); push16(20); push16(0); push16(0); push16(0); push16(0);
        push32(0); push32(dataLen); push32(dataLen); push16(fnLen); push16(0); push16(0);
        push16(0); push16(0); push32(0); push32(0);
        zipBytes.insert(zipBytes.end(), fn, fn + fnLen);
        uint32_t cdSize = static_cast<uint32_t>(zipBytes.size()) - cdOffset;
        // EOCD
        push32(0x06054B50u); push16(0); push16(0); push16(1); push16(1);
        push32(cdSize); push32(cdOffset); push16(0);

        PathUtils::WriteFileBytes(zipPath, zipBytes.data(), zipBytes.size());
        std::vector<ZipDeflate::ArchiveItemMeta> entries;
        bool listed = ZipDeflate::ListZipEntriesFromFile(zipPath, entries);
        std::vector<uint8_t> extracted;
        bool extOk = ZipDeflate::ExtractZipFileByName(zipPath, L"folder/test.txt", extracted);
        DeleteFileW(zipPath.c_str());

        bool ok = listed && entries.size() == 1 && entries[0].name == L"test.txt" &&
                  extOk && extracted.size() == 8 && std::memcmp(extracted.data(), "DATA1234", 8) == 0;
        tc.Record(ok, L"Stage1.Test5_ZipCentralDir_And_Extraction");
    }
}

// Stage 2: EDA Viewer — KiCad PCB, KiCad Schematic, Eagle Board, Eagle Schematic, Gerber RS-274X + 3D Parts (5 tests)
static void RunStage2Tests(TestCounter& tc) {
    std::wstring testDir = GetScratchTestDir();

    // Test 2.1: KiCad PCB (.kicad_pcb) with footprints, SMD pads, vias, copper traces & 3D part classification
    {
        std::wstring pcbPath = testDir + L"\\test_board.kicad_pcb";
        const char* kicadPcb = R"((kicad_pcb (version 20221018)
          (net 0 "") (net 1 "VCC") (net 2 "GND")
          (gr_rect (start 0 0) (end 50 35) (layer "Edge.Cuts") (width 0.15))
          (segment (start 10 10) (end 30 10) (width 0.4) (layer "F.Cu") (net 1))
          (via (at 20 15) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 2))
          (footprint "Package_SO:SOIC-8" (layer "F.Cu") (at 25 18 90)
            (fp_text reference "U1" (at 0 -3) (layer "F.SilkS"))
            (fp_text value "NE555" (at 0 3) (layer "F.Fab"))
            (pad "1" smd rect (at -1.9 -2.4 90) (size 0.6 1.5) (layers "F.Cu"))
            (pad "2" smd rect (at -0.63 -2.4 90) (size 0.6 1.5) (layers "F.Cu"))
          )
          (footprint "Resistor_SMD:R_0805" (layer "F.Cu") (at 12 12 0)
            (fp_text reference "R1" (at 0 -1.5) (layer "F.SilkS"))
            (fp_text value "10k" (at 0 1.5) (layer "F.Fab"))
            (pad "1" smd rect (at -0.95 0) (size 0.9 1.3) (layers "F.Cu"))
            (pad "2" smd rect (at 0.95 0) (size 0.9 1.3) (layers "F.Cu"))
          )
        ))";
        PathUtils::WriteFileBytes(pcbPath, kicadPcb, std::strlen(kicadPcb));
        ParsedEdaBoard brd;
        bool ok = EdaViewer::InspectEdaFile(pcbPath, brd) &&
                  brd.kind == EdaDocKind::KiCadPcb &&
                  brd.components.size() == 2 &&
                  brd.components[0].category == EdaPartCategory::IC_Package &&
                  brd.components[1].category == EdaPartCategory::ResistorSMD &&
                  brd.pads.size() == 4 && brd.vias.size() == 1 && brd.traces.size() >= 5;
        DeleteFileW(pcbPath.c_str());
        tc.Record(ok, L"Stage2.Test1_KiCad_PCB_And_3DParts");
    }

    // Test 2.2: KiCad Schematic (.kicad_sch) with wires, buses, and symbols
    {
        std::wstring schPath = testDir + L"\\test_schem.kicad_sch";
        const char* kicadSch = R"((kicad_sch (version 20230121)
          (wire (pts (xy 50.8 40.64) (xy 76.2 40.64)))
          (symbol (lib_id "Device:R") (at 63.5 40.64 0)
            (property "Reference" "R10" (at 63.5 38.1 0))
            (property "Value" "4.7k" (at 63.5 43.18 0))
          )
        ))";
        PathUtils::WriteFileBytes(schPath, kicadSch, std::strlen(kicadSch));
        ParsedEdaBoard sch;
        bool ok = EdaViewer::InspectEdaFile(schPath, sch) &&
                  sch.kind == EdaDocKind::KiCadSch &&
                  sch.components.size() == 1 &&
                  sch.components[0].refDes == L"R10" &&
                  sch.traces.size() >= 5;
        DeleteFileW(schPath.c_str());
        tc.Record(ok, L"Stage2.Test2_KiCad_Schematic_Parser");
    }

    // Test 2.3: Eagle XML Board (.brd) with packages, SMD/THT pads, elements, and copper wires
    {
        std::wstring brdPath = testDir + L"\\eagle_test.brd";
        const char* eagleBrd = R"(<?xml version="1.0" encoding="utf-8"?>
        <eagle version="9.6.2"><drawing><board>
          <plain><wire x1="0" y1="0" x2="40" y2="0" width="0.2" layer="20"/></plain>
          <libraries><library name="rcl"><packages>
            <package name="C0603">
              <smd name="1" x="-0.75" y="0" dx="0.8" dy="0.8" layer="1"/>
              <smd name="2" x="0.75" y="0" dx="0.8" dy="0.8" layer="1"/>
            </package>
          </packages></library></libraries>
          <elements>
            <element name="C1" library="rcl" package="C0603" value="100nF" x="15.5" y="10.2" rot="R90"/>
          </elements>
          <signals><signal name="GND">
            <wire x1="5" y1="5" x2="15.5" y2="10.2" width="0.3" layer="1"/>
            <via x="10" y="8" extent="1-16" drill="0.5" diameter="1.0"/>
          </signal></signals>
        </board></drawing></eagle>)";
        PathUtils::WriteFileBytes(brdPath, eagleBrd, std::strlen(eagleBrd));
        ParsedEdaBoard brd;
        bool ok = EdaViewer::InspectEdaFile(brdPath, brd) &&
                  brd.kind == EdaDocKind::EagleBrd &&
                  brd.components.size() == 1 &&
                  brd.components[0].refDes == L"C1" &&
                  brd.components[0].category == EdaPartCategory::CapacitorSMD &&
                  brd.pads.size() == 2 && brd.vias.size() == 1;
        DeleteFileW(brdPath.c_str());
        tc.Record(ok, L"Stage2.Test3_Eagle_XML_Board_And_3DParts");
    }

    // Test 2.4: Eagle XML Schematic (.sch) with parts, instances, and net wires
    {
        std::wstring schPath = testDir + L"\\eagle_test.sch";
        const char* eagleSch = R"(<?xml version="1.0" encoding="utf-8"?>
        <eagle version="9.6.2"><drawing><schematic>
          <parts><part name="U2" library="mcu" deviceset="ATMEGA328P" value="ATMEGA328P"/></parts>
          <sheets><sheet>
            <instances><instance part="U2" gate="G$1" x="50.8" y="38.1" rot="R0"/></instances>
            <nets><net name="VCC"><segment><wire x1="25.4" y1="38.1" x2="50.8" y2="38.1" width="0.15" layer="91"/></segment></net></nets>
          </sheet></sheets>
        </schematic></drawing></eagle>)";
        PathUtils::WriteFileBytes(schPath, eagleSch, std::strlen(eagleSch));
        ParsedEdaBoard sch;
        bool ok = EdaViewer::InspectEdaFile(schPath, sch) &&
                  sch.kind == EdaDocKind::EagleSch &&
                  sch.components.size() == 1 &&
                  sch.components[0].refDes == L"U2" &&
                  !sch.traces.empty();
        DeleteFileW(schPath.c_str());
        tc.Record(ok, L"Stage2.Test4_Eagle_XML_Schematic_Parser");
    }

    // Test 2.5: Gerber RS-274X (.gtl) & Excellon Drill (.drl) parser
    {
        std::wstring gbrPath = testDir + L"\\top_copper.gtl";
        const char* gerber = "%FSLAX24Y24*%\n%MOMM*%\n%ADD10C,0.254*%\n%ADD11C,1.500*%\nD10*\nX100000Y100000D02*\nX250000Y100000D01*\nD11*\nX250000Y100000D03*\nM02*\n";
        PathUtils::WriteFileBytes(gbrPath, gerber, std::strlen(gerber));
        ParsedEdaBoard gbr;
        bool ok1 = EdaViewer::InspectEdaFile(gbrPath, gbr) &&
                   gbr.kind == EdaDocKind::GerberLayer &&
                   gbr.traces.size() == 1 && gbr.pads.size() == 1;
        DeleteFileW(gbrPath.c_str());

        std::wstring drlPath = testDir + L"\\board.drl";
        const char* drill = "M48\nMETRIC\nT01C0.800\n%\nT01\nX10.0Y15.0\nX20.0Y25.0\nM30\n";
        PathUtils::WriteFileBytes(drlPath, drill, std::strlen(drill));
        ParsedEdaBoard drl;
        bool ok2 = EdaViewer::InspectEdaFile(drlPath, drl) &&
                   drl.kind == EdaDocKind::ExcellonDrill &&
                   drl.vias.size() == 2;
        DeleteFileW(drlPath.c_str());
        tc.Record(ok1 && ok2, L"Stage2.Test5_Gerber_RS274X_And_Excellon_Drill");
    }
}

// Stage 3: Expanded 3D Model Viewers — OBJ/STL, Quake II MD2, Quake III MD3, Blender .blend, 3DS & GLB (5 tests)
static void RunStage3Tests(TestCounter& tc) {
    std::wstring testDir = GetScratchTestDir();

    // Test 3.1: Wavefront OBJ (with quad triangulation) & Binary STL
    {
        std::wstring objPath = testDir + L"\\cube.obj";
        const char* objTxt =
            "v -1 -1 -1\nv 1 -1 -1\nv 1 1 -1\nv -1 1 -1\n"
            "f 1 2 3 4\n";
        PathUtils::WriteFileBytes(objPath, objTxt, std::strlen(objTxt));
        LoadedMesh3D mObj;
        bool okObj = Model3DViewer::InspectMeshFile(objPath, mObj) &&
                     mObj.rawVertexCount == 4 && mObj.rawTriangleCount == 2;
        DeleteFileW(objPath.c_str());
        tc.Record(okObj, L"Stage3.Test1_Wavefront_OBJ_QuadTriangulation");
    }

    // Test 3.2: Quake II .md2 (IDP2 v8 binary model)
    {
        std::wstring md2Path = testDir + L"\\test.md2";
        struct Md2Hdr {
            int32_t ident, version, skinwidth, skinheight, framesize;
            int32_t num_skins, num_xyz, num_st, num_tris, num_glcmds, num_frames;
            int32_t ofs_skins, ofs_st, ofs_tris, ofs_frames, ofs_glcmds, ofs_end;
        } hdr = {};
        std::memcpy(&hdr.ident, "IDP2", 4);
        hdr.version = 8;
        hdr.num_xyz = 3;
        hdr.num_tris = 1;
        hdr.num_frames = 2;
        hdr.framesize = 40 + 3 * 4;
        hdr.ofs_frames = 68;
        hdr.ofs_tris = 68 + hdr.framesize;
        hdr.ofs_end = hdr.ofs_tris + 12;

        std::vector<uint8_t> buf(hdr.ofs_end, 0);
        std::memcpy(buf.data(), &hdr, 68);
        float scale[3] = { 1.0f, 1.0f, 1.0f };
        std::memcpy(buf.data() + 68, scale, 12);
        // 3 vertices at offset 68 + 40 = 108
        uint8_t v0[4] = { 10, 10, 10, 0 };
        uint8_t v1[4] = { 50, 10, 10, 0 };
        uint8_t v2[4] = { 10, 50, 10, 0 };
        std::memcpy(buf.data() + 108, v0, 4);
        std::memcpy(buf.data() + 112, v1, 4);
        std::memcpy(buf.data() + 116, v2, 4);
        uint16_t tri[6] = { 0, 1, 2, 0, 0, 0 };
        std::memcpy(buf.data() + hdr.ofs_tris, tri, 12);

        PathUtils::WriteFileBytes(md2Path, buf.data(), buf.size());
        LoadedMesh3D mMd2;
        bool ok = Model3DViewer::InspectMeshFile(md2Path, mMd2) &&
                  mMd2.rawVertexCount == 3 && mMd2.rawTriangleCount == 1 && mMd2.animFrameCount == 2;
        DeleteFileW(md2Path.c_str());
        tc.Record(ok, L"Stage3.Test2_Quake2_MD2_BinaryParser");
    }

    // Test 3.3: Quake III .md3 (IDP3 v15 multi-surface binary model), laid out as Quake III writes it. (This
    // test and the reader used to agree on offsets 4 bytes too early, so the reader passed here and failed
    // on every real MD3 file.)
    {
        std::wstring md3Path = testDir + L"\\test.md3";
        std::vector<uint8_t> buf(108 + 108 + 12 + 24, 0);
        // Main header: flags at 72, frames at 76, tags at 80, surfaces at 84, offset of the surfaces at 100
        std::memcpy(buf.data(), "IDP3", 4);
        int32_t ver = 15, nFrames = 1, nSurf = 1, ofsSurf = 108;
        std::memcpy(buf.data() + 4, &ver, 4);
        std::memcpy(buf.data() + 76, &nFrames, 4);
        std::memcpy(buf.data() + 84, &nSurf, 4);
        std::memcpy(buf.data() + 100, &ofsSurf, 4);
        // Surface header @ 108: shaders at 76, vertices at 80, triangles at 84, offset of the triangles at 88
        uint8_t* sp = buf.data() + 108;
        std::memcpy(sp, "IDP3", 4);
        int32_t sVerts = 3, sTris = 1, ofsTris = 108, ofsXyz = 120, ofsEnd = 144;
        std::memcpy(sp + 80, &sVerts, 4);
        std::memcpy(sp + 84, &sTris, 4);
        std::memcpy(sp + 88, &ofsTris, 4);
        std::memcpy(sp + 100, &ofsXyz, 4);
        std::memcpy(sp + 104, &ofsEnd, 4);
        int32_t triIdx[3] = { 0, 1, 2 };
        std::memcpy(sp + ofsTris, triIdx, 12);
        int16_t xyz[12] = { 0,0,0,0,  640,0,0,0,  0,640,0,0 };
        std::memcpy(sp + ofsXyz, xyz, 24);

        PathUtils::WriteFileBytes(md3Path, buf.data(), buf.size());
        LoadedMesh3D mMd3;
        bool ok = Model3DViewer::InspectMeshFile(md3Path, mMd3) &&
                  mMd3.rawVertexCount == 3 && mMd3.rawTriangleCount == 1;
        DeleteFileW(md3Path.c_str());
        tc.Record(ok, L"Stage3.Test3_Quake3_MD3_SurfaceParser");
    }

    // Test 3.4: Blender .blend (BLENDER-v305 64-bit DNA1 SDNA dictionary + ME/MVert/MPoly/MLoop blocks)
    {
        std::wstring blendPath = testDir + L"\\test.blend";
        std::vector<uint8_t> dna;
        auto pushBytes = [](std::vector<uint8_t>& v, const void* p, size_t n) {
            const auto* b = static_cast<const uint8_t*>(p);
            v.insert(v.end(), b, b + n);
        };
        auto pushStrZ = [&](std::vector<uint8_t>& v, const char* s) { pushBytes(v, s, std::strlen(s) + 1); };
        auto pad4 = [](std::vector<uint8_t>& v) { while ((v.size() & 3u) != 0) v.push_back(0); };
        auto pushU16 = [](std::vector<uint8_t>& v, uint16_t x) {
            v.push_back(static_cast<uint8_t>(x & 0xFFu));
            v.push_back(static_cast<uint8_t>((x >> 8) & 0xFFu));
        };
        auto pushU32 = [](std::vector<uint8_t>& v, uint32_t x) {
            for (int i = 0; i < 4; ++i) v.push_back(static_cast<uint8_t>((x >> (i * 8)) & 0xFFu));
        };
        auto pushU64 = [](std::vector<uint8_t>& v, uint64_t x) {
            for (int i = 0; i < 8; ++i) v.push_back(static_cast<uint8_t>((x >> (i * 8)) & 0xFFu));
        };

        pushBytes(dna, "SDNANAME", 8);
        const char* fNames[] = { "co[3]", "loopstart", "totloop", "v", "totvert", "totpoly", "*mvert", "*mpoly", "*mloop" };
        pushU32(dna, static_cast<uint32_t>(std::size(fNames)));
        for (const char* fn : fNames) pushStrZ(dna, fn);
        pad4(dna);

        pushBytes(dna, "TYPE", 4);
        const char* tNames[] = { "int", "float", "MVert", "MPoly", "MLoop", "Mesh" };
        const uint16_t tLens[] = { 4, 4, 12, 8, 4, 36 };
        pushU32(dna, static_cast<uint32_t>(std::size(tNames)));
        for (const char* tn : tNames) pushStrZ(dna, tn);
        pad4(dna);

        pushBytes(dna, "TLEN", 4);
        for (uint16_t tl : tLens) pushU16(dna, tl);
        pad4(dna);

        pushBytes(dna, "STRC", 4);
        pushU32(dna, 4); // 0=MVert, 1=MPoly, 2=MLoop, 3=Mesh
        pushU16(dna, 2); pushU16(dna, 1); pushU16(dna, 1); pushU16(dna, 0);
        pushU16(dna, 3); pushU16(dna, 2); pushU16(dna, 0); pushU16(dna, 1); pushU16(dna, 0); pushU16(dna, 2);
        pushU16(dna, 4); pushU16(dna, 1); pushU16(dna, 0); pushU16(dna, 3);
        pushU16(dna, 5); pushU16(dna, 6);
        pushU16(dna, 0); pushU16(dna, 4); // totvert
        pushU16(dna, 0); pushU16(dna, 5); // totpoly
        pushU16(dna, 0); pushU16(dna, 2); // totloop
        pushU16(dna, 2); pushU16(dna, 6); // *mvert
        pushU16(dna, 3); pushU16(dna, 7); // *mpoly
        pushU16(dna, 4); pushU16(dna, 8); // *mloop

        std::vector<uint8_t> buf;
        pushBytes(buf, "BLENDER-v305", 12);
        auto appendBHead64 = [&](const char code[4], uint64_t oldAddr, int32_t sdnaNr, int32_t count, const void* payload, uint32_t len) {
            pushBytes(buf, code, 4);
            pushU32(buf, len);
            pushU64(buf, oldAddr);
            pushU32(buf, static_cast<uint32_t>(sdnaNr));
            pushU32(buf, static_cast<uint32_t>(count));
            if (len > 0 && payload) pushBytes(buf, payload, len);
        };

        const uint64_t addrMVert = 0x20000ull, addrMPoly = 0x30000ull, addrMLoop = 0x40000ull;
        std::vector<uint8_t> me;
        pushU32(me, 3); pushU32(me, 1); pushU32(me, 3);
        pushU64(me, addrMVert); pushU64(me, addrMPoly); pushU64(me, addrMLoop);

        float verts[9] = { 0.0f, 0.0f, 0.0f,  2.0f, 0.0f, 0.0f,  0.0f, 2.0f, 1.0f };
        int32_t mpoly[2] = { 0, 3 };
        int32_t mloop[3] = { 0, 1, 2 };

        appendBHead64("ME\0\0", 0x10000ull, 3, 1, me.data(), static_cast<uint32_t>(me.size()));
        appendBHead64("DATA",   addrMVert,  0, 3, verts, sizeof(verts));
        appendBHead64("DATA",   addrMPoly,  1, 1, mpoly, sizeof(mpoly));
        appendBHead64("DATA",   addrMLoop,  2, 3, mloop, sizeof(mloop));
        appendBHead64("DNA1",   0x90000ull, 0, 1, dna.data(), static_cast<uint32_t>(dna.size()));
        appendBHead64("ENDB",   0,          0, 0, nullptr, 0);

        PathUtils::WriteFileBytes(blendPath, buf.data(), buf.size());
        LoadedMesh3D mBlend;
        bool ok = Model3DViewer::InspectMeshFile(blendPath, mBlend) &&
                  mBlend.rawVertexCount == 3 && mBlend.rawTriangleCount == 1;
        DeleteFileW(blendPath.c_str());
        tc.Record(ok, L"Stage3.Test4_Blender_Blend_SDNA_MeshExtractor");
    }

    // Test 3.5: Autodesk .3ds (0x4D4D chunk) & Binary glTF 2.0 (.glb)
    {
        std::wstring p3ds = testDir + L"\\test.3ds";
        std::vector<uint8_t> b3ds;
        auto pushU16 = [&](uint16_t v) { b3ds.push_back(v & 0xFF); b3ds.push_back((v >> 8) & 0xFF); };
        auto pushU32 = [&](uint32_t v) {
            b3ds.push_back(v & 0xFF); b3ds.push_back((v >> 8) & 0xFF);
            b3ds.push_back((v >> 16) & 0xFF); b3ds.push_back((v >> 24) & 0xFF);
        };
        // 0x4110 (verts: 6 + 2 + 36 = 44 bytes), 0x4120 (faces: 6 + 2 + 8 = 16 bytes)
        // 0x4100 (6 + 44 + 16 = 66 bytes), 0x4000 (6 + 2 ("A\0") + 66 = 74 bytes), 0x3D3D (6 + 74 = 80 bytes), 0x4D4D (6 + 80 = 86 bytes)
        pushU16(0x4D4D); pushU32(86);
        pushU16(0x3D3D); pushU32(80);
        pushU16(0x4000); pushU32(74); b3ds.push_back('A'); b3ds.push_back(0);
        pushU16(0x4100); pushU32(66);
        pushU16(0x4110); pushU32(44); pushU16(3);
        float v3[9] = { 0,0,0, 5,0,0, 0,5,0 };
        b3ds.insert(b3ds.end(), reinterpret_cast<uint8_t*>(v3), reinterpret_cast<uint8_t*>(v3) + 36);
        pushU16(0x4120); pushU32(16); pushU16(1);
        pushU16(0); pushU16(1); pushU16(2); pushU16(0);

        PathUtils::WriteFileBytes(p3ds, b3ds.data(), b3ds.size());
        LoadedMesh3D m3ds;
        bool ok = Model3DViewer::InspectMeshFile(p3ds, m3ds) &&
                  m3ds.rawVertexCount == 3 && m3ds.rawTriangleCount == 1;
        DeleteFileW(p3ds.c_str());
        tc.Record(ok, L"Stage3.Test5_3DS_ChunkMeshParser");
    }
}

// Stage 4: Pro Code Editor ("Notepad++ Style") — Language Detection & Multi-Language Syntax Tokenizers (5 tests)
static void RunStage4Tests(TestCounter& tc) {
    // Test 4.1: Automatic Syntax Language Detection by extension & shebang/header
    {
        bool ok = true;
        ok = ok && (NotepadViewer::DetectSyntaxLanguage(L".cpp") == SyntaxLang::Cpp);
        ok = ok && (NotepadViewer::DetectSyntaxLanguage(L".py") == SyntaxLang::Python);
        ok = ok && (NotepadViewer::DetectSyntaxLanguage(L".json") == SyntaxLang::Json);
        ok = ok && (NotepadViewer::DetectSyntaxLanguage(L".sql") == SyntaxLang::Sql);
        ok = ok && (NotepadViewer::DetectSyntaxLanguage(L"", L"#!/usr/bin/env python3") == SyntaxLang::Python);
        ok = ok && (NotepadViewer::DetectSyntaxLanguage(L"", L"<?xml version=\"1.0\"?>") == SyntaxLang::XmlHtml);
        tc.Record(ok, L"Stage4.Test1_NotepadPP_SyntaxLangDetection");
    }

    // Test 4.2: C++ Preprocessor, Keyword, Type, String, Number & Comment Tokenization
    {
        bool inBlk = false;
        std::vector<SyntaxToken> toks;
        NotepadViewer::TokenizeLine(L"#include <vector>", SyntaxLang::Cpp, inBlk, toks);
        bool ok1 = !toks.empty() && toks[0].kind == SyntaxTokenKind::Preprocessor;

        NotepadViewer::TokenizeLine(L"static uint32_t count = 0x100; // comment", SyntaxLang::Cpp, inBlk, toks);
        bool hasKw = false, hasType = false, hasNum = false, hasCmt = false;
        for (const auto& t : toks) {
            if (t.kind == SyntaxTokenKind::Keyword) hasKw = true;
            if (t.kind == SyntaxTokenKind::Type) hasType = true;
            if (t.kind == SyntaxTokenKind::Number) hasNum = true;
            if (t.kind == SyntaxTokenKind::Comment) hasCmt = true;
        }
        tc.Record(ok1 && hasKw && hasType && hasNum && hasCmt, L"Stage4.Test2_Cpp_Lexer_Tokens");
    }

    // Test 4.3: Multi-line /* ... */ Block Comment State Machine across lines
    {
        bool inBlk = false;
        std::vector<SyntaxToken> toks1, toks2;
        NotepadViewer::TokenizeLine(L"int x = 1; /* start block", SyntaxLang::Cpp, inBlk, toks1);
        bool okStart = inBlk;
        NotepadViewer::TokenizeLine(L"still in comment */ return x;", SyntaxLang::Cpp, inBlk, toks2);
        bool okEnd = !inBlk && toks2.size() >= 2 &&
                     toks2.front().kind == SyntaxTokenKind::Comment;
        tc.Record(okStart && okEnd, L"Stage4.Test3_MultilineBlockComment_StateMachine");
    }

    // Test 4.4: JSON Key vs String & Numeric Value Tokenization
    {
        bool inBlk = false;
        std::vector<SyntaxToken> toks;
        NotepadViewer::TokenizeLine(L"  \"version\": \"2.0\", \"port\": 8080", SyntaxLang::Json, inBlk, toks);
        bool hasKey = false, hasStr = false, hasNum = false;
        for (const auto& t : toks) {
            if (t.kind == SyntaxTokenKind::TagOrKey) hasKey = true;
            if (t.kind == SyntaxTokenKind::String) hasStr = true;
            if (t.kind == SyntaxTokenKind::Number) hasNum = true;
        }
        tc.Record(hasKey && hasStr && hasNum, L"Stage4.Test4_Json_KeyValue_SyntaxHighlighter");
    }

    // Test 4.5: Python, SQL, and INI/YAML Syntax Tokenization
    {
        bool inBlk = false;
        std::vector<SyntaxToken> pyToks, sqlToks, iniToks;
        NotepadViewer::TokenizeLine(L"async def fetch_data(url: str): # py", SyntaxLang::Python, inBlk, pyToks);
        NotepadViewer::TokenizeLine(L"SELECT id, name FROM users WHERE active = 1 -- sql", SyntaxLang::Sql, inBlk, sqlToks);
        NotepadViewer::TokenizeLine(L"[Database]", SyntaxLang::IniYaml, inBlk, iniToks);
        bool ok = !pyToks.empty() && pyToks.front().kind == SyntaxTokenKind::Keyword &&
                  !sqlToks.empty() && sqlToks.front().kind == SyntaxTokenKind::Keyword &&
                  !iniToks.empty() && iniToks.front().kind == SyntaxTokenKind::Preprocessor;
        tc.Record(ok, L"Stage4.Test5_Python_SQL_INI_SyntaxHighlighter");
    }
}

// ============================================================================
// STAGE 5 TESTS: Spreadsheet (.xlsx, .csv, .tsv) & Document (.docx, .rtf)
// ============================================================================
static std::vector<uint8_t> BuildMultiFileStoredZip(const std::vector<std::pair<std::string, std::string>>& entries) {
    std::vector<uint8_t> zipBytes;
    auto push16 = [&](uint16_t v) { zipBytes.push_back(v & 0xFF); zipBytes.push_back((v >> 8) & 0xFF); };
    auto push32 = [&](uint32_t v) {
        zipBytes.push_back(v & 0xFF); zipBytes.push_back((v >> 8) & 0xFF);
        zipBytes.push_back((v >> 16) & 0xFF); zipBytes.push_back((v >> 24) & 0xFF);
    };

    std::vector<uint32_t> localOffsets;
    for (const auto& kv : entries) {
        localOffsets.push_back(static_cast<uint32_t>(zipBytes.size()));
        uint16_t fnLen = static_cast<uint16_t>(kv.first.size());
        uint32_t dataLen = static_cast<uint32_t>(kv.second.size());
        push32(0x04034B50);
        push16(20); push16(0); push16(0); push16(0); push16(0);
        push32(0); push32(dataLen); push32(dataLen);
        push16(fnLen); push16(0);
        zipBytes.insert(zipBytes.end(), kv.first.begin(), kv.first.end());
        zipBytes.insert(zipBytes.end(), kv.second.begin(), kv.second.end());
    }

    uint32_t cdOffset = static_cast<uint32_t>(zipBytes.size());
    for (size_t i = 0; i < entries.size(); ++i) {
        const auto& kv = entries[i];
        uint16_t fnLen = static_cast<uint16_t>(kv.first.size());
        uint32_t dataLen = static_cast<uint32_t>(kv.second.size());
        push32(0x02014B50);
        push16(20); push16(20); push16(0); push16(0); push16(0); push16(0);
        push32(0); push32(dataLen); push32(dataLen);
        push16(fnLen); push16(0); push16(0); push16(0); push16(0);
        push32(0); push32(localOffsets[i]);
        zipBytes.insert(zipBytes.end(), kv.first.begin(), kv.first.end());
    }
    uint32_t cdSize = static_cast<uint32_t>(zipBytes.size()) - cdOffset;

    push32(0x06054B50);
    push16(0); push16(0);
    push16(static_cast<uint16_t>(entries.size()));
    push16(static_cast<uint16_t>(entries.size()));
    push32(cdSize); push32(cdOffset); push16(0);
    return zipBytes;
}

void RunStage5Tests(TestCounter& tc) {
    wchar_t tmpDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmpDir);

    // Test 5.1: RFC 4180 CSV with Quoted Commas, Escaped Quotes, and Numeric Cells
    {
        std::wstring csvPath = std::wstring(tmpDir) + L"e2_stage5_test1.csv";
        const char* csvData =
            "ID,PartName,Price,Qty\r\n"
            "1,\"Resistor, 10k\",0.05,100\r\n"
            "2,\"IC \"\"MCU\"\" STM32\",4.50,20\r\n"
            "3,Capacitor 100nF,0.02,500\r\n";
        PathUtils::WriteFileBytes(csvPath, csvData, std::strlen(csvData));

        ParsedOfficeDocument doc;
        bool ok = SpreadsheetDocViewer::InspectOfficeFile(csvPath, doc) &&
                  doc.valid && doc.isSpreadsheet && doc.sheets.size() == 1 &&
                  doc.sheets[0].rows.size() == 4 && doc.sheets[0].maxCols == 4 &&
                  doc.sheets[0].rows[0][0] == L"ID" &&
                  doc.sheets[0].rows[1][1] == L"Resistor, 10k" &&
                  doc.sheets[0].rows[2][1] == L"IC \"MCU\" STM32";
        DeleteFileW(csvPath.c_str());
        tc.Record(ok, L"Stage5.Test1_CSV_CommaAndQuotes",
            L"rows=" + std::to_wstring(doc.sheets.empty() ? 0 : doc.sheets[0].rows.size()) +
            L", cols=" + std::to_wstring(doc.sheets.empty() ? 0 : doc.sheets[0].maxCols));
    }

    // Test 5.2: European Semicolon CSV (;) and Tab-Separated TSV (\t) Auto-Detection
    {
        std::wstring csvSemiPath = std::wstring(tmpDir) + L"e2_stage5_semi.csv";
        const char* semiData = "Kod;Nazwa;Wartosc\r\nA01;Rezystor;12,50\r\nA02;Kondensator;3,75\r\n";
        PathUtils::WriteFileBytes(csvSemiPath, semiData, std::strlen(semiData));

        std::wstring tsvPath = std::wstring(tmpDir) + L"e2_stage5_tab.tsv";
        const char* tsvData = "ColA\tColB\tColC\tColD\n10\t20\t30\t40\n";
        PathUtils::WriteFileBytes(tsvPath, tsvData, std::strlen(tsvData));

        ParsedOfficeDocument docSemi, docTsv;
        bool ok1 = SpreadsheetDocViewer::InspectOfficeFile(csvSemiPath, docSemi) &&
                   docSemi.valid && docSemi.sheets.size() == 1 &&
                   docSemi.sheets[0].rows.size() == 3 && docSemi.sheets[0].maxCols == 3 &&
                   docSemi.sheets[0].rows[0][0] == L"Kod";
        bool ok2 = SpreadsheetDocViewer::InspectOfficeFile(tsvPath, docTsv) &&
                   docTsv.valid && docTsv.sheets.size() == 1 &&
                   docTsv.sheets[0].rows.size() == 2 && docTsv.sheets[0].maxCols == 4 &&
                   docTsv.sheets[0].rows[0][0] == L"ColA";
        DeleteFileW(csvSemiPath.c_str());
        DeleteFileW(tsvPath.c_str());
        tc.Record(ok1 && ok2, L"Stage5.Test2_CSV_SemicolonAndTSV_AutoDetect");
    }

    // Test 5.3: Excel .xlsx Multi-Sheet + sharedStrings.xml + Cell Coordinate Decoder
    {
        std::string wbXml =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
            "<workbook><sheets>"
            "<sheet name=\"Sales\" sheetId=\"1\" r:id=\"rId1\"/>"
            "<sheet name=\"Inventory\" sheetId=\"2\" r:id=\"rId2\"/>"
            "</sheets></workbook>";
        std::string sstXml =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
            "<sst count=\"3\" uniqueCount=\"3\">"
            "<si><t>Product</t></si>"
            "<si><t>Revenue</t></si>"
            "<si><t>Explorer2 Pro</t></si>"
            "</sst>";
        std::string sheet1Xml =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
            "<worksheet><sheetData>"
            "<row r=\"1\"><c r=\"A1\" t=\"s\"><v>0</v></c><c r=\"B1\" t=\"s\"><v>1</v></c></row>"
            "<row r=\"2\"><c r=\"A2\" t=\"s\"><v>2</v></c><c r=\"C2\"><v>1999.95</v></c></row>"
            "</sheetData></worksheet>";
        std::string sheet2Xml =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
            "<worksheet><sheetData>"
            "<row r=\"1\"><c r=\"A1\" t=\"inlineStr\"><is><t>Stock</t></is></c><c r=\"B1\"><v>42</v></c></row>"
            "</sheetData></worksheet>";

        std::vector<uint8_t> zipBytes = BuildMultiFileStoredZip({
            { "xl/workbook.xml", wbXml },
            { "xl/sharedStrings.xml", sstXml },
            { "xl/worksheets/sheet1.xml", sheet1Xml },
            { "xl/worksheets/sheet2.xml", sheet2Xml }
        });
        std::wstring xlsxPath = std::wstring(tmpDir) + L"e2_stage5_test3.xlsx";
        PathUtils::WriteFileBytes(xlsxPath, zipBytes.data(), zipBytes.size());

        ParsedOfficeDocument doc;
        bool ok = SpreadsheetDocViewer::InspectOfficeFile(xlsxPath, doc) &&
                  doc.valid && doc.isSpreadsheet && doc.sheets.size() == 2 &&
                  doc.sheets[0].name == L"Sales" &&
                  doc.sheets[0].rows.size() == 2 && doc.sheets[0].maxCols == 3 &&
                  doc.sheets[0].rows[0][0] == L"Product" &&
                  doc.sheets[0].rows[1][0] == L"Explorer2 Pro" &&
                  doc.sheets[0].rows[1][2] == L"1999.95";
        DeleteFileW(xlsxPath.c_str());
        tc.Record(ok, L"Stage5.Test3_XLSX_SharedStrings_And_MultiSheet",
            L"sheets=" + std::to_wstring(doc.sheets.size()));
    }

    // Test 5.4: Word .docx word/document.xml Headings, Paragraphs, Tables & Word Count
    {
        std::string docXml =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
            "<w:document><w:body>"
            "<w:p><w:pPr><w:pStyle w:val=\"Heading1\"/></w:pPr><w:r><w:t>Architecture Overview</w:t></w:r></w:p>"
            "<w:p><w:r><w:t>Explorer2 includes a fast native Word document reader.</w:t></w:r></w:p>"
            "<w:tbl><w:tr>"
            "<w:tc><w:p><w:r><w:t>Module</w:t></w:r></w:p></w:tc>"
            "<w:tc><w:p><w:r><w:t>Status</w:t></w:r></w:p></w:tc>"
            "</w:tr></w:tbl>"
            "</w:body></w:document>";
        std::vector<uint8_t> zipBytes = BuildMultiFileStoredZip({
            { "word/document.xml", docXml }
        });
        std::wstring docxPath = std::wstring(tmpDir) + L"e2_stage5_test4.docx";
        PathUtils::WriteFileBytes(docxPath, zipBytes.data(), zipBytes.size());

        ParsedOfficeDocument doc;
        bool ok = SpreadsheetDocViewer::InspectOfficeFile(docxPath, doc) &&
                  doc.valid && !doc.isSpreadsheet && doc.paragraphs.size() >= 2 &&
                  doc.wordCount >= 10 &&
                  doc.paragraphs[0].headingLevel == 1 &&
                  doc.paragraphs[0].text == L"Architecture Overview";
        DeleteFileW(docxPath.c_str());
        tc.Record(ok, L"Stage5.Test4_DOCX_Paragraphs_Headings_WordCount",
            L"paras=" + std::to_wstring(doc.paragraphs.size()) + L", words=" + std::to_wstring(doc.wordCount));
    }

    // Test 5.5: Rich Text Format (.rtf) Control Word & Group Stripping
    {
        std::wstring rtfPath = std::wstring(tmpDir) + L"e2_stage5_test5.rtf";
        const char* rtfData =
            "{\\rtf1\\ansi\\deff0{\\fonttbl{\\f0 Segoe UI;}}"
            "\\pard\\b Welcome to Explorer2 RTF Viewer\\b0\\par "
            "Second paragraph with \\i italic\\i0  and \\'41SCII hex escape.\\par}";
        PathUtils::WriteFileBytes(rtfPath, rtfData, std::strlen(rtfData));

        ParsedOfficeDocument doc;
        bool ok = SpreadsheetDocViewer::InspectOfficeFile(rtfPath, doc) &&
                  doc.valid && !doc.isSpreadsheet && doc.paragraphs.size() == 2 &&
                  doc.wordCount >= 10;
        DeleteFileW(rtfPath.c_str());
        tc.Record(ok, L"Stage5.Test5_RTF_ControlWordStripping",
            L"paras=" + std::to_wstring(doc.paragraphs.size()) + L", words=" + std::to_wstring(doc.wordCount));
    }
}

// ============================================================================
// STAGE 6 TESTS: Advanced Raster Image Formats (.tga, .psd, .xcf, .hdr, .ppm, .pcx, .qoi)
// ============================================================================
void RunStage6Tests(TestCounter& tc) {
    // Test 6.1: Truevision TGA Uncompressed 24-bit & RLE 32-bit Decoder
    {
        // 2x2 RLE 32-bit top-to-bottom TGA: run of 4 pixels with BGRA = (10, 20, 200, 255)
        std::vector<uint8_t> tga(18, 0);
        tga[2]  = 10; // RLE True-Color
        tga[12] = 2;  // width = 2
        tga[14] = 2;  // height = 2
        tga[16] = 32; // 32 bpp
        tga[17] = 0x20; // top-to-bottom
        tga.push_back(0x83); // RLE packet: 4 pixels
        tga.push_back(10);   // B
        tga.push_back(20);   // G
        tga.push_back(200);  // R
        tga.push_back(255);  // A

        ExtendedImageInfo info;
        bool ok = ImageFormatLoader::DecodeImageMemory(tga.data(), tga.size(), L".tga", 0, info) &&
                  info.valid && info.width == 2 && info.height == 2 &&
                  info.bgraPixels.size() == 16 &&
                  info.bgraPixels[0] == 10 && info.bgraPixels[1] == 20 && info.bgraPixels[2] == 200 && info.bgraPixels[3] == 255;
        tc.Record(ok, L"Stage6.Test1_TGA_Uncompressed_And_RLE");
    }

    // Test 6.2: Adobe Photoshop PSD (8BPS) Layer Metadata + PackBits RLE Planar Composite
    {
        std::vector<uint8_t> psd;
        auto push16BE = [&](uint16_t v) { psd.push_back((v >> 8) & 0xFF); psd.push_back(v & 0xFF); };
        auto push32BE = [&](uint32_t v) {
            psd.push_back((v >> 24) & 0xFF); psd.push_back((v >> 16) & 0xFF);
            psd.push_back((v >> 8) & 0xFF);  psd.push_back(v & 0xFF);
        };
        // Header (26 bytes): "8BPS", ver=1, 6 zero bytes, channels=3, height=2, width=2, depth=8, mode=3 (RGB)
        psd.insert(psd.end(), { '8', 'B', 'P', 'S' });
        push16BE(1);
        for (int i = 0; i < 6; ++i) psd.push_back(0);
        push16BE(3);
        push32BE(2);
        push32BE(2);
        push16BE(8);
        push16BE(3);
        // Color Mode Data (0) & Image Resources (0)
        push32BE(0);
        push32BE(0);
        // Layer and Mask Info (with 1 layer named "HeroLayer")
        std::vector<uint8_t> lrec;
        auto l16 = [&](uint16_t v) { lrec.push_back((v >> 8) & 0xFF); lrec.push_back(v & 0xFF); };
        auto l32 = [&](uint32_t v) {
            lrec.push_back((v >> 24) & 0xFF); lrec.push_back((v >> 16) & 0xFF);
            lrec.push_back((v >> 8) & 0xFF);  lrec.push_back(v & 0xFF);
        };
        l16(1); // 1 layer
        l32(0); l32(0); l32(2); l32(2); // top, left, bottom, right
        l16(1); // 1 channel in layer record
        l16(0); l32(2); // channel id=0, len=2
        lrec.insert(lrec.end(), { '8', 'B', 'I', 'M', 'n', 'o', 'r', 'm', 255, 0, 0, 0 });
        // extraData: maskLen(4)=0, blendLen(4)=0, Pascal string "\x09HeroLayer" + 2 pad
        l32(20);
        l32(0); l32(0);
        lrec.push_back(9);
        const char* ln = "HeroLayer";
        lrec.insert(lrec.end(), ln, ln + 9);
        lrec.push_back(0); lrec.push_back(0);

        push32BE(static_cast<uint32_t>(lrec.size() + 4));
        push32BE(static_cast<uint32_t>(lrec.size()));
        psd.insert(psd.end(), lrec.begin(), lrec.end());

        // Composite Image Data: compression = 1 (PackBits RLE), 3 channels * 2 rows = 6 scanlines
        // Each scanline is a 2-byte PackBits run: [-1 (0xFF), value] = 2 pixels of value
        push16BE(1);
        for (int i = 0; i < 6; ++i) push16BE(2);
        // R rows (220), G rows (110), B rows (55)
        psd.insert(psd.end(), { 0xFF, 220, 0xFF, 220, 0xFF, 110, 0xFF, 110, 0xFF, 55, 0xFF, 55 });

        ExtendedImageInfo info;
        bool ok = ImageFormatLoader::DecodeImageMemory(psd.data(), psd.size(), L".psd", 0, info) &&
                  info.valid && info.width == 2 && info.height == 2 &&
                  info.layerNames.size() == 1 && info.layerNames[0] == L"HeroLayer" &&
                  info.bgraPixels[0] == 55 && info.bgraPixels[1] == 110 && info.bgraPixels[2] == 220;
        tc.Record(ok, L"Stage6.Test2_PSD_Layers_And_PackBits_Composite",
            info.layerNames.empty() ? L"" : info.layerNames[0]);
    }

    // Test 6.3: GIMP XCF v003 Canvas + Layer Hierarchy + 64x64 RLE Tile Compositor
    {
        std::vector<uint8_t> xcf;
        auto push32BE = [&](uint32_t v) {
            xcf.push_back((v >> 24) & 0xFF); xcf.push_back((v >> 16) & 0xFF);
            xcf.push_back((v >> 8) & 0xFF);  xcf.push_back(v & 0xFF);
        };
        const char* sig = "gimp xcf v003";
        xcf.insert(xcf.end(), sig, sig + 14); // 14 bytes including null
        push32BE(2); // canvasW = 2
        push32BE(2); // canvasH = 2
        push32BE(0); // baseType = RGB
        // Image properties: PROP_END (0, 0)
        push32BE(0); push32BE(0);
        // Layer pointer table: 1 layer at offset 46, followed by 0 terminator
        uint32_t layerOff = static_cast<uint32_t>(xcf.size() + 8);
        push32BE(layerOff);
        push32BE(0);

        // Layer structure @ layerOff: w=2, h=2, type=0 (RGB), name="Base\0", PROP_END, hierOff
        push32BE(2); push32BE(2); push32BE(0);
        push32BE(5); xcf.insert(xcf.end(), { 'B', 'a', 's', 'e', 0 });
        push32BE(0); push32BE(0); // PROP_END
        uint32_t hierOff = static_cast<uint32_t>(xcf.size() + 8);
        push32BE(hierOff);
        push32BE(0); // mask_offset = 0

        // Hierarchy @ hierOff: w=2, h=2, bpp=3, levelOff, 0
        push32BE(2); push32BE(2); push32BE(3);
        uint32_t levelOff = static_cast<uint32_t>(xcf.size() + 8);
        push32BE(levelOff);
        push32BE(0);

        // Level @ levelOff: w=2, h=2, tile0Off, 0
        push32BE(2); push32BE(2);
        uint32_t tileOff = static_cast<uint32_t>(xcf.size() + 8);
        push32BE(tileOff);
        push32BE(0);

        // RLE Tile @ tileOff for 4 pixels * 3 channels: each channel is [run of 4 (n=3), value]
        xcf.insert(xcf.end(), { 3, 240, 3, 128, 3, 64 });

        ExtendedImageInfo info;
        bool ok = ImageFormatLoader::DecodeImageMemory(xcf.data(), xcf.size(), L".xcf", 0, info) &&
                  info.valid && info.width == 2 && info.height == 2 &&
                  info.layerNames.size() == 1 && info.layerNames[0] == L"Base" &&
                  info.bgraPixels[0] == 64 && info.bgraPixels[1] == 128 && info.bgraPixels[2] == 240;
        tc.Record(ok, L"Stage6.Test3_GIMP_XCF_Canvas_Layer_TileRLE");
    }

    // Test 6.4: Radiance HDR (RGBE Tone-Mapped) & Netpbm PPM (P3 ASCII & P6 Binary)
    {
        std::string hdr = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 2\n";
        hdr.push_back(static_cast<char>(200));
        hdr.push_back(static_cast<char>(100));
        hdr.push_back(static_cast<char>(50));
        hdr.push_back(static_cast<char>(129));
        hdr.push_back(static_cast<char>(100));
        hdr.push_back(static_cast<char>(200));
        hdr.push_back(static_cast<char>(50));
        hdr.push_back(static_cast<char>(128));

        ExtendedImageInfo hdrInfo;
        bool okHdr = ImageFormatLoader::DecodeImageMemory(
            reinterpret_cast<const uint8_t*>(hdr.data()), hdr.size(), L".hdr", 0, hdrInfo) &&
            hdrInfo.valid && hdrInfo.width == 2 && hdrInfo.height == 1 && hdrInfo.bgraPixels[2] > hdrInfo.bgraPixels[0];

        const char* ppm = "P3\n# comment\n2 1\n255\n255 0 128  0 255 64\n";
        ExtendedImageInfo ppmInfo;
        bool okPpm = ImageFormatLoader::DecodeImageMemory(
            reinterpret_cast<const uint8_t*>(ppm), std::strlen(ppm), L".ppm", 0, ppmInfo) &&
            ppmInfo.valid && ppmInfo.width == 2 && ppmInfo.height == 1 &&
            ppmInfo.bgraPixels[0] == 128 && ppmInfo.bgraPixels[1] == 0 && ppmInfo.bgraPixels[2] == 255;

        tc.Record(okHdr && okPpm, L"Stage6.Test4_Radiance_HDR_And_Netpbm_PPM");
    }

    // Test 6.5: ZSoft PCX (RLE + 256-Color VGA Palette) & Quite OK Image (.qoi)
    {
        std::vector<uint8_t> qoi = {
            'q', 'o', 'i', 'f',
            0, 0, 0, 2, // width = 2
            0, 0, 0, 1, // height = 1
            4, 0,       // channels = 4, sRGB
            0xFE, 30, 144, 255, // QOI_OP_RGB(30, 144, 255)
            0xC0,               // QOI_OP_RUN(1 more pixel)
            0, 0, 0, 0, 0, 0, 0, 1
        };
        ExtendedImageInfo qoiInfo;
        bool okQoi = ImageFormatLoader::DecodeImageMemory(qoi.data(), qoi.size(), L".qoi", 0, qoiInfo) &&
                     qoiInfo.valid && qoiInfo.width == 2 && qoiInfo.height == 1 &&
                     qoiInfo.bgraPixels[0] == 255 && qoiInfo.bgraPixels[1] == 144 && qoiInfo.bgraPixels[2] == 30 &&
                     qoiInfo.bgraPixels[4] == 255 && qoiInfo.bgraPixels[5] == 144 && qoiInfo.bgraPixels[6] == 30;

        // Minimal 2x1 8-bit 1-plane PCX with 256-color palette at end
        std::vector<uint8_t> pcx(128, 0);
        pcx[0] = 0x0A; pcx[1] = 5; pcx[2] = 1; pcx[3] = 8; // 8-bit RLE
        pcx[8] = 1; pcx[10] = 0; // xmax=1, ymax=0 -> 2x1
        pcx[65] = 1; pcx[66] = 2; // 1 plane, bytesPerLine=2
        pcx.push_back(0xC2); pcx.push_back(1); // RLE: 2 pixels of palette index 1
        pcx.push_back(0x0C); // VGA palette marker
        for (int i = 0; i < 256; ++i) {
            pcx.push_back(static_cast<uint8_t>(i == 1 ? 99 : 0));  // R
            pcx.push_back(static_cast<uint8_t>(i == 1 ? 188 : 0)); // G
            pcx.push_back(static_cast<uint8_t>(i == 1 ? 77 : 0));  // B
        }
        ExtendedImageInfo pcxInfo;
        bool okPcx = ImageFormatLoader::DecodeImageMemory(pcx.data(), pcx.size(), L".pcx", 0, pcxInfo) &&
                     pcxInfo.valid && pcxInfo.width == 2 && pcxInfo.height == 1 &&
                     pcxInfo.bgraPixels[0] == 77 && pcxInfo.bgraPixels[1] == 188 && pcxInfo.bgraPixels[2] == 99;

        tc.Record(okQoi && okPcx, L"Stage6.Test5_ZSoft_PCX_And_QOI_Decoder");
    }
}

// ============================================================================
// STAGE 7 TESTS: Archive Viewer & Virtual Sub-Explorer (.zip, .rar, .7z, .tar, .gz)
// ============================================================================
void RunStage7Tests(TestCounter& tc) {
    wchar_t tmpDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmpDir);

    // Test 7.1: ZIP Hierarchical Sub-Explorer + Virtual Folder Enumeration in FileEngine
    {
        std::vector<uint8_t> zipBytes = BuildMultiFileStoredZip({
            { "src/core/engine.cpp", "int main() { return 0; }" },
            { "src/main.cpp", "// entry point" },
            { "README.md", "# Explorer2 Archive Test" }
        });
        std::wstring zipPath = std::wstring(tmpDir) + L"e2_stage7_test1.zip";
        PathUtils::WriteFileBytes(zipPath, zipBytes.data(), zipBytes.size());

        std::wstring arcOut, innerOut;
        bool okSplit = ArchiveExplorer::SplitVirtualArchivePath(zipPath + L"\\src\\core", arcOut, innerOut) &&
                       arcOut == zipPath && innerOut == L"src/core";

        std::vector<ArchiveItemEntry> rootItems, srcItems;
        bool okRoot = ArchiveExplorer::EnumerateArchiveFolder(zipPath, L"", rootItems) &&
                      rootItems.size() == 2 && rootItems[0].isDirectory && rootItems[0].name == L"src" &&
                      !rootItems[1].isDirectory && rootItems[1].name == L"README.md";
        bool okSub = ArchiveExplorer::EnumerateArchiveFolder(zipPath, L"src", srcItems) &&
                     srcItems.size() == 2 && srcItems[0].isDirectory && srcItems[0].name == L"core" &&
                     !srcItems[1].isDirectory && srcItems[1].name == L"main.cpp";

        FileEngine fe;
        std::vector<FileEntry> feItems = fe.EnumerateDirectory(zipPath + L"\\src", true, true, Lang::PL);
        bool okFe = (feItems.size() == 2 && feItems[0].isDirectory && feItems[0].name == L"core" &&
                     !feItems[1].isDirectory && feItems[1].name == L"main.cpp");

        DeleteFileW(zipPath.c_str());
        tc.Record(okSplit && okRoot && okSub && okFe, L"Stage7.Test1_ZIP_SubExplorer_And_VirtualPath");
    }

    // Test 7.2: RAR 4.x Binary Block Header Parser & Store Extraction
    {
        std::vector<uint8_t> rar4 = { 'R', 'a', 'r', '!', 0x1A, 0x07, 0x00 };
        auto push16 = [&](uint16_t v) { rar4.push_back(v & 0xFF); rar4.push_back((v >> 8) & 0xFF); };
        auto push32 = [&](uint32_t v) {
            rar4.push_back(v & 0xFF); rar4.push_back((v >> 8) & 0xFF);
            rar4.push_back((v >> 16) & 0xFF); rar4.push_back((v >> 24) & 0xFF);
        };
        const char* fn = "docs/manual.txt";
        const char* payload = "RAR4_PAYLOAD_OK";
        uint16_t fnLen = static_cast<uint16_t>(std::strlen(fn));
        uint32_t dataLen = static_cast<uint32_t>(std::strlen(payload));
        uint16_t headSize = static_cast<uint16_t>(32 + fnLen);

        push16(0);        // HEAD_CRC
        rar4.push_back(0x74); // HEAD_TYPE = File Header
        push16(0x8000);   // HEAD_FLAGS
        push16(headSize); // HEAD_SIZE
        push32(dataLen);  // PACK_SIZE
        push32(dataLen);  // UNP_SIZE
        rar4.push_back(2);// HOST_OS (Win32)
        push32(Checksum::Crc32(reinterpret_cast<const uint8_t*>(payload), dataLen)); // FILE_CRC
        push32(0);        // FTIME
        rar4.push_back(29);// UNP_VER
        rar4.push_back(0x30); // METHOD = Store
        push16(fnLen);    // NAME_SIZE
        push32(0x20);     // ATTR
        rar4.insert(rar4.end(), fn, fn + fnLen);
        rar4.insert(rar4.end(), payload, payload + dataLen);

        std::wstring rar4Path = std::wstring(tmpDir) + L"e2_stage7_test2.rar";
        PathUtils::WriteFileBytes(rar4Path, rar4.data(), rar4.size());

        ArchiveSummaryInfo sum;
        std::vector<uint8_t> extracted;
        bool ok = ArchiveExplorer::InspectArchiveFile(rar4Path, sum) &&
                  sum.valid && sum.formatName == L"RAR4" && sum.entries.size() == 1 &&
                  sum.entries[0].pathInArchive == L"docs/manual.txt" &&
                  ArchiveExplorer::ExtractSingleEntryToMemory(rar4Path, L"docs/manual.txt", extracted) &&
                  extracted.size() == dataLen && std::memcmp(extracted.data(), payload, dataLen) == 0;
        DeleteFileW(rar4Path.c_str());
        tc.Record(ok, L"Stage7.Test2_RAR4_HeaderParser_And_StoreExtraction");
    }

    // Test 7.3: RAR 5.0 Vint Header Parser & Store Extraction
    {
        std::vector<uint8_t> rar5 = { 'R', 'a', 'r', '!', 0x1A, 0x07, 0x01, 0x00 };
        const char* fn = "config/settings.ini";
        const char* payload = "RAR5_VINT_OK";
        uint8_t fnLen = static_cast<uint8_t>(std::strlen(fn));
        uint8_t dataLen = static_cast<uint8_t>(std::strlen(payload));

        // Build RAR5 File Header body (vint fields):
        // HeaderType=2, HeaderFlags=0x02 (has DataSize), DataSize=dataLen,
        // FileFlags=0, UnpackedSize=dataLen, Attributes=0x20, CompInfo=0 (Store), HostOS=0, NameLen=fnLen, Name
        std::vector<uint8_t> hdrBody = {
            2, 0x02, dataLen,
            0, dataLen, 0x20, 0, 0, fnLen
        };
        hdrBody.insert(hdrBody.end(), fn, fn + fnLen);

        // CRC32 (4 bytes) + HeaderSize (1-byte vint) + hdrBody + payload
        rar5.insert(rar5.end(), { 0, 0, 0, 0 });
        rar5.push_back(static_cast<uint8_t>(hdrBody.size()));
        rar5.insert(rar5.end(), hdrBody.begin(), hdrBody.end());
        rar5.insert(rar5.end(), payload, payload + dataLen);

        std::wstring rar5Path = std::wstring(tmpDir) + L"e2_stage7_test3.rar";
        PathUtils::WriteFileBytes(rar5Path, rar5.data(), rar5.size());

        ArchiveSummaryInfo sum;
        std::vector<uint8_t> extracted;
        bool ok = ArchiveExplorer::InspectArchiveFile(rar5Path, sum) &&
                  sum.valid && sum.formatName == L"RAR5" && sum.entries.size() == 1 &&
                  sum.entries[0].pathInArchive == L"config/settings.ini" &&
                  ArchiveExplorer::ExtractSingleEntryToMemory(rar5Path, L"config/settings.ini", extracted) &&
                  extracted.size() == dataLen && std::memcmp(extracted.data(), payload, dataLen) == 0;
        DeleteFileW(rar5Path.c_str());
        tc.Record(ok, L"Stage7.Test3_RAR5_VintHeaderParser_And_StoreExtraction");
    }

    // Test 7.4: 7-Zip Signature & NextHeader UTF-16LE Table of Contents Parser
    {
        std::vector<uint8_t> sz = {
            '7', 'z', 0xBC, 0xAF, 0x27, 0x1C, // 6-byte signature
            0, 4                              // version 0.4
        };
        const char* rawPayload = "7ZIP_DATA_STREAM"; // 16 bytes @ offset 32
        // Build spec-valid NextHeader with kHeader(0x01) + kMainStreamsInfo(0x04, Copy coder, 16B) + kFilesInfo(0x05, numFiles=1, kName)
        const wchar_t* wname = L"bin/tool.exe";
        size_t wlen = wcslen(wname);
        std::vector<uint8_t> nextHdr = {
            0x01,                               // kHeader
            0x04,                               // kMainStreamsInfo
            0x06, 0x00, 0x01, 0x09, 0x10, 0x00, // kPackInfo: packPos=0, numPack=1, kSize=16, kEnd
            0x07, 0x0B, 0x01, 0x00, 0x01, 0x01, 0x00, 0x0C, 0x10, 0x00, // kUnPackInfo: 1 folder, Copy(0x00), unpackSize=16, kEnd
            0x00,                               // kEnd (MainStreamsInfo)
            0x05, 0x01, 0x11                    // kFilesInfo: numFiles=1, kName
        };
        uint8_t propSize = static_cast<uint8_t>(1 + (wlen + 1) * 2);
        nextHdr.push_back(propSize);
        nextHdr.push_back(0); // external = 0
        for (size_t i = 0; i <= wlen; ++i) {
            uint16_t ch = static_cast<uint16_t>(wname[i]);
            nextHdr.push_back(ch & 0xFF);
            nextHdr.push_back((ch >> 8) & 0xFF);
        }
        nextHdr.push_back(0x00); // kEnd (FilesInfo)
        nextHdr.push_back(0x00); // kEnd (Header)

        uint8_t startHdr[20] = {};
        TestBytes::PutU64LE(startHdr + 0, 16ULL); // NextHeaderOffset = 16 (after 16-byte payload)
        TestBytes::PutU64LE(startHdr + 8, nextHdr.size());
        TestBytes::PutU32LE(startHdr + 16, Checksum::Crc32(nextHdr.data(), nextHdr.size()));
        TestBytes::AppendU32LE(sz, Checksum::Crc32(startHdr, 20)); // StartHeaderCRC
        sz.insert(sz.end(), startHdr, startHdr + 20);
        sz.insert(sz.end(), rawPayload, rawPayload + 16);
        sz.insert(sz.end(), nextHdr.begin(), nextHdr.end());

        std::wstring szPath = std::wstring(tmpDir) + L"e2_stage7_test4.7z";
        PathUtils::WriteFileBytes(szPath, sz.data(), sz.size());

        ArchiveSummaryInfo sum;
        std::vector<uint8_t> extracted;
        bool ok = ArchiveExplorer::InspectArchiveFile(szPath, sum) &&
                  sum.valid && sum.formatName == L"7-Zip" && sum.entries.size() == 1 &&
                  sum.entries[0].pathInArchive == L"bin/tool.exe" &&
                  ArchiveExplorer::ExtractSingleEntryToMemory(szPath, L"bin/tool.exe", extracted) &&
                  extracted.size() == 16 && std::memcmp(extracted.data(), rawPayload, 16) == 0;
        DeleteFileW(szPath.c_str());
        tc.Record(ok, L"Stage7.Test4_7Zip_SignatureAndUTF16Header");
    }

    // Test 7.5: POSIX TAR & GZIP (.tar, .gz) Inspection and Full Folder Extraction
    {
        // Build a valid 1024-byte POSIX TAR archive (512-byte header + 512-byte data block)
        std::vector<uint8_t> tar(1536, 0);
        const char* tname = "sub/hello.txt";
        const char* tdata = "TAR_EXTRACT_SUCCESS";
        std::memcpy(tar.data(), tname, std::strlen(tname));
        std::memcpy(tar.data() + 124, "00000000023", 11); // octal 23 = 19 bytes ("TAR_EXTRACT_SUCCESS")
        tar[156] = '0'; // regular file
        std::memcpy(tar.data() + 257, "ustar", 5);
        std::memcpy(tar.data() + 512, tdata, 19);

        std::wstring tarPath = std::wstring(tmpDir) + L"e2_stage7_test5.tar";
        PathUtils::WriteFileBytes(tarPath, tar.data(), tar.size());

        std::wstring extractDir = std::wstring(tmpDir) + L"e2_stage7_extracted";
        bool okExtract = ArchiveExplorer::ExtractEntireArchiveToFolder(tarPath, extractDir);
        std::vector<uint8_t> readBack;
        bool okRead = PathUtils::ReadFileBytes(extractDir + L"\\sub\\hello.txt", 1024, readBack) &&
                      readBack.size() == 19 && std::memcmp(readBack.data(), tdata, 19) == 0;

        DeleteFileW((extractDir + L"\\sub\\hello.txt").c_str());
        RemoveDirectoryW((extractDir + L"\\sub").c_str());
        RemoveDirectoryW(extractDir.c_str());
        DeleteFileW(tarPath.c_str());
        tc.Record(okExtract && okRead, L"Stage7.Test5_POSIX_TAR_And_FullExtraction");
    }
}

// ============================================================================
// STAGE 8 TESTS: LAN Ping Tool Auto-Refresh & Rolling RTT Telemetry
// ============================================================================
void RunStage8Tests(TestCounter& tc) {
    // Test 8.1: Rolling RTT Min / Max / Avg & 16-Sample Sliding Window
    {
        LanHost h;
        h.ip = L"192.168.1.10";
        LanScanner::UpdateRollingPingStats(h, 10);
        LanScanner::UpdateRollingPingStats(h, 20);
        LanScanner::UpdateRollingPingStats(h, 30);
        bool ok1 = (h.pingSent == 3 && h.pingLost == 0 && h.rttMs == 30 &&
                    h.minRttMs == 10 && h.maxRttMs == 30 && h.avgRttMs == 20 &&
                    h.recentRtts.size() == 3);
        for (int i = 0; i < 20; ++i) {
            LanScanner::UpdateRollingPingStats(h, 40);
        }
        bool ok2 = (h.recentRtts.size() == 16 && h.avgRttMs == 40 && h.minRttMs == 10 && h.maxRttMs == 40);
        tc.Record(ok1 && ok2, L"Stage8.Test1_RollingPingRttStats_MinMaxAvg",
            L"min=" + std::to_wstring(h.minRttMs) + L", avg=" + std::to_wstring(h.avgRttMs) + L", max=" + std::to_wstring(h.maxRttMs));
    }

    // Test 8.2: Packet Loss Tracking & Timeout Recovery
    {
        LanHost h;
        h.ip = L"192.168.1.50";
        LanScanner::UpdateRollingPingStats(h, 12);
        LanScanner::UpdateRollingPingStats(h, -1); // timeout
        bool okLoss = (h.pingSent == 2 && h.pingLost == 1 && h.rttMs == -1 && h.minRttMs == 12 && h.avgRttMs == 12);
        LanScanner::UpdateRollingPingStats(h, 16); // recovery
        bool okRec = (h.pingSent == 3 && h.pingLost == 1 && h.rttMs == 16 && h.minRttMs == 12 && h.maxRttMs == 16 && h.avgRttMs == 14);
        tc.Record(okLoss && okRec, L"Stage8.Test2_PacketLossTracking_And_Recovery",
            L"sent=" + std::to_wstring(h.pingSent) + L", lost=" + std::to_wstring(h.pingLost));
    }

    // Test 8.3: Ping Auto-Refresh Interval Cycling (1s -> 2s -> 5s -> 10s -> 1s) & Clamping
    {
        LanScanner lan;
        lan.SetPingAutoRefreshInterval(1000);
        int i1 = lan.CyclePingAutoRefreshInterval(); // 2000
        int i2 = lan.CyclePingAutoRefreshInterval(); // 5000
        int i3 = lan.CyclePingAutoRefreshInterval(); // 10000
        int i4 = lan.CyclePingAutoRefreshInterval(); // 1000
        lan.SetPingAutoRefreshInterval(100); // clamped to 500
        int clampedLow = lan.GetPingAutoRefreshIntervalMs();
        bool ok = (i1 == 2000 && i2 == 5000 && i3 == 10000 && i4 == 1000 && clampedLow == 500);
        tc.Record(ok, L"Stage8.Test3_PingIntervalCycling_And_Clamping");
    }

    // Test 8.4: Localhost (127.0.0.1) Live ICMP Ping & All-Hosts Sweep
    {
        LanScanner lan;
        int rtt1 = lan.PingSingleHost(L"127.0.0.1");
        lan.PingAllHostsOnce();
        auto hosts = lan.SnapshotHosts();
        bool ok = (rtt1 >= 0 && rtt1 < 200 && hosts.size() == 1 &&
                   hosts[0].ip == L"127.0.0.1" && hosts[0].pingSent == 2 &&
                   hosts[0].viaPing && hosts[0].minRttMs >= 0);
        tc.Record(ok, L"Stage8.Test4_LocalhostIcmpPing_SingleAndSweep",
            L"rtt=" + std::to_wstring(rtt1) + L"ms, sent=" + std::to_wstring(hosts.empty() ? 0 : hosts[0].pingSent));
    }

    // Test 8.5: Non-Blocking Auto-Refresh Thread Start / Toggle / Stop Lifecycle
    {
        LanScanner lan;
        lan.PingSingleHost(L"127.0.0.1");
        lan.StartPingAutoRefresh(500);
        bool wasOn = lan.IsPingAutoRefreshEnabled();
        lan.TogglePingAutoRefresh();
        bool afterToggleOff = !lan.IsPingAutoRefreshEnabled();
        lan.TogglePingAutoRefresh();
        bool afterToggleOn = lan.IsPingAutoRefreshEnabled();
        lan.StopPingAutoRefresh();
        bool afterStop = !lan.IsPingAutoRefreshEnabled();
        tc.Record(wasOn && afterToggleOff && afterToggleOn && afterStop, L"Stage8.Test5_AutoRefreshThread_Lifecycle");
    }

#ifdef _WIN32
    // Test 8.6: a whole host scan that never leaves this computer: a made-up adapter 127.0.0.1/29, whose addresses
    // 127.0.0.1 - 127.0.0.6 all belong to the loopback interface. The scan has to end by itself within its time
    // budget (25 s, now with 32 pings and 8 name lookups at a time at most), count all six addresses and find this PC.
    // Windows only for now: it has not run on a real Linux machine yet (the Cygwin build of the Linux code used for
    // checks on the development machine dies in this stage even without it), and a crash would end the whole run.
    {
        LanScanner lan;
        LanAdapterInfo a;
        a.name = L"loopback (self-test)";
        a.ip = L"127.0.0.1";
        a.mask = L"255.255.255.248";
        a.prefix = 29;
        const ULONGLONG t0 = GetTickCount64();
        lan.StartScan(a);
        while (lan.IsScanning() && GetTickCount64() - t0 < 40000) Sleep(20);
        const ULONGLONG tookMs = GetTickCount64() - t0;
        int done = 0, total = 0;
        lan.GetScanProgress(done, total);
        const std::vector<LanHost> hosts = lan.SnapshotHosts();
        bool selfFound = false;
        for (const LanHost& h : hosts) {
            if (h.ip == L"127.0.0.1" && h.isSelf) selfFound = true;
        }
        const bool ended = !lan.IsScanning();
        tc.Record(ended && total == 6 && done == total && selfFound,
                  L"Stage8.Test6_WholeScan_LoopbackSubnet_EndsAndFindsThisPc",
                  L"ended=" + std::to_wstring(ended ? 1 : 0) + L", " + std::to_wstring(done) + L"/" + std::to_wstring(total) +
                      L" addresses, hosts=" + std::to_wstring(hosts.size()) + L", self=" + std::to_wstring(selfFound ? 1 : 0) +
                      L", " + std::to_wstring(tookMs) + L" ms");
    }
#endif
}

// ============================================================================
// STAGE 9 TESTS: Backups Tab, Rclone Command Builder, Filters & Incremental Sync
// ============================================================================
void RunStage9Tests(TestCounter& tc) {
    wchar_t tmpDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmpDir);

    // Test 9.1: BackupJob CRUD & UTF-16LE INI Persistence Round-Trip
    {
        std::wstring iniPath = std::wstring(tmpDir) + L"e2_stage9_backups_test.ini";
        DeleteFileW(iniPath.c_str());

        BackupManager bm1;
        bm1.LoadJobs(iniPath); // seeds 2 default sample jobs when INI doesn't exist
        BackupJob custom;
        custom.name = L"Kopia Projektu C++ (Zażółć)";
        custom.sourcePath = L"W:\\GIT\\Explorer2\\src";
        custom.targetPath = L"gdrive:Explorer2/Backups";
        custom.scheduleMinutes = 15;
        custom.whenTargetAvailable = true;
        custom.useRclone = true;
        custom.includeFilter = L"*.cpp;*.h";
        custom.excludeFilter = L"*.tmp;build/*";
        custom.enabled = true;
        int newId = bm1.AddJob(custom);
        bm1.SaveJobs(iniPath);

        BackupManager bm2;
        bm2.LoadJobs(iniPath);
        BackupJob loaded;
        bool ok = bm2.GetJobById(newId, loaded) &&
                  loaded.name == custom.name &&
                  loaded.sourcePath == custom.sourcePath &&
                  loaded.targetPath == custom.targetPath &&
                  loaded.scheduleMinutes == 15 &&
                  loaded.whenTargetAvailable &&
                  loaded.useRclone &&
                  loaded.includeFilter == L"*.cpp;*.h" &&
                  loaded.excludeFilter == L"*.tmp;build/*";
        DeleteFileW(iniPath.c_str());
        tc.Record(ok, L"Stage9.Test1_BackupJob_INIPersistence_And_CRUD");
    }

    // Test 9.2: Wildcard Include / Exclude Filter Engine
    {
        std::wstring inc = L"*.cpp;*.h;*.md";
        std::wstring exc = L"*.tmp;*.bak;.git/*;node_modules/*";
        bool m1 = BackupManager::MatchesFilterRules(L"src/main.cpp", inc, exc);
        bool m2 = BackupManager::MatchesFilterRules(L"README.md", inc, exc);
        bool m3 = !BackupManager::MatchesFilterRules(L"src/main.cpp.tmp", inc, exc);
        bool m4 = !BackupManager::MatchesFilterRules(L"web/node_modules/pkg/index.cpp", inc, exc);
        bool m5 = !BackupManager::MatchesFilterRules(L"assets/logo.png", inc, exc);
        tc.Record(m1 && m2 && m3 && m4 && m5, L"Stage9.Test2_IncludeExclude_WildcardFilterEngine");
    }

    // Test 9.3: "When Target Available" Rising-Edge Detector, Periodic Schedule & Rclone CLI Builder
    {
        BackupJob job;
        job.name = L"USB Drive Backup";
        job.sourcePath = L"C:\\Work";
        job.targetPath = L"E:\\Backup";
        job.scheduleMinutes = 60; // 3600s
        job.whenTargetAvailable = true;
        job.enabled = true;
        job.includeFilter = L"*.docx";
        job.excludeFilter = L"*.tmp";
        job.targetWasOnline = false;
        job.lastRunEpochSec = 10000;

        // 1. Target transitions offline -> online at t=10500 (before 3600s schedule): must trigger immediately!
        std::wstring reason1;
        bool trigConnect = BackupManager::ShouldAutoRunJob(job, 10500, true, &reason1);
        job.lastRunEpochSec = 10500;

        // 2. Target stays online at t=11000 (only 500s elapsed): must NOT trigger yet
        bool trigEarly = BackupManager::ShouldAutoRunJob(job, 11000, true, nullptr);

        // 3. Target stays online at t=14200 (3700s elapsed >= 3600s): must trigger by schedule!
        std::wstring reason3;
        bool trigSched = BackupManager::ShouldAutoRunJob(job, 14200, true, &reason3);

        std::wstring rcloneCmd = BackupManager::BuildRcloneCommandLine(job, true);
        bool okCmd = (rcloneCmd.find(L"--dry-run") != std::wstring::npos &&
                      rcloneCmd.find(L"--exclude \"*.tmp\"") != std::wstring::npos &&
                      rcloneCmd.find(L"--include \"*.docx\"") != std::wstring::npos);

        tc.Record(trigConnect && !trigEarly && trigSched && okCmd,
            L"Stage9.Test3_WhenTargetAvailable_And_PeriodicSchedule_StateMachine");
    }

    // Test 9.4 & 9.5: Dry-Run Simulation & Native Incremental Sync Execution
    {
        std::wstring srcDir = std::wstring(tmpDir) + L"e2_stage9_src";
        std::wstring dstDir = std::wstring(tmpDir) + L"e2_stage9_dst";
        CreateDirectoryW(srcDir.c_str(), nullptr);
        CreateDirectoryW((srcDir + L"\\sub").c_str(), nullptr);

        const char* f1 = "int main() { return 0; }";
        const char* f2 = "#pragma once\n";
        const char* f3 = "temporary scratch file";
        PathUtils::WriteFileBytes(srcDir + L"\\app.cpp", f1, std::strlen(f1));
        PathUtils::WriteFileBytes(srcDir + L"\\sub\\util.h", f2, std::strlen(f2));
        PathUtils::WriteFileBytes(srcDir + L"\\ignore.tmp", f3, std::strlen(f3));

        BackupJob job;
        job.name = L"Incremental Sync Test";
        job.sourcePath = srcDir;
        job.targetPath = dstDir;
        job.useRclone = false;
        job.includeFilter = L"*.cpp;*.h";
        job.excludeFilter = L"*.tmp";

        // Test 9.4: Dry-Run must report 2 files to copy and 1 filtered out, without creating dstDir
        DeleteFileW((dstDir + L"\\sub\\util.h").c_str());
        RemoveDirectoryW((dstDir + L"\\sub").c_str());
        DeleteFileW((dstDir + L"\\app.cpp").c_str());
        RemoveDirectoryW(dstDir.c_str());

        BackupSyncResult dryRes = BackupManager::ExecuteJobSync(job, true);
        bool dstAbsentAfterDry = (GetFileAttributesW(dstDir.c_str()) == INVALID_FILE_ATTRIBUTES);
        bool okDry = (dryRes.ok && dryRes.dryRun && dryRes.filesCopied == 2 &&
                      dryRes.filesFilteredOut == 1 && dstAbsentAfterDry);
        tc.Record(okDry, L"Stage9.Test4_DryRun_Simulation_NoDiskWrites",
            L"wouldCopy=" + std::to_wstring(dryRes.filesCopied) + L", filtered=" + std::to_wstring(dryRes.filesFilteredOut));

        // Test 9.5: Live Incremental Sync copies 2 files on 1st pass, then skips 2 unchanged files on 2nd pass
        BackupSyncResult sync1 = BackupManager::ExecuteJobSync(job, false);
        BackupSyncResult sync2 = BackupManager::ExecuteJobSync(job, false);
        bool okSync = (sync1.ok && sync1.filesCopied == 2 && sync1.filesFilteredOut == 1 &&
                       sync2.ok && sync2.filesCopied == 0 && sync2.filesSkipped == 2);

        // Cleanup temp folders
        DeleteFileW((dstDir + L"\\sub\\util.h").c_str());
        RemoveDirectoryW((dstDir + L"\\sub").c_str());
        DeleteFileW((dstDir + L"\\app.cpp").c_str());
        RemoveDirectoryW(dstDir.c_str());
        DeleteFileW((srcDir + L"\\sub\\util.h").c_str());
        RemoveDirectoryW((srcDir + L"\\sub").c_str());
        DeleteFileW((srcDir + L"\\app.cpp").c_str());
        DeleteFileW((srcDir + L"\\ignore.tmp").c_str());
        RemoveDirectoryW(srcDir.c_str());

        tc.Record(okSync, L"Stage9.Test5_NativeIncrementalSync_ExecutionAndSkipUnchanged",
            L"pass1_copied=" + std::to_wstring(sync1.filesCopied) + L", pass2_skipped=" + std::to_wstring(sync2.filesSkipped));
    }
}

// ============================================================================
// STAGE 10 TESTS: FTP Client (URL Parser, UNIX/IIS/MLSD Listing, Bookmarks, Virtual FileEngine)
// ============================================================================
void RunStage10Tests(TestCounter& tc) {
    wchar_t tmpDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmpDir);

    // Test 10.1: FTP URL Parser (Credentials, Custom Port, IPv6/Host, Remote Path & Round-Trip)
    {
        FtpUrlInfo p1, p2;
        bool ok1 = FtpClient::ParseFtpUrl(L"ftp://admin:s3cr3t@192.168.1.50:2121/pub/firmware/v2", p1);
        bool ok2 = FtpClient::ParseFtpUrl(L"ftp://ftp.gnu.org/gnu/gcc/", p2);
        std::wstring rebuilt1 = FtpClient::BuildFtpUrl(p1);
        bool ok = (ok1 && p1.user == L"admin" && p1.password == L"s3cr3t" &&
                   p1.host == L"192.168.1.50" && p1.port == 2121 &&
                   p1.remotePath == L"/pub/firmware/v2" &&
                   rebuilt1 == L"ftp://admin:s3cr3t@192.168.1.50:2121/pub/firmware/v2" &&
                   ok2 && p2.user == L"anonymous" && p2.port == 21 && p2.host == L"ftp.gnu.org" &&
                   p2.remotePath == L"/gnu/gcc");
        tc.Record(ok, L"Stage10.Test1_FtpUrlParser_CredentialsPortAndRoundTrip", rebuilt1);
    }

    // Test 10.2: FTP Path Navigation (JoinFtpPath, GetParentFtpUrl, GetFtpLeafName)
    {
        std::wstring base = L"ftp://dev:pass@10.0.0.5:21/projects/explorer2";
        std::wstring child = FtpClient::JoinFtpPath(base, L"build_output.zip");
        std::wstring parent1 = FtpClient::GetParentFtpUrl(base);
        std::wstring parent2 = FtpClient::GetParentFtpUrl(parent1);
        std::wstring parentRoot = FtpClient::GetParentFtpUrl(parent2); // at "/" -> "THIS_PC"
        std::wstring leaf = FtpClient::GetFtpLeafName(child);
        bool ok = (child == L"ftp://dev:pass@10.0.0.5/projects/explorer2/build_output.zip" &&
                   parent1 == L"ftp://dev:pass@10.0.0.5/projects" &&
                   parent2 == L"ftp://dev:pass@10.0.0.5/" &&
                   parentRoot == L"THIS_PC" &&
                   leaf == L"build_output.zip");
        tc.Record(ok, L"Stage10.Test2_FtpPathNavigation_JoinAndParentHierarchy");
    }

    // Test 10.3: Multi-OS FTP Directory Listing Parser (Unix ls -l, Windows/IIS <DIR>, RFC 3659 MLSD)
    {
        const char* listing =
            "drwxr-xr-x   5 root root      4096 Nov 08 12:30 docs\r\n"
            "-rw-r--r--   1 root root    128512 Nov 08 12:31 schematic.kicad_pcb\r\n"
            "11-08-26  03:15PM       <DIR>          win_backups\r\n"
            "11-08-26  03:16PM                65536 firmware.bin\r\n"
            "type=file;size=4096;modify=20261108150000; readme.md\r\n";

        auto entries = FtpClient::ParseFtpDirectoryListingText(listing, L"ftp://10.0.0.1/pub", true, true, Lang::PL);
        bool hasDocs = false, hasPcb = false, hasWinDir = false, hasBin = false, hasReadme = false;
        for (const auto& e : entries) {
            if (e.name == L"docs" && e.isDirectory) hasDocs = true;
            if (e.name == L"schematic.kicad_pcb" && !e.isDirectory && e.size == 128512) hasPcb = true;
            if (e.name == L"win_backups" && e.isDirectory) hasWinDir = true;
            if (e.name == L"firmware.bin" && !e.isDirectory && e.size == 65536) hasBin = true;
            if (e.name == L"readme.md" && !e.isDirectory && e.size == 4096) hasReadme = true;
        }
        bool ok = (entries.size() == 5 && hasDocs && hasPcb && hasWinDir && hasBin && hasReadme);
        tc.Record(ok, L"Stage10.Test3_FtpDirectoryListingParser_UnixWindowsMlsd",
            L"entries=" + std::to_wstring(entries.size()));
    }

    // Test 10.4: FTP Bookmarks INI Save & Load Round-Trip
    {
        std::wstring iniPath = std::wstring(tmpDir) + L"e2_stage10_ftp_bookmarks.ini";
        DeleteFileW(iniPath.c_str());

        std::vector<FtpBookmark> list;
        list.push_back({ L"Serwer Produkcyjny", L"ftp://deploy:key123@10.10.0.20:21/var/www" });
        list.push_back({ L"Archiwum GNU", L"ftp://anonymous@ftp.gnu.org/gnu" });
        bool saved = FtpClient::SaveBookmarks(list, iniPath);
        auto loaded = FtpClient::LoadBookmarks(iniPath);
        DeleteFileW(iniPath.c_str());

        bool ok = (saved && loaded.size() == 2 &&
                   loaded[0].name == L"Serwer Produkcyjny" &&
                   loaded[0].url == L"ftp://deploy:key123@10.10.0.20:21/var/www" &&
                   loaded[1].name == L"Archiwum GNU");
        tc.Record(ok, L"Stage10.Test4_FtpBookmarks_INIPersistence");
    }

    // Test 10.5: End-to-End FileEngine FTP Enumeration & File Preview Temp Cache Download
    {
        FtpClient::ClearMockFtpData();
        const char* mockListing =
            "drwxr-xr-x 2 user group 4096 Nov 08 10:00 hardware\r\n"
            "-rw-r--r-- 1 user group   29 Nov 08 10:05 notes.txt\r\n";
        FtpClient::RegisterMockFtpListing(L"ftp://test.local/project", mockListing);
        std::string payload = "Hello from FTP Server 12345!\n";
        FtpClient::RegisterMockFtpFileContent(L"ftp://test.local/project/notes.txt",
            std::vector<uint8_t>(payload.begin(), payload.end()));

        FileEngine fe;
        auto items = fe.EnumerateDirectory(L"ftp://test.local/project", true, true, Lang::PL);
        std::wstring tempPreview;
        bool dlOk = FtpClient::DownloadFtpFileToTempCache(L"ftp://test.local/project/notes.txt", tempPreview);
        std::vector<uint8_t> readBack;
        bool readOk = dlOk && PathUtils::ReadFileBytes(tempPreview, 1024 * 1024, readBack);
        if (!tempPreview.empty()) DeleteFileW(tempPreview.c_str());
        FtpClient::ClearMockFtpData();

        bool ok = (items.size() == 2 && readOk && readBack.size() == payload.size() &&
                   std::memcmp(readBack.data(), payload.data(), payload.size()) == 0);
        tc.Record(ok, L"Stage10.Test5_FileEngine_FtpEnumeration_And_PreviewDownload",
            L"items=" + std::to_wstring(items.size()) + L", bytes=" + std::to_wstring(readBack.size()));
    }
}

static void RunStage12Tests(TestCounter& tc) {
    wchar_t tmpDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmpDir);

    // Test 12.1: PDF Inspector (Version, Title/Author metadata, MediaBox, Page count, BT..ET text stream)
    {
        std::wstring pdfPath = std::wstring(tmpDir) + L"e2_stage12_test.pdf";
        const char* rawPdf =
            "%PDF-1.7\n"
            "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n"
            "2 0 obj\n<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>\nendobj\n"
            "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 595 842] /Contents 5 0 R >>\nendobj\n"
            "4 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 595 842] /Contents 6 0 R >>\nendobj\n"
            "5 0 obj\n<< /Length 55 >>\nstream\n"
            "BT /F1 14 Tf 72 720 Td (Explorer2 PDF Page One!) Tj ET\n"
            "endstream\nendobj\n"
            "6 0 obj\n<< /Length 64 >>\nstream\n"
            "BT /F1 12 Tf 72 700 Td [(Second) -200 (Page) -200 (Content)] TJ ET\n"
            "endstream\nendobj\n"
            "7 0 obj\n<< /Title (Specyfikacja Techniczna PCB) /Author (Inzynier) /Producer (Explorer2) >>\nendobj\n"
            "%%EOF\n";
        PathUtils::WriteFileBytes(pdfPath, rawPdf, std::strlen(rawPdf));

        PdfDocumentSummary sum;
        bool ok = PdfViewer::InspectPdfFile(pdfPath, sum) &&
                  sum.valid &&
                  sum.pdfVersion == L"1.7" &&
                  sum.pageCount == 2 &&
                  sum.title == L"Specyfikacja Techniczna PCB" &&
                  sum.author == L"Inzynier" &&
                  sum.pageTexts.size() == 2 &&
                  sum.pageTexts[0].find(L"Explorer2 PDF Page One!") != std::wstring::npos &&
                  sum.pageTexts[1].find(L"Second Page Content") != std::wstring::npos;
        DeleteFileW(pdfPath.c_str());
        tc.Record(ok, L"Stage12.Test1_PdfInspector_MetadataAndPageStreams",
            L"pages=" + std::to_wstring(sum.pageCount) + L", title=" + sum.title);
    }

    // Test 12.2: WinRT Windows.Data.Pdf Visual Page Rasterizer (renders valid PDF page to BGRA32 bitmap)
    {
        std::wstring pdfPath = std::wstring(tmpDir) + L"e2_stage12_render.pdf";
        // Valid minimal PDF with xref table so Windows.Data.Pdf rasterizes page 0
        WriteRenderablePdfForTest(pdfPath);

        std::vector<uint8_t> bgra;
        uint32_t w = 0, h = 0, totalPages = 0;
        bool ok = PdfViewer::RenderPdfPageToBgra(pdfPath, 0, 300, bgra, w, h, &totalPages) &&
                  w == 300 && h == 300 && totalPages == 1 && bgra.size() == 300 * 300 * 4;
        DeleteFileW(pdfPath.c_str());
        tc.Record(ok, L"Stage12.Test2_PdfVisualPageRasterizer_WinRT",
            L"w=" + std::to_wstring(w) + L", h=" + std::to_wstring(h));
    }

    // Test 12.3: Real-World Large RAR5 Archive Speed, Caching & Compressed Entry Extraction (opt-in)
    // Needs a private archive, so it only runs when EXPLORER2_TEST_RAR5 points at one.
    // EXPLORER2_TEST_RAR5_FILES optionally pins the number of files the archive must list.
    {
        std::wstring rarPath = GetTestEnvVar(L"EXPLORER2_TEST_RAR5");
        const long long expectedFiles = _wtoi64(GetTestEnvVar(L"EXPLORER2_TEST_RAR5_FILES").c_str());
        if (!rarPath.empty() && GetFileAttributesW(rarPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
            ULONGLONG t0 = GetTickCount64();
            ArchiveSummaryInfo info;
            bool ok1 = ArchiveExplorer::InspectArchiveFile(rarPath, info);
            ULONGLONG firstMs = GetTickCount64() - t0;

            ULONGLONG t1 = GetTickCount64();
            std::vector<ArchiveItemEntry> rootChildren;
            bool ok2 = ArchiveExplorer::EnumerateArchiveFolder(rarPath, L"", rootChildren);
            ULONGLONG cachedMs = GetTickCount64() - t1;

            std::wstring firstFileInner;
            for (const auto& e : info.entries) {
                if (!e.isDirectory) {
                    firstFileInner = e.pathInArchive;
                    break;
                }
            }
            std::wstring extractedTemp;
            bool ok3 = !firstFileInner.empty() &&
                       ArchiveExplorer::ExtractSingleEntryToTempFile(rarPath, firstFileInner, extractedTemp);
            uint64_t extSize = 0;
            if (ok3) {
                WIN32_FILE_ATTRIBUTE_DATA fad = {};
                if (GetFileAttributesExW(extractedTemp.c_str(), GetFileExInfoStandard, &fad)) {
                    extSize = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
                }
                DeleteFileW(extractedTemp.c_str());
            }
            const bool countOk = expectedFiles > 0
                ? (static_cast<long long>(info.totalFiles) == expectedFiles)
                : (info.totalFiles > 0);
            bool ok = ok1 && ok2 && ok3 && countOk && cachedMs <= 35 && extSize > 0;
            tc.Record(ok, L"Stage12.Test3_RealWorld_LargeRAR5_FastMap_Cache_And_Extract",
                L"firstMs=" + std::to_wstring(firstMs) +
                L"ms, cachedMs=" + std::to_wstring(cachedMs) +
                L"ms, files=" + std::to_wstring(info.totalFiles) +
                L", extractedBytes=" + std::to_wstring(extSize));
        } else {
            tc.Record(true, L"Stage12.Test3_RealWorld_LargeRAR5_FastMap_Cache_And_Extract",
                L"skipped (set EXPLORER2_TEST_RAR5 to a large .rar archive to run it)");
        }
    }

    // Test 12.4: Hardware Pro USB Topology TreeView & COM / Serial Ports Discovery
    {
        ULONGLONG t0 = GetTickCount64();
        HardwareInspector hw;
        hw.RequestUsbComRefresh(true);
        ULONGLONG elapsedMs = GetTickCount64() - t0;

        const auto& usbTree = hw.GetUsbTree();
        const auto& comPorts = hw.GetComPorts();

        int controllers = 0, rootHubs = 0, devices = 0;
        for (const auto& u : usbTree) {
            if (u.isController) ++controllers;
            else if (u.isRootHub) ++rootHubs;
            else if (!u.isHub && !u.isInterface) ++devices;
        }
        wchar_t selfExe[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, selfExe, MAX_PATH);
        DWORD verHandle = 0;
        const bool hasVerInfo = GetFileVersionInfoSizeW(selfExe, &verHandle) > 0;
        // Cloud / Hyper-V CI VMs (e.g. GitHub Actions windows-latest) expose 0 PCI USB host controllers;
        // whenever at least one USB controller exists, require its Root Hub topology as well.
        const bool usbOk = (controllers > 0) ? (!usbTree.empty() && rootHubs >= 1) : usbTree.empty();
        bool ok = usbOk && hasVerInfo;
        tc.Record(ok, L"Stage12.Test4_HardwareUsbTreeView_And_ComPorts_Enumeration",
            L"ver=" + std::wstring(E2_VERSION_FULL_WSTR) +
            L", usbNodes=" + std::to_wstring(usbTree.size()) +
            L", controllers=" + std::to_wstring(controllers) +
            L", rootHubs=" + std::to_wstring(rootHubs) +
            L", devices=" + std::to_wstring(devices) +
            L", comPorts=" + std::to_wstring(comPorts.size()) +
            L", scanMs=" + std::to_wstring(elapsedMs) + L"ms");
    }

    // Test 5: Virtual Archive Image Extraction & Thumbnail Decoding (e.g. photos.rar/photo.png), opt-in:
    // runs when EXPLORER2_TEST_IMAGE_RAR points at an archive whose first image is a PNG.
    {
        std::wstring sampleRar = GetTestEnvVar(L"EXPLORER2_TEST_IMAGE_RAR");
        if (!sampleRar.empty() && GetFileAttributesW(sampleRar.c_str()) != INVALID_FILE_ATTRIBUTES) {
            FileEngine fe;
            auto items = fe.EnumerateDirectory(sampleRar, false, true, Lang::PL);
            bool foundImg = false;
            std::wstring virtualImgPath;
            for (const auto& it : items) {
                if (it.isImage) {
                    foundImg = true;
                    virtualImgPath = it.fullPath;
                    break;
                }
            }
            std::wstring arcFile, innerEntry, tempFile1, tempFile2;
            bool splitOk = ArchiveExplorer::SplitVirtualArchivePath(virtualImgPath, arcFile, innerEntry) && !innerEntry.empty();
            ULONGLONG t0 = GetTickCount64();
            bool ext1Ok = splitOk && ArchiveExplorer::ExtractSingleEntryToTempFile(arcFile, innerEntry, tempFile1);
            ULONGLONG firstMs = GetTickCount64() - t0;

            ULONGLONG t1 = GetTickCount64();
            bool ext2Ok = splitOk && ArchiveExplorer::ExtractSingleEntryToTempFile(arcFile, innerEntry, tempFile2);
            ULONGLONG cachedMs = GetTickCount64() - t1;

            std::vector<uint8_t> imgBytes;
            bool bytesOk = ext1Ok && PathUtils::ReadFileBytes(tempFile1, 64ULL * 1024 * 1024, imgBytes) && imgBytes.size() > 8 &&
                           imgBytes[0] == 0x89 && imgBytes[1] == 'P' && imgBytes[2] == 'N' && imgBytes[3] == 'G';

            tc.Record(foundImg && splitOk && ext1Ok && ext2Ok && bytesOk,
                L"Stage12.Test5_ArchiveVirtualImageThumbnailDecode",
                L"virtualPath=" + virtualImgPath +
                L", bytes=" + std::to_wstring(imgBytes.size()) +
                L", firstExtractMs=" + std::to_wstring(firstMs) +
                L"ms, cachedExtractMs=" + std::to_wstring(cachedMs) + L"ms");
        } else {
            tc.Record(true, L"Stage12.Test5_ArchiveVirtualImageThumbnailDecode",
                L"skipped (set EXPLORER2_TEST_IMAGE_RAR to an archive containing a PNG to run it)");
        }
    }

    // Test 6: FileZilla XML Auto-Import (Base64 passwords, '@' usernames, FTPS) & Navigation Tree Under Ten komputer
    {
        wchar_t tempDir[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, tempDir);
        std::wstring synthFzDir = std::wstring(tempDir) + L"Explorer2_FZ_Test";
        CreateDirectoryW(synthFzDir.c_str(), nullptr);

        // "I0Zha2U7UGFzczEy" is Base64 for "#Fake;Pass12"
        const char* sampleXml =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<FileZilla3 version=\"3.66.5\" platform=\"windows\">\n"
            "  <Servers>\n"
            "    <Server>\n"
            "      <Host>ftps.example.com</Host>\n"
            "      <Port>21</Port>\n"
            "      <Protocol>4</Protocol>\n"
            "      <User>deploy@example.com</User>\n"
            "      <Pass encoding=\"base64\">I0Zha2U7UGFzczEy</Pass>\n"
            "      <Name>Example FTPS</Name>\n"
            "    </Server>\n"
            "  </Servers>\n"
            "</FileZilla3>\n";
        std::wstring xmlPath = synthFzDir + L"\\sitemanager.xml";
        PathUtils::WriteFileBytes(xmlPath, sampleXml, strlen(sampleXml));

        auto synthSites = FtpClient::ImportFileZillaSites(synthFzDir);
        DeleteFileW(xmlPath.c_str());
        RemoveDirectoryW(synthFzDir.c_str());

        bool synthOk = (synthSites.size() == 1 &&
                        synthSites[0].host == L"ftps.example.com" &&
                        synthSites[0].user == L"deploy@example.com" &&
                        synthSites[0].password == L"#Fake;Pass12" &&
                        synthSites[0].useFtps);

        FtpUrlInfo roundTrip;
        bool urlRoundTripOk = synthOk && FtpClient::ParseFtpUrl(synthSites[0].url, roundTrip) &&
                              roundTrip.host == L"ftps.example.com" &&
                              roundTrip.user == L"deploy@example.com" &&
                              roundTrip.password == L"#Fake;Pass12" &&
                              roundTrip.useFtps;

        auto realFzSites = FtpClient::ImportFileZillaSites();
        auto allBookmarks = FtpClient::LoadBookmarks();

        FileEngine fe;
        std::vector<std::pair<std::wstring, std::wstring>> emptyPins;
        auto treeNodes = fe.BuildNavigationTree(Lang::PL, emptyPins);
        bool hasFtpHeader = false;
        int ftpChildNodes = 0;
        for (const auto& tn : treeNodes) {
            if (tn.normKey == L"__HEADER_FTP__") hasFtpHeader = true;
            else if (tn.isFtpNode && tn.indent == 2) ++ftpChildNodes;
        }

        tc.Record(synthOk && urlRoundTripOk && hasFtpHeader && ftpChildNodes == static_cast<int>(allBookmarks.size()),
            L"Stage12.Test6_FileZillaAutoImport_And_FtpsTreeIntegration",
            L"synthDecodedPass=" + (synthOk ? synthSites[0].password : L"FAIL") +
            L", realFileZillaSites=" + std::to_wstring(realFzSites.size()) +
            L", treeFtpNodes=" + std::to_wstring(ftpChildNodes));
    }

    // Test 7: Fast Directory Enumeration (< 50ms) & FTP Split-View Dual-Pane Operations (Local<->FTP, FTP<->FTP, Rename, Delete, Recursive Tree)
    {
        FileEngine fe;
        // The project's own src folder when the exe sits in the repository root, otherwise the exe's folder
        std::wstring enumDir = GetExeDir() + L"\\src";
        DWORD enumAttr = GetFileAttributesW(enumDir.c_str());
        if (enumAttr == INVALID_FILE_ATTRIBUTES || !(enumAttr & FILE_ATTRIBUTE_DIRECTORY)) {
            enumDir = GetExeDir();
        }
        // Warm disk directory metadata cache once before measuring hot enumeration speed
        (void)fe.EnumerateDirectory(enumDir, true, true, Lang::PL);
        ULONGLONG t0 = GetTickCount64();
        auto srcEntries = fe.EnumerateDirectory(enumDir, true, true, Lang::PL);
        FileEngine::SortEntries(srcEntries, SortColumn::Name, true);
        ULONGLONG enumMs = GetTickCount64() - t0;
        bool fastEnumOk = (!srcEntries.empty() && enumMs <= 250);

        wchar_t tempDir[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, tempDir);
        std::wstring localStage = std::wstring(tempDir) + L"Explorer2_LocalStage";
        CreateDirectoryW(localStage.c_str(), nullptr);

        FtpClient::ClearMockFtpData();
        FtpClient::RegisterMockFtpListing(L"ftp://mock.local/paneB",
            "drwxr-xr-x 2 user group 4096 Nov 08 12:00 subdir\r\n");

        // 1. Upload single file to FTP directory URL and explicit file URL (verifying no double-filename bug)
        std::wstring localFile1 = localStage + L"\\alpha.txt";
        std::wstring localFile2 = localStage + L"\\beta.txt";
        const char* payload1 = "Explorer2 DualPane FTP Test Payload";
        PathUtils::WriteFileBytes(localFile1, payload1, strlen(payload1));
        PathUtils::WriteFileBytes(localFile2, payload1, strlen(payload1));
        bool up1 = FtpClient::UploadLocalFileToFtp(localFile1, L"ftp://mock.local/paneB");
        bool up2 = FtpClient::UploadLocalFileToFtp(localFile2, L"ftp://mock.local/paneB/beta.txt");

        // 2. Upload recursive directory tree Local -> FTP and Download recursive tree FTP -> Local
        std::wstring subDir = localStage + L"\\subdir";
        CreateDirectoryW(subDir.c_str(), nullptr);
        std::wstring subFile = subDir + L"\\nested.txt";
        PathUtils::WriteFileBytes(subFile, payload1, strlen(payload1));
        bool treeUpOk = FtpClient::UploadLocalTreeToFtp(subDir, L"ftp://mock.local/paneB");

        std::wstring dlRestoreDir = localStage + L"\\restored_subdir";
        CreateDirectoryW(dlRestoreDir.c_str(), nullptr);
        bool treeDlOk = FtpClient::DownloadFtpTreeToLocal(L"ftp://mock.local/paneB/subdir", true, dlRestoreDir);
        std::vector<uint8_t> restoredBytes;
        bool restoredContentOk = PathUtils::ReadFileBytes(dlRestoreDir + L"\\subdir\\nested.txt", 4096, restoredBytes) &&
                                 restoredBytes.size() == strlen(payload1);

        // 3. Rename & Delete on FTP
        std::wstring newFtpUrl;
        bool renOk = FtpClient::RenameFtpItem(L"ftp://mock.local/paneB/beta.txt", L"beta_renamed.txt", newFtpUrl);
        std::vector<FileEntry> paneBEntries;
        FtpClient::EnumerateFtpDirectory(L"ftp://mock.local/paneB", true, true, Lang::PL, paneBEntries);
        bool foundAlpha = false, foundRenamed = false;
        for (const auto& e : paneBEntries) {
            if (e.name == L"alpha.txt") foundAlpha = true;
            if (e.name == L"beta_renamed.txt") foundRenamed = true;
        }
        bool delOk = FtpClient::DeleteFtpItem(L"ftp://mock.local/paneB/beta_renamed.txt", false) &&
                     FtpClient::DeleteFtpItem(L"ftp://mock.local/paneB/subdir", true);

        FtpClient::ClearMockFtpData();

        tc.Record(fastEnumOk && up1 && up2 && treeUpOk && treeDlOk && restoredContentOk && renOk && foundAlpha && foundRenamed && delOk,
            L"Stage12.Test7_FtpSplitViewDualPane_And_FastDirEnum",
            L"srcEnumFiles=" + std::to_wstring(srcEntries.size()) +
            L", enumMs=" + std::to_wstring(enumMs) + L"ms, ftpDualPaneTreeAndRename=OK");
    }

    // Test 8: Next 12 File Formats Inspectors (.dds, .svg, .xbm, .xpm, .dbf, .dif, .slk, .sqlite, .fb2, .dxf, .vtk + PPTX/EPUB ext registration)
    {
        wchar_t tempDir[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, tempDir);
        std::wstring fmtDir = std::wstring(tempDir) + L"Explorer2_Fmt12Test";
        CreateDirectoryW(fmtDir.c_str(), nullptr);

        // 1. SVG Vector Image
        const char* svgSample =
            "<svg width=\"64\" height=\"64\" viewBox=\"0 0 64 64\">"
            "<rect x=\"4\" y=\"4\" width=\"56\" height=\"56\" fill=\"#2563EB\"/>"
            "<circle cx=\"32\" cy=\"32\" r=\"18\" fill=\"#FACC15\"/>"
            "</svg>";
        ExtendedImageInfo svgImg;
        bool svgOk = ImageFormatLoader::DecodeImageMemory(reinterpret_cast<const uint8_t*>(svgSample), strlen(svgSample), L".svg", 128, svgImg) &&
                     svgImg.valid && svgImg.width >= 64 && svgImg.height >= 64;

        // 2. XBM Image
        const char* xbmSample =
            "#define icon_width 8\n#define icon_height 8\n"
            "static unsigned char icon_bits[] = { 0xFF, 0x81, 0x81, 0x99, 0x99, 0x81, 0x81, 0xFF };\n";
        ExtendedImageInfo xbmImg;
        bool xbmOk = ImageFormatLoader::DecodeImageMemory(reinterpret_cast<const uint8_t*>(xbmSample), strlen(xbmSample), L".xbm", 64, xbmImg) &&
                     xbmImg.valid && xbmImg.width == 8 && xbmImg.height == 8;

        // 3. XPM Image
        const char* xpmSample =
            "/* XPM */\nstatic char * sample_xpm[] = {\n"
            "\"4 4 2 1\",\n\". c #000000\",\n\"# c #FF0000\",\n"
            "\"####\",\n\"#..#\",\n\"#..#\",\n\"####\"\n};\n";
        ExtendedImageInfo xpmImg;
        bool xpmOk = ImageFormatLoader::DecodeImageMemory(reinterpret_cast<const uint8_t*>(xpmSample), strlen(xpmSample), L".xpm", 64, xpmImg) &&
                     xpmImg.valid && xpmImg.width == 4 && xpmImg.height == 4;

        // 4. DDS Texture (Uncompressed 4x4 32-bit RGBA)
        std::vector<uint8_t> ddsBuf(128 + 4 * 4 * 4, 0);
        std::memcpy(ddsBuf.data(), "DDS ", 4);
        uint32_t hdrSize = 124, hVal = 4, wVal = 4, pfSize = 32, pfFlags = 0x41, bpp = 32;
        uint32_t rMask = 0x00FF0000u, gMask = 0x0000FF00u, bMask = 0x000000FFu, aMask = 0xFF000000u;
        std::memcpy(&ddsBuf[4],  &hdrSize, 4);
        std::memcpy(&ddsBuf[12], &hVal, 4);
        std::memcpy(&ddsBuf[16], &wVal, 4);
        std::memcpy(&ddsBuf[76], &pfSize, 4);
        std::memcpy(&ddsBuf[80], &pfFlags, 4);
        std::memcpy(&ddsBuf[88], &bpp, 4);
        std::memcpy(&ddsBuf[92], &rMask, 4);
        std::memcpy(&ddsBuf[96], &gMask, 4);
        std::memcpy(&ddsBuf[100], &bMask, 4);
        std::memcpy(&ddsBuf[104], &aMask, 4);
        for (size_t i = 128; i < ddsBuf.size(); i += 4) {
            ddsBuf[i] = 0x20; ddsBuf[i + 1] = 0x80; ddsBuf[i + 2] = 0xE0; ddsBuf[i + 3] = 0xFF;
        }
        ExtendedImageInfo ddsImg;
        bool ddsOk = ImageFormatLoader::DecodeImageMemory(ddsBuf.data(), ddsBuf.size(), L".dds", 64, ddsImg) &&
                     ddsImg.valid && ddsImg.width == 4 && ddsImg.height == 4;

        // 5. SQLite 3 Database (.sqlite): two 512-byte pages, page 1 = sqlite_master leaf holding one table,
        //    page 2 = that table's (empty) leaf
        std::vector<uint8_t> sqliteBuf(1024, 0);
        std::memcpy(sqliteBuf.data(), "SQLite format 3\0", 16);
        sqliteBuf[16] = 0x02; sqliteBuf[17] = 0x00; // 512-byte pages
        sqliteBuf[18] = 1; sqliteBuf[19] = 1; sqliteBuf[21] = 64; sqliteBuf[22] = 32; sqliteBuf[23] = 32;
        sqliteBuf[31] = 2; // 2 pages
        sqliteBuf[47] = 4; // schema format 4
        sqliteBuf[59] = 1; // UTF-8
        {
            auto putVarint = [](std::vector<uint8_t>& v, uint32_t x) { // values below 2^14
                if (x >= 0x80u) v.push_back(static_cast<uint8_t>(0x80u | (x >> 7)));
                v.push_back(static_cast<uint8_t>(x & 0x7Fu));
            };
            std::vector<uint8_t> types, body;
            auto addText = [&](const std::string& s) {
                putVarint(types, 13u + 2u * static_cast<uint32_t>(s.size()));
                body.insert(body.end(), s.begin(), s.end());
            };
            addText("table");
            addText("sensors");
            addText("sensors");
            putVarint(types, 1u); // rootpage as an 8-bit integer
            body.push_back(2);
            addText("CREATE TABLE sensors (id INTEGER PRIMARY KEY, label TEXT, temp REAL)");
            std::vector<uint8_t> cell;
            putVarint(cell, static_cast<uint32_t>(1 + types.size() + body.size())); // payload size
            putVarint(cell, 1u);                                                     // rowid
            putVarint(cell, static_cast<uint32_t>(1 + types.size()));                // record header size
            cell.insert(cell.end(), types.begin(), types.end());
            cell.insert(cell.end(), body.begin(), body.end());
            const size_t cellOff = 512 - cell.size();
            std::memcpy(&sqliteBuf[cellOff], cell.data(), cell.size());
            sqliteBuf[100] = 0x0D;                                   // page 1: leaf table b-tree page
            sqliteBuf[104] = 1;                                      // 1 cell
            sqliteBuf[105] = static_cast<uint8_t>(cellOff >> 8);     // cell content area
            sqliteBuf[106] = static_cast<uint8_t>(cellOff & 0xFFu);
            sqliteBuf[108] = static_cast<uint8_t>(cellOff >> 8);     // cell pointer
            sqliteBuf[109] = static_cast<uint8_t>(cellOff & 0xFFu);
            sqliteBuf[512] = 0x0D;                                   // page 2: empty leaf
            sqliteBuf[517] = 0x02; sqliteBuf[518] = 0x00;
        }
        std::wstring sqlitePath = fmtDir + L"\\sample.sqlite";
        PathUtils::WriteFileBytes(sqlitePath, sqliteBuf.data(), sqliteBuf.size());
        ParsedOfficeDocument sqliteDoc;
        bool sqliteOk = SpreadsheetDocViewer::InspectOfficeFile(sqlitePath, sqliteDoc) &&
                        sqliteDoc.valid && sqliteDoc.sheets.size() >= 2 && sqliteDoc.sheets[0].rows.size() >= 6 &&
                        sqliteDoc.sheets[0].rows.back()[0] == L"sensors" && sqliteDoc.sheets[1].name == L"sensors" &&
                        sqliteDoc.sheets[1].rows.size() == 1 && sqliteDoc.sheets[1].rows[0].size() == 3;
        DeleteFileW(sqlitePath.c_str());

        // 6. dBASE III Table (.dbf)
        std::vector<uint8_t> dbfBuf(65 + 16, 0);
        dbfBuf[0] = 0x03;
        dbfBuf[4] = 1; // 1 record
        dbfBuf[8] = 65; dbfBuf[9] = 0; // header size = 32 + 32 + 1 = 65
        dbfBuf[10] = 16; dbfBuf[11] = 0; // record size = 1 + 15 = 16
        std::memcpy(&dbfBuf[32], "NAME", 4);
        dbfBuf[32 + 11] = 'C';
        dbfBuf[32 + 16] = 15;
        dbfBuf[64] = 0x0D;
        dbfBuf[65] = ' ';
        std::memcpy(&dbfBuf[66], "Explorer2_DBF  ", 15);
        std::wstring dbfPath = fmtDir + L"\\sample.dbf";
        PathUtils::WriteFileBytes(dbfPath, dbfBuf.data(), dbfBuf.size());
        ParsedOfficeDocument dbfDoc;
        bool dbfOk = SpreadsheetDocViewer::InspectOfficeFile(dbfPath, dbfDoc) &&
                     dbfDoc.valid && !dbfDoc.sheets.empty() && dbfDoc.sheets[0].rows.size() == 2 &&
                     dbfDoc.sheets[0].rows[1][0] == L"Explorer2_DBF";
        DeleteFileW(dbfPath.c_str());

        // 7. DIF & SYLK Spreadsheets (.dif, .slk)
        const char* difSample =
            "TABLE\n0,1\n\"EXCEL\"\nVECTORS\n0,2\n\"\"\nTUPLES\n0,2\n\"\"\nDATA\n0,0\n\"\"\n"
            "-1,0\nBOT\n1,0\n\"Item\"\n0,42\nV\n-1,0\nEOD\n";
        std::wstring difPath = fmtDir + L"\\sample.dif";
        PathUtils::WriteFileBytes(difPath, difSample, strlen(difSample));
        ParsedOfficeDocument difDoc;
        bool difOk = SpreadsheetDocViewer::InspectOfficeFile(difPath, difDoc) &&
                     difDoc.valid && !difDoc.sheets.empty() && !difDoc.sheets[0].rows.empty();
        DeleteFileW(difPath.c_str());

        const char* slkSample = "ID;PWXL\nC;Y1;X1;K\"Header\"\nC;Y1;X2;K123.45\nE\n";
        std::wstring slkPath = fmtDir + L"\\sample.slk";
        PathUtils::WriteFileBytes(slkPath, slkSample, strlen(slkSample));
        ParsedOfficeDocument slkDoc;
        bool slkOk = SpreadsheetDocViewer::InspectOfficeFile(slkPath, slkDoc) &&
                     slkDoc.valid && !slkDoc.sheets.empty() && slkDoc.sheets[0].rows[0].size() == 2;
        DeleteFileW(slkPath.c_str());

        // 8. FictionBook 2 eBook (.fb2) + PPTX/ODP/EPUB extension checks
        const char* fb2Sample =
            "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
            "<FictionBook><description><title-info><book-title>Cyber Book</book-title>"
            "<author><first-name>Jan</first-name><last-name>Kowalski</last-name></author></title-info></description>"
            "<body><section><title><p>Rozdzial 1</p></title><p>Tekst akapitu testowego.</p></section></body></FictionBook>";
        std::wstring fb2Path = fmtDir + L"\\sample.fb2";
        PathUtils::WriteFileBytes(fb2Path, fb2Sample, strlen(fb2Sample));
        ParsedOfficeDocument fb2Doc;
        bool fb2Ok = SpreadsheetDocViewer::InspectOfficeFile(fb2Path, fb2Doc) &&
                     fb2Doc.valid && fb2Doc.paragraphs.size() >= 3 &&
                     SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".pptx") &&
                     SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".odp") &&
                     SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(L".epub");
        DeleteFileW(fb2Path.c_str());

        // 9. AutoCAD DXF (.dxf)
        const char* dxfSample =
            "0\nSECTION\n2\nENTITIES\n0\nLINE\n8\n0\n10\n0.0\n20\n0.0\n11\n50.0\n21\n25.0\n"
            "0\nCIRCLE\n8\n0\n10\n25.0\n20\n12.5\n40\n10.0\n0\nENDSEC\n0\nEOF\n";
        std::wstring dxfPath = fmtDir + L"\\sample.dxf";
        PathUtils::WriteFileBytes(dxfPath, dxfSample, strlen(dxfSample));
        ParsedEdaBoard dxfBoard;
        bool dxfOk = EdaViewer::InspectEdaFile(dxfPath, dxfBoard) &&
                     dxfBoard.valid && !dxfBoard.traces.empty() && !dxfBoard.circles.empty();
        DeleteFileW(dxfPath.c_str());

        // 10. Visualization Toolkit 3D Mesh (.vtk)
        const char* vtkSample =
            "# vtk DataFile Version 3.0\nSample Tetrahedron\nASCII\nDATASET POLYDATA\n"
            "POINTS 4 float\n0 0 0\n1 0 0\n0 1 0\n0 0 1\n"
            "POLYGONS 4 16\n3 0 1 2\n3 0 1 3\n3 1 2 3\n3 2 0 3\n";
        std::wstring vtkPath = fmtDir + L"\\sample.vtk";
        PathUtils::WriteFileBytes(vtkPath, vtkSample, strlen(vtkSample));
        LoadedMesh3D vtkMesh;
        bool vtkOk = Model3DViewer::InspectMeshFile(vtkPath, vtkMesh) &&
                     vtkMesh.loadedOk && vtkMesh.vertices.size() == 4 && vtkMesh.tris.size() == 4;
        DeleteFileW(vtkPath.c_str());
        RemoveDirectoryW(fmtDir.c_str());

        tc.Record(svgOk && xbmOk && xpmOk && ddsOk && sqliteOk && dbfOk && difOk && slkOk && fb2Ok && dxfOk && vtkOk,
            L"Stage12.Test8_Next12FileFormats_Inspectors",
            L"svg=" + std::to_wstring(svgOk) + L", dds=" + std::to_wstring(ddsOk) +
            L", xbm=" + std::to_wstring(xbmOk) + L", xpm=" + std::to_wstring(xpmOk) +
            L", sqlite=" + std::to_wstring(sqliteOk) + L", dbf=" + std::to_wstring(dbfOk) +
            L", dif=" + std::to_wstring(difOk) + L", slk=" + std::to_wstring(slkOk) +
            L", fb2/pptx/epub=" + std::to_wstring(fb2Ok) + L", dxf=" + std::to_wstring(dxfOk) +
            L", vtk=" + std::to_wstring(vtkOk));

        // 11. Test9: Real-World Repository Samples in testdata/
        wchar_t exePathBuf[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exePathBuf, MAX_PATH);
        std::wstring repoRoot = PathUtils::GetParentPath(exePathBuf);
        std::wstring tdDir = repoRoot + L"\\testdata";
        DWORD tdAttr = GetFileAttributesW(tdDir.c_str());
        if (tdAttr == INVALID_FILE_ATTRIBUTES || !(tdAttr & FILE_ATTRIBUTE_DIRECTORY)) {
            // Exe was copied out of the repository: look for testdata in the current working directory instead
            wchar_t cwdBuf[MAX_PATH] = {};
            GetCurrentDirectoryW(MAX_PATH, cwdBuf);
            tdDir = std::wstring(cwdBuf) + L"\\testdata";
        }

        // EDA & CAD samples: Eagle .sch/.brd, KiCad .kicad_sch/.kicad_pcb/legacy .sch, AutoCAD .dxf
        ParsedEdaBoard eagleSch, eagleBrd, kicadSch, kicadPcb, kicadLeg, cadDxf;
        bool okEagleSch = EdaViewer::InspectEdaFile(tdDir + L"\\eagle_schematic.sch", eagleSch) &&
                          eagleSch.valid && (!eagleSch.traces.empty() || !eagleSch.components.empty());
        bool okEagleBrd = EdaViewer::InspectEdaFile(tdDir + L"\\eagle_board.brd", eagleBrd) &&
                          eagleBrd.valid && (!eagleBrd.traces.empty() || !eagleBrd.pads.empty());
        bool okKicadSch = EdaViewer::InspectEdaFile(tdDir + L"\\interf_u.kicad_sch", kicadSch) &&
                          kicadSch.valid && !kicadSch.traces.empty();
        bool okKicadPcb = EdaViewer::InspectEdaFile(tdDir + L"\\interf_u.kicad_pcb", kicadPcb) &&
                          kicadPcb.valid && (!kicadPcb.traces.empty() || !kicadPcb.pads.empty());
        bool okKicadLeg = EdaViewer::InspectEdaFile(tdDir + L"\\kicad_legacy_regulator.sch", kicadLeg) &&
                          kicadLeg.valid && !kicadLeg.traces.empty() && !kicadLeg.components.empty();
        bool okCadDxf   = EdaViewer::InspectEdaFile(tdDir + L"\\bracket_cad.dxf", cadDxf) &&
                          cadDxf.valid && (!cadDxf.traces.empty() || !cadDxf.circles.empty());

        // Image & Vector samples: .psd, .xbm, .xpm, .svg, .dds
        ExtendedImageInfo imgPsd, imgXbm, imgXpm, imgSvg, imgDds;
        bool okImages = ImageFormatLoader::DecodeImageFile(tdDir + L"\\sample_2layers.psd", 512, imgPsd) && imgPsd.valid && imgPsd.width > 0 &&
                        ImageFormatLoader::DecodeImageFile(tdDir + L"\\hopper.xbm", 512, imgXbm) && imgXbm.valid && imgXbm.width > 0 &&
                        ImageFormatLoader::DecodeImageFile(tdDir + L"\\hopper.xpm", 512, imgXpm) && imgXpm.valid && imgXpm.width > 0 &&
                        ImageFormatLoader::DecodeImageFile(tdDir + L"\\vector_illustration.svg", 512, imgSvg) && imgSvg.valid && imgSvg.width > 0 &&
                        ImageFormatLoader::DecodeImageFile(tdDir + L"\\dxt1_gradient.dds", 512, imgDds) && imgDds.valid && imgDds.width > 0;

        // 3D Model samples: Quake 2 .md2, Stereolithography .stl, Visualization Toolkit .vtk
        LoadedMesh3D meshMd2, meshStl, meshVtk;
        bool okMd2 = Model3DViewer::InspectMeshFile(tdDir + L"\\quake2_sphere.md2", meshMd2) &&
                     meshMd2.loadedOk && meshMd2.vertices.size() > 50 && meshMd2.tris.size() > 50;
        // A real Quake II player model as well. Its author does not allow commercial distribution, so a
        // copy of the repository may come without it; the generated model above then stands alone.
        LoadedMesh3D meshMd2Real;
        const std::wstring realMd2Path = tdDir + L"\\quake2_ratamahatta.md2";
        const bool hasRealMd2 = GetFileAttributesW(realMd2Path.c_str()) != INVALID_FILE_ATTRIBUTES;
        if (hasRealMd2) {
            okMd2 = okMd2 && Model3DViewer::InspectMeshFile(realMd2Path, meshMd2Real) && meshMd2Real.loadedOk &&
                    meshMd2Real.vertices.size() >= 300 && meshMd2Real.tris.size() >= 600 &&
                    meshMd2Real.animFrameCount >= 100;
        }
        bool okStl = Model3DViewer::InspectMeshFile(tdDir + L"\\torus_ascii.stl", meshStl) &&
                     meshStl.loadedOk && meshStl.vertices.size() > 50 && meshStl.tris.size() > 50;
        bool okVtk = Model3DViewer::InspectMeshFile(tdDir + L"\\torus_mesh.vtk", meshVtk) &&
                     meshVtk.loadedOk && meshVtk.vertices.size() >= 20 && !meshVtk.tris.empty();

        // Office, Presentation, eBook & Database samples: .odp, .pptx, .epub, .fb2, .sqlite, .dbf, .dif, .slk
        ParsedOfficeDocument docOdp, docPptx, docEpub, docFb2, docSqlite, docDbf, docDif, docSlk;
        bool okOdp    = SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\shapes_presentation.odp", docOdp) &&
                        docOdp.valid && !docOdp.paragraphs.empty();
        bool okPptx   = SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\sample_deck.pptx", docPptx) &&
                        docPptx.valid && !docPptx.paragraphs.empty();
        bool okEpub   = SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\sample_book.epub", docEpub) &&
                        docEpub.valid && !docEpub.paragraphs.empty();
        bool okFb2    = SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\cybernetics_ebook.fb2", docFb2) &&
                        docFb2.valid && !docFb2.paragraphs.empty();
        bool okSqlite = SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\chinook_sample.sqlite", docSqlite) &&
                        docSqlite.valid && !docSqlite.sheets.empty();
        bool okDbf    = SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\parcels_gis.dbf", docDbf) &&
                        docDbf.valid && !docDbf.sheets.empty() && docDbf.sheets[0].rows.size() >= 2;
        bool okDif    = SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\telemetry_sheet.dif", docDif) &&
                        docDif.valid && !docDif.sheets.empty() && docDif.sheets[0].rows.size() >= 2;
        bool okSlk    = SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\benchmark_sheet.slk", docSlk) &&
                        docSlk.valid && !docSlk.sheets.empty() && docSlk.sheets[0].rows.size() >= 2;

        bool allRealOk = okEagleSch && okEagleBrd && okKicadSch && okKicadPcb && okKicadLeg && okCadDxf &&
                         okImages && okMd2 && okStl && okVtk &&
                         okOdp && okPptx && okEpub && okFb2 && okSqlite && okDbf && okDif && okSlk;
        tc.Record(allRealOk,
            L"Stage12.Test9_RealWorld_TestData_Repository_Samples",
            L"eagleSch=" + std::to_wstring(eagleSch.traces.size()) +
            L", eagleBrd=" + std::to_wstring(eagleBrd.traces.size()) +
            L", kicadSch=" + std::to_wstring(kicadSch.traces.size()) +
            L", kicadPcb=" + std::to_wstring(kicadPcb.traces.size()) +
            L", dxf=" + std::to_wstring(cadDxf.traces.size()) +
            L", psd=" + std::to_wstring(imgPsd.width) + L"x" + std::to_wstring(imgPsd.height) +
            L", xbm=" + std::to_wstring(imgXbm.width) + L"x" + std::to_wstring(imgXbm.height) +
            L", md2Tris=" + std::to_wstring(meshMd2.tris.size()) +
            L", md2RealTris=" + (hasRealMd2 ? std::to_wstring(meshMd2Real.tris.size()) : std::wstring(L"absent")) +
            L", stlTris=" + std::to_wstring(meshStl.tris.size()) +
            L", odpParas=" + std::to_wstring(docOdp.paragraphs.size()) +
            L", pptxParas=" + std::to_wstring(docPptx.paragraphs.size()) +
            L", epubParas=" + std::to_wstring(docEpub.paragraphs.size()) +
            L", sqliteSheets=" + std::to_wstring(docSqlite.sheets.size()) +
            L", dbfRows=" + std::to_wstring(docDbf.sheets.empty() ? 0 : docDbf.sheets[0].rows.size()));

        // 12. Test10: Extended 27 Additional File Format Samples in testdata/ (49 total samples)
        LoadedMesh3D mObj, m3ds, mPly, mOff, mDae, m3mf, mBlend, mMd3, mGlb;
        bool okExt3D =
            Model3DViewer::InspectMeshFile(tdDir + L"\\wavefront_torus.obj", mObj) && mObj.loadedOk && !mObj.tris.empty() &&
            Model3DViewer::InspectMeshFile(tdDir + L"\\icosahedron_model.3ds", m3ds) && m3ds.loadedOk && !m3ds.tris.empty() &&
            Model3DViewer::InspectMeshFile(tdDir + L"\\octahedron_mesh.ply", mPly) && mPly.loadedOk && !mPly.tris.empty() &&
            Model3DViewer::InspectMeshFile(tdDir + L"\\geomview_pyramid.off", mOff) && mOff.loadedOk && !mOff.tris.empty() &&
            Model3DViewer::InspectMeshFile(tdDir + L"\\collada_elf_girl.dae", mDae) && mDae.loadedOk && !mDae.tris.empty() &&
            Model3DViewer::InspectMeshFile(tdDir + L"\\box_part.3mf", m3mf) && m3mf.loadedOk && !m3mf.tris.empty() &&
            Model3DViewer::InspectMeshFile(tdDir + L"\\quake3_mesh.md3", mMd3) && mMd3.loadedOk && !mMd3.tris.empty() &&
            Model3DViewer::InspectMeshFile(tdDir + L"\\khronos_box.glb", mGlb) && mGlb.loadedOk && !mGlb.tris.empty() &&
            Model3DViewer::InspectMeshFile(tdDir + L"\\blender_box.blend", mBlend) && mBlend.loadedOk && !mBlend.tris.empty();

        ParsedEdaBoard gbrBoard, drlBoard;
        bool okExtEda =
            EdaViewer::InspectEdaFile(tdDir + L"\\board_top_copper.gbr", gbrBoard) && gbrBoard.valid && (!gbrBoard.traces.empty() || !gbrBoard.pads.empty()) &&
            EdaViewer::InspectEdaFile(tdDir + L"\\board_nc_drill.drl", drlBoard) && drlBoard.valid && !drlBoard.vias.empty();

        ExtendedImageInfo imgTga, imgXcf, imgHdr, imgPpm, imgPgm, imgPcx, imgQoi;
        bool okExtImg =
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\truevision_abc.tga", 512, imgTga) && imgTga.valid &&
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\gimp_multilayer.xcf", 512, imgXcf) && imgXcf.valid &&
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\radiance_gradient.hdr", 512, imgHdr) && imgHdr.valid &&
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\hopper_color.ppm", 512, imgPpm) && imgPpm.valid &&
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\gradient_gray.pgm", 512, imgPgm) && imgPgm.valid &&
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\gradient_paintbrush.pcx", 512, imgPcx) && imgPcx.valid &&
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\hopper_lossless.qoi", 512, imgQoi) && imgQoi.valid;

        ParsedOfficeDocument docXlsx, docDocx, docOds, docOdt, docRtf, docCsv;
        bool okExtDoc =
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\spreadsheet_workbook.xlsx", docXlsx) && docXlsx.valid && !docXlsx.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\word_document.docx", docDocx) && docDocx.valid && !docDocx.paragraphs.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\calc_spreadsheet.ods", docOds) && docOds.valid && !docOds.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\writer_document.odt", docOdt) && docOdt.valid && !docOdt.paragraphs.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\rich_text_notes.rtf", docRtf) && docRtf.valid && !docRtf.paragraphs.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\hardware_telemetry.csv", docCsv) && docCsv.valid && !docCsv.sheets.empty();

        PdfDocumentSummary pdfDoc;
        bool okExtPdf = PdfViewer::InspectPdfFile(tdDir + L"\\minimal_document.pdf", pdfDoc) && pdfDoc.valid && pdfDoc.pageCount >= 1;

        ArchiveSummaryInfo zipArc, tarArc;
        bool okExtArc =
            ArchiveExplorer::InspectArchiveFile(tdDir + L"\\sample_bundle.zip", zipArc) && zipArc.valid && !zipArc.entries.empty() &&
            ArchiveExplorer::InspectArchiveFile(tdDir + L"\\posix_archive.tar", tarArc) && tarArc.valid && !tarArc.entries.empty();

        tc.Record(okExt3D && okExtEda && okExtImg && okExtDoc && okExtPdf && okExtArc,
            L"Stage12.Test10_RealWorld_TestData_Extended27Formats",
            L"3D(obj=" + std::to_wstring(mObj.tris.size()) + L",3ds=" + std::to_wstring(m3ds.tris.size()) +
            L",dae=" + std::to_wstring(mDae.tris.size()) + L",blend=" + std::to_wstring(mBlend.tris.size()) +
            L") EDA(gbr=" + std::to_wstring(gbrBoard.traces.size()) + L",drl=" + std::to_wstring(drlBoard.vias.size()) +
            L") IMG(tga,xcf,hdr,ppm,pgm,pcx,qoi=" + std::to_wstring(okExtImg) +
            L") DOC(xlsx,docx,ods,odt,rtf,csv=" + std::to_wstring(okExtDoc) +
            L") PDF(pages=" + std::to_wstring(pdfDoc.pageCount) +
            L") ARC(zip=" + std::to_wstring(zipArc.entries.size()) + L",tar=" + std::to_wstring(tarArc.entries.size()) + L")");

        // 13. Test11: Next 30 File Formats (Format01 .. Format30 in src/formats/ + 30 separate samples in testdata/)
        ExtendedImageInfo iPam, iPfm, iSgi, iRas, iKtx, iVtf, iFf, iFits;
        bool okNext8Img =
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\netpbm_arbitrary.pam", 512, iPam) && iPam.valid &&
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\hdr_floatmap.pfm", 512, iPfm) && iPfm.valid &&
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\silicon_graphics.sgi", 512, iSgi) && iSgi.valid &&
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\sun_raster.ras", 512, iRas) && iRas.valid &&
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\khronos_texture.ktx", 512, iKtx) && iKtx.valid &&
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\source_engine.vtf", 512, iVtf) && iVtf.valid &&
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\suckless_image.ff", 512, iFf) && iFf.valid &&
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\astronomy_observation.fits", 512, iFits) && iFits.valid;

        LoadedMesh3D mAmf, mX3d, mWrl, mScad, mPcd, mXyz;
        bool okNext6Mesh =
            Model3DViewer::InspectMeshFile(tdDir + L"\\additive_tetrahedron.amf", mAmf) && mAmf.loadedOk && !mAmf.tris.empty() &&
            Model3DViewer::InspectMeshFile(tdDir + L"\\web3d_pyramid.x3d", mX3d) && mX3d.loadedOk && !mX3d.tris.empty() &&
            Model3DViewer::InspectMeshFile(tdDir + L"\\virtual_reality.wrl", mWrl) && mWrl.loadedOk && !mWrl.tris.empty() &&
            Model3DViewer::InspectMeshFile(tdDir + L"\\parametric_bracket.scad", mScad) && mScad.loadedOk && !mScad.tris.empty() &&
            Model3DViewer::InspectMeshFile(tdDir + L"\\lidar_scan.pcd", mPcd) && mPcd.loadedOk && !mPcd.tris.empty() &&
            Model3DViewer::InspectMeshFile(tdDir + L"\\molecule_methane.xyz", mXyz) && mXyz.loadedOk && !mXyz.tris.empty();

        ParsedEdaBoard eAsc, eDsn, eD356, eHex, eSrec, eCir;
        bool okNext6Eda =
            EdaViewer::InspectEdaFile(tdDir + L"\\ltspice_filter.asc", eAsc) && eAsc.valid && !eAsc.traces.empty() &&
            EdaViewer::InspectEdaFile(tdDir + L"\\specctra_board.dsn", eDsn) && eDsn.valid && !eDsn.traces.empty() &&
            EdaViewer::InspectEdaFile(tdDir + L"\\bareboard_test.d356", eD356) && eD356.valid && !eD356.pads.empty() &&
            EdaViewer::InspectEdaFile(tdDir + L"\\firmware_cortexm.hex", eHex) && eHex.valid && !eHex.traces.empty() &&
            EdaViewer::InspectEdaFile(tdDir + L"\\bootloader_image.srec", eSrec) && eSrec.valid && !eSrec.traces.empty() &&
            EdaViewer::InspectEdaFile(tdDir + L"\\rlc_filter.cir", eCir) && eCir.valid && !eCir.components.empty();

        ParsedOfficeDocument dParquet, dAvro, dBson, dIcs, dVcf, dSrt, dVtt, dAss, dGpx, dKml;
        bool okNext10Doc =
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\telemetry_columnar.parquet", dParquet) && dParquet.valid && !dParquet.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\device_events.avro", dAvro) && dAvro.valid && !dAvro.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\config_document.bson", dBson) && dBson.valid && !dBson.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\engineering_schedule.ics", dIcs) && dIcs.valid && !dIcs.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\contact_card.vcf", dVcf) && dVcf.valid && !dVcf.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\video_captions.srt", dSrt) && dSrt.valid && !dSrt.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\stream_subtitles.vtt", dVtt) && dVtt.valid && !dVtt.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\styled_subtitles.ass", dAss) && dAss.valid && !dAss.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\gps_telemetry_track.gpx", dGpx) && dGpx.valid && !dGpx.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\geographic_placemarks.kml", dKml) && dKml.valid && !dKml.sheets.empty();

        tc.Record(okNext8Img && okNext6Mesh && okNext6Eda && okNext10Doc,
            L"Stage12.Test11_Next30FileFormats_And_TestData",
            L"IMG8(pam,pfm,sgi,ras,ktx,vtf,ff,fits=" + std::to_wstring(okNext8Img) +
            L") MESH6(amf,x3d,wrl,scad,pcd,xyz=" + std::to_wstring(okNext6Mesh) +
            L") EDA6(asc,dsn,d356,hex,srec,cir=" + std::to_wstring(okNext6Eda) +
            L") DATA10(parquet,avro,bson,ics,vcf,srt,vtt,ass,gpx,kml=" + std::to_wstring(okNext10Doc) + L")");

        // 14. Test12: Next 50 File Formats (12 Image + 12 3D/CAD/GIS + 8 EDA/IC/RF + 18 Data/Audio/Binary in src/formats/ + 50 samples in testdata/)
        ExtendedImageInfo iPkm, iAstc, iPvr, iIlbm, iTim, iWbmp, iBdf, iPsf, iY4m, iAni, iGpl, iDcm;
        bool ok50Img =
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\sample.pkm", 512, iPkm) && iPkm.valid &&
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\sample.astc", 512, iAstc) && iAstc.valid &&
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\sample.pvr", 512, iPvr) && iPvr.valid &&
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\sample.ilbm", 512, iIlbm) && iIlbm.valid &&
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\sample.tim", 512, iTim) && iTim.valid &&
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\sample.wbmp", 512, iWbmp) && iWbmp.valid &&
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\sample.bdf", 512, iBdf) && iBdf.valid &&
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\sample.psf", 512, iPsf) && iPsf.valid &&
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\sample.y4m", 512, iY4m) && iY4m.valid &&
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\sample.ani", 512, iAni) && iAni.valid &&
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\sample.gpl", 512, iGpl) && iGpl.valid &&
            ImageFormatLoader::DecodeImageFile(tdDir + L"\\sample.dcm", 512, iDcm) && iDcm.valid;

        LoadedMesh3D mStep, mIges, mGcode, mPdb, mMol, mMsh, mBvh, mSmd, mDem, mHgt, mLas, mVox;
        bool ok50Mesh =
            Model3DViewer::InspectMeshFile(tdDir + L"\\sample.step", mStep) && mStep.loadedOk && !mStep.tris.empty() &&
            Model3DViewer::InspectMeshFile(tdDir + L"\\sample.iges", mIges) && mIges.loadedOk && !mIges.tris.empty() &&
            Model3DViewer::InspectMeshFile(tdDir + L"\\sample.gcode", mGcode) && mGcode.loadedOk && !mGcode.tris.empty() &&
            Model3DViewer::InspectMeshFile(tdDir + L"\\sample.pdb", mPdb) && mPdb.loadedOk && !mPdb.tris.empty() &&
            Model3DViewer::InspectMeshFile(tdDir + L"\\sample.mol", mMol) && mMol.loadedOk && !mMol.tris.empty() &&
            Model3DViewer::InspectMeshFile(tdDir + L"\\sample.msh", mMsh) && mMsh.loadedOk && !mMsh.tris.empty() &&
            Model3DViewer::InspectMeshFile(tdDir + L"\\sample.bvh", mBvh) && mBvh.loadedOk && !mBvh.tris.empty() &&
            Model3DViewer::InspectMeshFile(tdDir + L"\\sample.smd", mSmd) && mSmd.loadedOk && !mSmd.tris.empty() &&
            Model3DViewer::InspectMeshFile(tdDir + L"\\sample.dem", mDem) && mDem.loadedOk && !mDem.tris.empty() &&
            Model3DViewer::InspectMeshFile(tdDir + L"\\sample.hgt", mHgt) && mHgt.loadedOk && !mHgt.tris.empty() &&
            Model3DViewer::InspectMeshFile(tdDir + L"\\sample.las", mLas) && mLas.loadedOk && !mLas.tris.empty() &&
            Model3DViewer::InspectMeshFile(tdDir + L"\\sample.vox", mVox) && mVox.loadedOk && !mVox.tris.empty();

        ParsedEdaBoard eHpgl, eVcd, eS2p, eLef, eDef, eGds, eBsdl, eSvd;
        bool ok50Eda =
            EdaViewer::InspectEdaFile(tdDir + L"\\sample.hpgl", eHpgl) && eHpgl.valid && !eHpgl.traces.empty() &&
            EdaViewer::InspectEdaFile(tdDir + L"\\sample.vcd", eVcd) && eVcd.valid && !eVcd.traces.empty() &&
            EdaViewer::InspectEdaFile(tdDir + L"\\sample.s2p", eS2p) && eS2p.valid && !eS2p.traces.empty() &&
            EdaViewer::InspectEdaFile(tdDir + L"\\sample.lef", eLef) && eLef.valid && !eLef.pads.empty() &&
            EdaViewer::InspectEdaFile(tdDir + L"\\sample.def", eDef) && eDef.valid && !eDef.components.empty() &&
            EdaViewer::InspectEdaFile(tdDir + L"\\sample.gds", eGds) && eGds.valid && !eGds.traces.empty() &&
            EdaViewer::InspectEdaFile(tdDir + L"\\sample.bsdl", eBsdl) && eBsdl.valid && !eBsdl.pads.empty() &&
            EdaViewer::InspectEdaFile(tdDir + L"\\sample.svd", eSvd) && eSvd.valid && !eSvd.components.empty();

        ParsedOfficeDocument dGeo, dOsm, dTcx, dBib, dRis, dArff, dMtx, dNdj, dHar, dPcap, dTor, dCue, dM3u, dMid, dWav, dEdf, dElf, dWasm;
        bool ok50Doc =
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\sample.geojson", dGeo) && dGeo.valid && !dGeo.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\sample.osm", dOsm) && dOsm.valid && !dOsm.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\sample.tcx", dTcx) && dTcx.valid && !dTcx.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\sample.bib", dBib) && dBib.valid && !dBib.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\sample.ris", dRis) && dRis.valid && !dRis.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\sample.arff", dArff) && dArff.valid && !dArff.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\sample.mtx", dMtx) && dMtx.valid && !dMtx.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\sample.ndjson", dNdj) && dNdj.valid && !dNdj.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\sample.har", dHar) && dHar.valid && !dHar.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\sample.pcap", dPcap) && dPcap.valid && !dPcap.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\sample.torrent", dTor) && dTor.valid && !dTor.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\sample.cue", dCue) && dCue.valid && !dCue.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\sample.m3u8", dM3u) && dM3u.valid && !dM3u.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\sample.mid", dMid) && dMid.valid && !dMid.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\sample.wav", dWav) && dWav.valid && !dWav.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\sample.edf", dEdf) && dEdf.valid && !dEdf.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\sample.elf", dElf) && dElf.valid && !dElf.sheets.empty() &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\sample.wasm", dWasm) && dWasm.valid && !dWasm.sheets.empty();

        ParsedOfficeDocument dNmea, dIgc, dFlac, dAiff;
        bool okGpsMap =
            dGpx.hasGeoTrack && dGpx.geoPoints.size() >= 2 && dGpx.totalDistanceKm > 0.0 &&
            dKml.hasGeoTrack && dKml.geoPoints.size() >= 2 &&
            dGeo.hasGeoTrack && dGeo.geoPoints.size() >= 2 &&
            dOsm.hasGeoTrack && dOsm.geoPoints.size() >= 2 &&
            dTcx.hasGeoTrack && dTcx.geoPoints.size() >= 2 &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\sample.nmea", dNmea) && dNmea.hasGeoTrack && dNmea.geoPoints.size() >= 4 &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\sample.igc", dIgc) && dIgc.hasGeoTrack && dIgc.geoPoints.size() >= 4 &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\sample.flac", dFlac) && dFlac.valid &&
            SpreadsheetDocViewer::InspectOfficeFile(tdDir + L"\\sample.aiff", dAiff) && dAiff.valid;

        tc.Record(ok50Img && ok50Mesh && ok50Eda && ok50Doc && okGpsMap,
            L"Stage12.Test12_Next50FileFormats_And_TestData",
            L"IMG12=" + std::to_wstring(ok50Img) +
            L" MESH12=" + std::to_wstring(ok50Mesh) +
            L" EDA8=" + std::to_wstring(ok50Eda) +
            L" DOC18=" + std::to_wstring(ok50Doc));

        // 15. Test13: 100 New File Formats across Image, Archive, 3D/BIM, EDA/CAN/SPD & Binary/AI/Geo/Media
        {
            // A. ImageFormatLoader (EXR, KTX2, Aseprite, ICNS, JXL, BLP2, DPX, ACO, ASE, Cube 3D LUT, IES, TTF)
            ExtendedImageInfo iExr, iKtx2, iAse, iIcns, iJxl, iBlp, iDpx, iAco, iAsePal, iCube, iIes, iTtf;
            auto u16le = [](std::vector<uint8_t>& b, uint16_t v) { b.push_back(v & 0xFFu); b.push_back((v >> 8) & 0xFFu); };
            auto u32le = [](std::vector<uint8_t>& b, uint32_t v) {
                b.push_back(v & 0xFFu); b.push_back((v >> 8) & 0xFFu);
                b.push_back((v >> 16) & 0xFFu); b.push_back((v >> 24) & 0xFFu);
            };
            auto u64le = [&](std::vector<uint8_t>& b, uint64_t v) { u32le(b, static_cast<uint32_t>(v)); u32le(b, static_cast<uint32_t>(v >> 32)); };
            auto u32be = [](std::vector<uint8_t>& b, uint32_t v) {
                b.push_back((v >> 24) & 0xFFu); b.push_back((v >> 16) & 0xFFu);
                b.push_back((v >> 8) & 0xFFu);  b.push_back(v & 0xFFu);
            };

            // 1. Valid uncompressed 2x2 HALF OpenEXR scanline image
            std::vector<uint8_t> exrBytes = { 0x76, 0x2F, 0x31, 0x01, 0x02, 0x00, 0x00, 0x00 };
            auto exrAttr = [&](const char* nm, const char* tp, const std::vector<uint8_t>& val) {
                exrBytes.insert(exrBytes.end(), nm, nm + std::strlen(nm) + 1);
                exrBytes.insert(exrBytes.end(), tp, tp + std::strlen(tp) + 1);
                u32le(exrBytes, static_cast<uint32_t>(val.size()));
                exrBytes.insert(exrBytes.end(), val.begin(), val.end());
            };
            std::vector<uint8_t> exrCh;
            for (const char* cn : { "B", "G", "R" }) {
                exrCh.insert(exrCh.end(), cn, cn + 2);
                u32le(exrCh, 1); u32le(exrCh, 0); u32le(exrCh, 1); u32le(exrCh, 1);
            }
            exrCh.push_back(0);
            exrAttr("channels", "chlist", exrCh);
            exrAttr("compression", "compression", { 0 }); // NO_COMPRESSION
            std::vector<uint8_t> exrBox; u32le(exrBox, 0); u32le(exrBox, 0); u32le(exrBox, 1); u32le(exrBox, 1);
            exrAttr("dataWindow", "box2i", exrBox);
            exrAttr("displayWindow", "box2i", exrBox);
            exrBytes.push_back(0); // end of header
            size_t exrTbl = exrBytes.size();
            u64le(exrBytes, 0); u64le(exrBytes, 0);
            for (uint32_t y = 0; y < 2; ++y) {
                uint64_t off = exrBytes.size();
                std::memcpy(exrBytes.data() + exrTbl + y * 8, &off, 8);
                u32le(exrBytes, y);
                u32le(exrBytes, 12); // 3 channels * 2 pixels * 2 bytes
                for (int k = 0; k < 6; ++k) u16le(exrBytes, 0x3C00u); // 1.0f in IEEE half
            }

            // 2. Valid 4x4 RGBA8 uncompressed KTX2 image
            std::vector<uint8_t> ktx2Bytes = { 0xAB, 'K', 'T', 'X', ' ', '2', '0', 0xBB, 0x0D, 0x0A, 0x1A, 0x0A };
            u32le(ktx2Bytes, 37); // VK_FORMAT_R8G8B8A8_UNORM
            u32le(ktx2Bytes, 1);  // typeSize
            u32le(ktx2Bytes, 4);  // width
            u32le(ktx2Bytes, 4);  // height
            u32le(ktx2Bytes, 0); u32le(ktx2Bytes, 0); u32le(ktx2Bytes, 1); u32le(ktx2Bytes, 1); u32le(ktx2Bytes, 0);
            ktx2Bytes.resize(80, 0);
            u64le(ktx2Bytes, 104); u64le(ktx2Bytes, 64); u64le(ktx2Bytes, 64);
            ktx2Bytes.insert(ktx2Bytes.end(), 64, 200);

            // 3. Valid Aseprite 4x4 32-bit sprite with 1 frame & raw Cel chunk (0x2005)
            std::vector<uint8_t> aseBytes(128, 0);
            aseBytes[4] = 0xE0; aseBytes[5] = 0xA5; aseBytes[6] = 1; aseBytes[8] = 4; aseBytes[10] = 4; aseBytes[12] = 32;
            uint32_t celChunkSz = 6 + 20 + 4 * 4 * 4;
            uint32_t frameBytes = 16 + celChunkSz;
            u32le(aseBytes, frameBytes); u16le(aseBytes, 0xF1FAu); u16le(aseBytes, 1);
            u16le(aseBytes, 100); u16le(aseBytes, 0); u32le(aseBytes, 1);
            u32le(aseBytes, celChunkSz); u16le(aseBytes, 0x2005u);
            u16le(aseBytes, 0); u16le(aseBytes, 0); u16le(aseBytes, 0); aseBytes.push_back(255);
            u16le(aseBytes, 0); aseBytes.insert(aseBytes.end(), 7, 0);
            u16le(aseBytes, 4); u16le(aseBytes, 4);
            aseBytes.insert(aseBytes.end(), 64, 220);
            uint32_t aseTotal = static_cast<uint32_t>(aseBytes.size());
            std::memcpy(aseBytes.data(), &aseTotal, 4);

            // 4. Valid Apple ICNS with 16x16 'is32' PackBits RGB RLE
            std::vector<uint8_t> icnsBytes = { 'i','c','n','s', 0,0,0,0, 'i','s','3','2', 0,0,0,20 };
            for (int ch = 0; ch < 6; ++ch) { icnsBytes.push_back(128 + 125); icnsBytes.push_back(static_cast<uint8_t>(60 + ch * 30)); }
            uint32_t icnsLen = static_cast<uint32_t>(icnsBytes.size());
            icnsBytes[7] = static_cast<uint8_t>(icnsLen);

            // 5. Valid JPEG XL naked Modular lossless 4x4 RGB codestream (ISO/IEC 18181-1)
            std::vector<uint8_t> jxlBytes = []() {
                struct LsbW {
                    std::vector<uint8_t> b; uint32_t cur = 0, used = 0;
                    void Put(uint32_t v, uint32_t n) {
                        for (uint32_t i = 0; i < n; ++i) {
                            cur |= (((v >> i) & 1u) << used);
                            if (++used == 8u) { b.push_back(static_cast<uint8_t>(cur)); cur = 0; used = 0; }
                        }
                    }
                    void Align() { if (used > 0u) { b.push_back(static_cast<uint8_t>(cur)); cur = 0; used = 0; } }
                } lf, cs;
                lf.Put(1u, 1u); lf.Put(0u, 1u); lf.Put(0u, 1u); lf.Put(1u, 1u); lf.Put(0u, 2u); // LfGlobal defaults, 0 transforms
                lf.Put(0u, 1u); lf.Put(1u, 1u); lf.Put(0u, 2u); lf.Put(1u, 1u); // MA tree: 1 cluster, prefix
                lf.Put(4u, 4u); lf.Put(0u, 3u); lf.Put(0u, 3u); lf.Put(0u, 1u); // Zero predictor single-leaf
                lf.Put(0u, 1u); lf.Put(1u, 1u); lf.Put(0u, 4u); // Local hist: prefix, splitExp=0
                lf.Put(1u, 1u); lf.Put(3u, 4u); lf.Put(7u, 3u); lf.Put(0u, 2u); // alphaSize=16, complex prefix
                lf.Put(0u, 2u); lf.Put(0u, 2u); lf.Put(0u, 2u); lf.Put(7u, 4u); lf.Put(7u, 4u); lf.Put(0xFFFFu, 16u);
                const int32_t chVal[3] = { 210, 95, 45 };
                for (int c = 0; c < 3; ++c) {
                    uint32_t u = static_cast<uint32_t>(2 * chVal[c]);
                    uint32_t k = 0u; while ((1u << (k + 1u)) <= u) ++k;
                    uint32_t tok = 1u + k, rev = 0u;
                    for (uint32_t bi = 0; bi < 4u; ++bi) rev = (rev << 1u) | ((tok >> bi) & 1u);
                    for (int px = 0; px < 16; ++px) { lf.Put(rev, 4u); lf.Put(u & ((1u << k) - 1u), k); }
                }
                lf.Align();
                cs.Put(0xFFu, 8u); cs.Put(0x0Au, 8u);
                cs.Put(0u, 1u); cs.Put(0u, 2u); cs.Put(3u, 9u); cs.Put(0u, 3u); cs.Put(0u, 2u); cs.Put(3u, 9u); // 4x4
                cs.Put(0u, 1u); cs.Put(0u, 1u); cs.Put(0u, 1u); cs.Put(0u, 2u); cs.Put(1u, 1u); cs.Put(0u, 2u);
                cs.Put(0u, 1u); cs.Put(1u, 1u); cs.Put(0u, 2u); cs.Put(1u, 1u); cs.Align();
                cs.Put(0u, 1u); cs.Put(0u, 2u); cs.Put(1u, 1u); cs.Put(0u, 2u); cs.Put(0u, 1u); cs.Put(0u, 2u);
                cs.Put(1u, 2u); cs.Put(0u, 2u); cs.Put(0u, 1u); cs.Put(0u, 2u); cs.Put(1u, 1u); cs.Put(0u, 2u);
                cs.Put(1u, 1u); cs.Put(0u, 2u); cs.Align();
                cs.Put(0u, 1u); cs.Put(0u, 2u); cs.Put(static_cast<uint32_t>(lf.b.size()), 10u); cs.Align();
                cs.b.insert(cs.b.end(), lf.b.begin(), lf.b.end());
                return cs.b;
            }();

            // 6. Valid Blizzard BLP2 4x4 uncompressed BGRA (encoding=3)
            std::vector<uint8_t> blpBytes(148 + 64, 0);
            std::memcpy(blpBytes.data(), "BLP2", 4);
            blpBytes[4] = 1; blpBytes[8] = 3; blpBytes[9] = 8; blpBytes[12] = 4; blpBytes[16] = 4;
            uint32_t blpOff = 148, blpLen = 64;
            std::memcpy(blpBytes.data() + 20, &blpOff, 4);
            std::memcpy(blpBytes.data() + 84, &blpLen, 4);
            std::memset(blpBytes.data() + 148, 180, 64);

            // 7. Valid SMPTE DPX 4x4 frame ("SDPX", dataOff=2048 BE, one 10-bit RGB method-A element)
            std::vector<uint8_t> dpxBytes(2048 + 64, 120);
            std::memcpy(dpxBytes.data(), "SDPX", 4);
            dpxBytes[4] = 0; dpxBytes[5] = 0; dpxBytes[6] = 0x08; dpxBytes[7] = 0x00;
            dpxBytes[768] = 0; dpxBytes[769] = 0;                                     // orientation
            dpxBytes[770] = 0; dpxBytes[771] = 1;                                     // 1 image element
            dpxBytes[772] = 0; dpxBytes[773] = 0; dpxBytes[774] = 0; dpxBytes[775] = 4;
            dpxBytes[776] = 0; dpxBytes[777] = 0; dpxBytes[778] = 0; dpxBytes[779] = 4;
            std::memset(dpxBytes.data() + 780, 0, 4);                                 // unsigned data
            dpxBytes[800] = 50; dpxBytes[801] = 2; dpxBytes[803] = 10;                // RGB, linear, 10 bits
            dpxBytes[804] = 0; dpxBytes[805] = 1; dpxBytes[806] = 0; dpxBytes[807] = 0; // method A, not RLE
            dpxBytes[808] = 0; dpxBytes[809] = 0; dpxBytes[810] = 0x08; dpxBytes[811] = 0x00; // data at 2048

            const uint8_t acoBytes[14] = { 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0xFF, 0x00, 0x80, 0x00, 0x40, 0x00, 0x00, 0x00 };
            const uint8_t asePalBytes[40] = {
                'A','S','E','F', 0,1,0,0, 0,0,0,1,
                0,1, 0,0,0,22, 0,1, 0,0,
                'R','G','B',' ', 0x3F,0x80,0x00,0x00, 0x3F,0x00,0x00,0x00, 0x00,0x00,0x00,0x00, 0x00,0x00
            };
            const char* cubeStr = "TITLE \"Test\"\nLUT_3D_SIZE 2\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n";
            const char* iesStr  = "IESNA:LM-63-2002\nTILT=NONE\n1 1000 1 3 1 1 2 0.5 0.5 0.1\n1 1 15\n0 45 90\n0\n1200 750 120\n";

            std::vector<uint8_t> ttfBytes;
            wchar_t winDir[MAX_PATH] = {};
            if (GetWindowsDirectoryW(winDir, MAX_PATH) > 0) {
                PathUtils::ReadFileBytes(std::wstring(winDir) + L"\\Fonts\\arial.ttf", 8 * 1024 * 1024, ttfBytes);
                if (ttfBytes.empty()) {
                    PathUtils::ReadFileBytes(std::wstring(winDir) + L"\\Fonts\\segoeui.ttf", 8 * 1024 * 1024, ttfBytes);
                }
            }
#ifndef _WIN32
            if (ttfBytes.empty()) {
                static const wchar_t* kLinuxTestFonts[] = {
                    L"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                    L"/usr/share/fonts/dejavu/DejaVuSans.ttf",
                    L"/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
                    L"/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
                    L"/usr/share/fonts/truetype/ubuntu/Ubuntu-R.ttf",
                    L"/usr/share/fonts/TTF/DejaVuSans.ttf"
                };
                for (const wchar_t* fp : kLinuxTestFonts) {
                    if (PathUtils::ReadFileBytes(fp, 8 * 1024 * 1024, ttfBytes) && !ttfBytes.empty()) break;
                }
            }
#endif
            (void)u32be;

            bool okExtImg =
                ImageFormatLoader::DecodeImageMemory(exrBytes.data(), exrBytes.size(), L".exr", 256, iExr) && iExr.valid &&
                ImageFormatLoader::DecodeImageMemory(ktx2Bytes.data(), ktx2Bytes.size(), L".ktx2", 256, iKtx2) && iKtx2.valid &&
                ImageFormatLoader::DecodeImageMemory(aseBytes.data(), aseBytes.size(), L".aseprite", 256, iAse) && iAse.valid &&
                ImageFormatLoader::DecodeImageMemory(icnsBytes.data(), icnsBytes.size(), L".icns", 256, iIcns) && iIcns.valid &&
                ImageFormatLoader::DecodeImageMemory(jxlBytes.data(), jxlBytes.size(), L".jxl", 256, iJxl) && iJxl.valid &&
                ImageFormatLoader::DecodeImageMemory(blpBytes.data(), blpBytes.size(), L".blp", 256, iBlp) && iBlp.valid &&
                ImageFormatLoader::DecodeImageMemory(dpxBytes.data(), dpxBytes.size(), L".dpx", 256, iDpx) && iDpx.valid &&
                ImageFormatLoader::DecodeImageMemory(acoBytes, sizeof(acoBytes), L".aco", 256, iAco) && iAco.valid &&
                ImageFormatLoader::DecodeImageMemory(asePalBytes, sizeof(asePalBytes), L".ase", 256, iAsePal) && iAsePal.valid &&
                ImageFormatLoader::DecodeImageMemory(reinterpret_cast<const uint8_t*>(cubeStr), std::strlen(cubeStr), L".cube", 256, iCube) && iCube.valid &&
                ImageFormatLoader::DecodeImageMemory(reinterpret_cast<const uint8_t*>(iesStr), std::strlen(iesStr), L".ies", 256, iIes) && iIes.valid &&
                !ttfBytes.empty() && ImageFormatLoader::DecodeImageMemory(ttfBytes.data(), ttfBytes.size(), L".ttf", 256, iTtf) && iTtf.valid;

            // B. ArchiveExplorer (PAK, WAD, ASAR, ZST + Universal Stored-Slice Extraction)
            CreateDirectoryW(fmtDir.c_str(), nullptr);
            std::wstring pakPath = fmtDir + L"\\test100.pak";
            std::vector<uint8_t> pakBuf(12 + 64 + 8, 0);
            std::memcpy(pakBuf.data(), "PACK", 4);
            uint32_t pakDirOff = 20, pakDirLen = 64;
            std::memcpy(pakBuf.data() + 4, &pakDirOff, 4);
            std::memcpy(pakBuf.data() + 8, &pakDirLen, 4);
            std::memcpy(pakBuf.data() + 12, "HELLO123", 8);
            std::memcpy(pakBuf.data() + 20, "maps/e1m1.bsp", 13);
            uint32_t fOff = 12, fLen = 8;
            std::memcpy(pakBuf.data() + 20 + 56, &fOff, 4);
            std::memcpy(pakBuf.data() + 20 + 60, &fLen, 4);
            PathUtils::WriteFileBytes(pakPath, pakBuf.data(), pakBuf.size());

            std::wstring wadPath = fmtDir + L"\\test100.wad";
            std::vector<uint8_t> wadBuf(12 + 4 + 16, 0);
            std::memcpy(wadBuf.data(), "IWAD", 4);
            uint32_t wadNum = 1, wadTblOff = 16, lumpPos = 12, lumpSz = 4;
            std::memcpy(wadBuf.data() + 4, &wadNum, 4);
            std::memcpy(wadBuf.data() + 8, &wadTblOff, 4);
            std::memcpy(wadBuf.data() + 12, "DOOM", 4);
            std::memcpy(wadBuf.data() + 16, &lumpPos, 4);
            std::memcpy(wadBuf.data() + 20, &lumpSz, 4);
            std::memcpy(wadBuf.data() + 24, "PLAYPAL\0", 8);
            PathUtils::WriteFileBytes(wadPath, wadBuf.data(), wadBuf.size());

            ArchiveSummaryInfo pakInfo, wadInfo;
            std::vector<uint8_t> pakExtracted, wadExtracted;
            bool okExtArc =
                ArchiveExplorer::InspectArchiveFile(pakPath, pakInfo) && pakInfo.valid && pakInfo.entries.size() == 1 &&
                ArchiveExplorer::ExtractSingleEntryToMemory(pakPath, L"maps/e1m1.bsp", pakExtracted) &&
                pakExtracted.size() == 8 && std::memcmp(pakExtracted.data(), "HELLO123", 8) == 0 &&
                ArchiveExplorer::InspectArchiveFile(wadPath, wadInfo) && wadInfo.valid && wadInfo.entries.size() == 1 &&
                ArchiveExplorer::ExtractSingleEntryToMemory(wadPath, L"PLAYPAL.lmp", wadExtracted) &&
                wadExtracted.size() == 4 && std::memcmp(wadExtracted.data(), "DOOM", 4) == 0;
            DeleteFileW(pakPath.c_str());
            DeleteFileW(wadPath.c_str());

            // C. Model3DViewer (.ifc, .usda, .gltf with embedded base64 buffer)
            std::wstring ifcPath = fmtDir + L"\\test100.ifc";
            const char* ifcTxt = "ISO-10303-21;\nDATA;\n#1=IFCCARTESIANPOINT((0.,0.,0.));\n#2=IFCCARTESIANPOINT((10.,0.,0.));\n#3=IFCCARTESIANPOINT((10.,10.,5.));\n#4=IFCPOLYLOOP((#1,#2,#3));\nENDSEC;\n";
            PathUtils::WriteFileBytes(ifcPath, ifcTxt, std::strlen(ifcTxt));
            std::wstring usdaPath = fmtDir + L"\\test100.usda";
            const char* usdaTxt = "#usda 1.0\ndef Mesh \"Cube\" {\n point3f[] points = [(0,0,0), (1,0,0), (1,1,0), (0,1,0)]\n int[] faceVertexCounts = [4]\n int[] faceVertexIndices = [0, 1, 2, 3]\n}\n";
            PathUtils::WriteFileBytes(usdaPath, usdaTxt, std::strlen(usdaTxt));
            LoadedMesh3D mIfc, mUsda;
            bool okExtMesh =
                Model3DViewer::InspectMeshFile(ifcPath, mIfc) && mIfc.loadedOk && !mIfc.tris.empty() &&
                Model3DViewer::InspectMeshFile(usdaPath, mUsda) && mUsda.loadedOk && mUsda.tris.size() == 2;
            DeleteFileW(ifcPath.c_str());
            DeleteFileW(usdaPath.c_str());

            // D. EdaViewer (.dbc, .spd 3D DIMM, .edid, CAN .asc)
            std::wstring dbcPath = fmtDir + L"\\test100.dbc";
            const char* dbcTxt = "VERSION \"\"\nBO_ 256 EngineData: 8 ECU1\n SG_ RPM : 0|16@1+ (0.25,0) [0|8000] \"rpm\" Vector__XXX\n";
            PathUtils::WriteFileBytes(dbcPath, dbcTxt, std::strlen(dbcTxt));
            std::wstring spdPath = fmtDir + L"\\test100.spd";
            std::vector<uint8_t> spdBuf(512, 0);
            spdBuf[2] = 0x12; // DDR5
            spdBuf[4] = 0x04;
            PathUtils::WriteFileBytes(spdPath, spdBuf.data(), spdBuf.size());
            std::wstring canAscPath = fmtDir + L"\\test100_can.asc";
            const char* canAscTxt = "date Mon Nov 10 02:00:00 2026\nbase hex timestamps absolute\n0.001000 1 100 Rx d 8 11 22 33 44 55 66 77 88\n";
            PathUtils::WriteFileBytes(canAscPath, canAscTxt, std::strlen(canAscTxt));
            ParsedEdaBoard eDbc, eSpd, eCanAsc;
            bool okExtEda =
                EdaViewer::InspectEdaFile(dbcPath, eDbc) && eDbc.valid && !eDbc.components.empty() &&
                EdaViewer::InspectEdaFile(spdPath, eSpd) && eSpd.valid && eSpd.components.size() >= 8 &&
                EdaViewer::InspectEdaFile(canAscPath, eCanAsc) && eCanAsc.valid && !eCanAsc.traces.empty();
            DeleteFileW(dbcPath.c_str());
            DeleteFileW(spdPath.c_str());
            DeleteFileW(canAscPath.c_str());

            // E. SpreadsheetDocViewer (.exe PE, .uf2, .npy, .ipynb, .shp GeoTrack, .eml, .mp3 ID3v2)
            std::wstring uf2Path = fmtDir + L"\\test100.uf2";
            std::vector<uint8_t> uf2Buf(512, 0);
            std::memcpy(uf2Buf.data(), "UF2\n", 4);
            PathUtils::WriteFileBytes(uf2Path, uf2Buf.data(), uf2Buf.size());

            std::wstring npyPath = fmtDir + L"\\test100.npy";
            std::vector<uint8_t> npyBuf = { 0x93,'N','U','M','P','Y', 1, 0, 16, 0, '{','\'','d','e','s','c','r','\'',':','\'','<','f','4','\'','}',' ', 0,0,0x80,0x3F };
            PathUtils::WriteFileBytes(npyPath, npyBuf.data(), npyBuf.size());

            std::wstring shpPath = fmtDir + L"\\test100.shp";
            std::vector<uint8_t> shpBuf(100, 0);
            shpBuf[0] = 0x00; shpBuf[1] = 0x00; shpBuf[2] = 0x27; shpBuf[3] = 0x0A; // 9994 BE
            double minX = 20.9, minY = 52.1, maxX = 21.1, maxY = 52.3;
            std::memcpy(shpBuf.data() + 36, &minX, 8);
            std::memcpy(shpBuf.data() + 44, &minY, 8);
            std::memcpy(shpBuf.data() + 52, &maxX, 8);
            std::memcpy(shpBuf.data() + 60, &maxY, 8);
            PathUtils::WriteFileBytes(shpPath, shpBuf.data(), shpBuf.size());

            std::wstring ipynbPath = fmtDir + L"\\test100.ipynb";
            const char* ipynbTxt = "{\"nbformat\":4,\"nbformat_minor\":5,\"cells\":[{\"cell_type\":\"code\",\"source\":[\"import torch\\n\"]}]}";
            PathUtils::WriteFileBytes(ipynbPath, ipynbTxt, std::strlen(ipynbTxt));

            std::wstring emlPath = fmtDir + L"\\test100.eml";
            const char* emlTxt = "From: alice@example.com\r\nTo: bob@example.com\r\nSubject: Explorer2 Test\r\n\r\nHello from EML parser!\r\n";
            PathUtils::WriteFileBytes(emlPath, emlTxt, std::strlen(emlTxt));

            ParsedOfficeDocument dUf2, dNpy, dShp, dIpynb, dEml, dExe;
            bool okExtDoc =
                SpreadsheetDocViewer::InspectOfficeFile(uf2Path, dUf2) && dUf2.valid && !dUf2.sheets.empty() &&
                SpreadsheetDocViewer::InspectOfficeFile(npyPath, dNpy) && dNpy.valid && !dNpy.sheets.empty() &&
                SpreadsheetDocViewer::InspectOfficeFile(shpPath, dShp) && dShp.valid && dShp.hasGeoTrack &&
                SpreadsheetDocViewer::InspectOfficeFile(ipynbPath, dIpynb) && dIpynb.valid && !dIpynb.paragraphs.empty() &&
                SpreadsheetDocViewer::InspectOfficeFile(emlPath, dEml) && dEml.valid && !dEml.paragraphs.empty() &&
                SpreadsheetDocViewer::InspectOfficeFile(exePathBuf, dExe) && dExe.valid && !dExe.sheets.empty();
            DeleteFileW(uf2Path.c_str());
            DeleteFileW(npyPath.c_str());
            DeleteFileW(shpPath.c_str());
            DeleteFileW(ipynbPath.c_str());
            DeleteFileW(emlPath.c_str());
            RemoveDirectoryW(fmtDir.c_str());

            tc.Record(okExtImg && okExtArc && okExtMesh && okExtEda && okExtDoc,
                L"Stage12.Test13_CoreAndExtendedFileFormats",
                L"IMG=" + std::to_wstring(okExtImg) +
                L" ARC=" + std::to_wstring(okExtArc) +
                L" MESH=" + std::to_wstring(okExtMesh) +
                L" EDA=" + std::to_wstring(okExtEda) +
                L" DOC=" + std::to_wstring(okExtDoc));
        }

        // 16. Test14: Unreachable Localhost FTP (127.0.0.1) Fast Pre-Flight Fail, Negative Cooldown Cache & Zero Worker Storm
        {
            FtpClient::InvalidateListingCache();
            const std::wstring deadUrl = L"ftp://anonymous@127.0.0.1:65421/";

            ULONGLONG t0 = GetTickCount64();
            std::wstring errReach, errEnum;
            const bool reachOk = !FtpClient::CanReachFtpEndpoint(deadUrl, &errReach) && !errReach.empty();
            std::vector<FileEntry> deadEntries;
            const bool enumFailClean = !FtpClient::EnumerateFtpDirectory(deadUrl, true, true, Lang::PL, deadEntries, &errEnum) &&
                                       deadEntries.empty() && !errEnum.empty();
            const ULONGLONG firstMs = GetTickCount64() - t0;

            // Hammer 12 rapid calls + FileEngine / ImageCache / GitIntegration guards (must hit 0ms negative cache & skip workers)
            ULONGLONG t1 = GetTickCount64();
            bool burstOk = true;
            for (int k = 0; k < 12; ++k) {
                std::vector<FileEntry> tmp;
                if (FtpClient::EnumerateFtpDirectory(deadUrl, false, true, Lang::PL, tmp, nullptr)) {
                    burstOk = false;
                }
            }
            std::wstring tmpDl;
            const bool dlSkipOk = !FtpClient::DownloadFtpFileToTempCache(deadUrl + L"readme.txt", tmpDl) && tmpDl.empty();

            FileEngine feGuard;
            FileEntry ftpDirEntry;
            ftpDirEntry.name = L"[FTP] Dead Localhost";
            ftpDirEntry.fullPath = deadUrl;
            ftpDirEntry.normKey = PathUtils::ToLower(deadUrl);
            ftpDirEntry.isDirectory = true;
            std::vector<FileEntry> guardEntries = { ftpDirEntry };
            feGuard.RequestFolderSizes(guardEntries, false);
            const bool noFtpSizeWorker = !feGuard.IsAnyFolderSizeCalculating();

            ImageCache imgGuard;
            FolderPreviewData fpOut;
            const bool noFtpFolderPreview = !imgGuard.GetOrQueueFolderPreview(deadUrl, ftpDirEntry.normKey, fpOut);
            const bool noFtpGitRoot = GitIntegration::FindRepoRoot(deadUrl).empty();

            std::wstring missingIni = std::wstring(tmpDir) + L"e2_nonexistent_ftp_bookmarks_check.ini";
            DeleteFileW(missingIni.c_str());
            const auto defaultCustomBm = FtpClient::LoadBookmarks(missingIni);
            const bool noFakeSeededFtp = defaultCustomBm.empty();

            const ULONGLONG burstMs = GetTickCount64() - t1;
            const bool allOk = reachOk && enumFailClean && (firstMs <= 800) &&
                               burstOk && dlSkipOk && noFtpSizeWorker && noFtpFolderPreview &&
                               noFtpGitRoot && noFakeSeededFtp && (burstMs <= 400);

            tc.Record(allOk,
                L"Stage12.Test14_UnreachableLocalhostFtp_FastFail_ZeroExhaustion",
                L"firstProbeMs=" + std::to_wstring(firstMs) +
                L"ms, burst12xMs=" + std::to_wstring(burstMs) +
                L"ms, noFakeSeed=" + std::to_wstring(noFakeSeededFtp) +
                L", err=" + errReach);
        }
    }

    // Test 15: network folders by UNC path (NetShares). \\server alone is the list of its shares (read in the
    // background, never left "loading"), and the server of a \\server\share path is asked in the background, so one
    // that does not answer returns at once instead of holding the window for Windows' ~20 s wait.
    {
        using namespace NetShares;
        const bool paths =
            IsUncPath(L"\\\\nas\\share\\x") && IsUncPath(L"\\\\nas") && !IsUncPath(L"\\\\?\\C:\\x") &&
            !IsUncPath(L"\\\\.\\pipe\\p") && !IsUncPath(L"C:\\x") && !IsUncPath(L"\\\\") &&
            IsServerRoot(L"\\\\nas") && IsServerRoot(L"\\\\nas\\") && !IsServerRoot(L"\\\\nas\\share") &&
            !IsServerRoot(L"\\\\?\\C:") && IsVirtualFolder(L"\\\\nas") && !IsVirtualFolder(L"\\\\nas\\share") &&
            ServerName(L"\\\\NAS191725\\Main\\Audio") == L"NAS191725" &&
            ShareRoot(L"\\\\NAS191725\\Main\\Audio") == L"\\\\NAS191725\\Main" && ShareRoot(L"\\\\NAS191725").empty() &&
            IsNetworkPath(L"\\\\nas\\share") && !IsNetworkPath(L"C:\\Windows") && !IsNetworkPath(L"THIS_PC") &&
            CheckReachable(L"C:\\Windows", 0, Lang::EN) == Reach::Ok &&
            FileEngine::ResolveAddressInput(L"Main", L"\\\\nas") == L"\\\\nas\\Main" &&
            // "Sieć" (Network) is a place of its own, typed or clicked in the breadcrumbs of a \\server path
            IsVirtualFolder(L"NETWORK") && FileEngine::ResolveAddressInput(L"Sieć", L"C:\\") == L"NETWORK" &&
            FileEngine::ResolveAddressInput(L"network", L"C:\\") == L"NETWORK";

        // this computer's own server answers (whether or not it has a print$ share)
        const Reach local = CheckReachable(L"\\\\localhost\\print$\\x", 5000, Lang::EN);
        bool knowsLocal = false;                          // a server met is offered in the "Sieć" drop-down
        for (const auto& server : KnownServers()) {
            if (_wcsicmp(server.c_str(), L"localhost") == 0) knowsLocal = true;
        }
        // a host that cannot answer: the call comes back at once, the question goes on in the background
        const ULONGLONG t0 = GetTickCount64();
        std::wstring deadMsg;
        const Reach dead = CheckReachable(L"\\\\10.255.255.1\\share\\x", 300, Lang::EN, &deadMsg);
        const ULONGLONG deadMs = GetTickCount64() - t0;
        const ULONGLONG t1 = GetTickCount64();
        const Reach deadAgain = CheckReachable(L"\\\\10.255.255.1\\share", 0, Lang::EN);
        const ULONGLONG againMs = GetTickCount64() - t1;

        std::vector<FileEntry> shares;
        std::wstring listMsg;
        ListState ls = GetShares(L"\\\\localhost", Lang::EN, shares, &listMsg);
        for (int i = 0; i < 150 && ls == ListState::Loading; ++i) {
            Sleep(100);
            ls = GetShares(L"\\\\localhost", Lang::EN, shares, &listMsg);
        }
        bool sharesGood = true;
        for (const auto& e : shares) {
            if (!e.isDirectory || e.fullPath.rfind(L"\\\\localhost\\", 0) != 0 || e.name.empty()) sharesGood = false;
        }

        const bool good = paths && knowsLocal && local != Reach::Pending && dead != Reach::Ok && deadMs < 2000 &&
                          deadAgain != Reach::Ok && againMs < 200 && ls != ListState::Loading && sharesGood;
        auto reachName = [](Reach r) { return r == Reach::Ok ? L"ok" : r == Reach::Pending ? L"pending" : L"failed"; };
        tc.Record(good, L"Stage12.Test15_NetworkPaths_SharesAndBackgroundCheck",
                  std::wstring(L"paths=") + (paths ? L"ok" : L"BAD") + L", known servers=" + (knowsLocal ? L"ok" : L"BAD") +
                  L", localhost=" + reachName(local) +
                  L", dead host=" + reachName(dead) + L" in " + std::to_wstring(deadMs) + L" ms (again " +
                  std::to_wstring(againMs) + L" ms), \\\\localhost shares=" + std::to_wstring(shares.size()) +
                  (ls == ListState::Failed ? (L" (" + listMsg + L")") : std::wstring()));
    }
}

// ============================================================================
// STAGE 13 TESTS: Ultra-Fast CopyHandler Transfer Engine (Queue, Double-Buffer, .e2part Resume, Pause/Resume, XXH64)
// ============================================================================
// Test clean-up that does not depend on the engine under test. It uses extended-length paths so it can
// remove the long and oddly named items the delete tests create, and it removes a junction as a link
// instead of walking into it.
static void RemoveTestTreeRecursive(const std::wstring& dir) {
    const std::wstring ext = (dir.rfind(L"\\\\?\\", 0) == 0) ? dir : (L"\\\\?\\" + dir);
    WIN32_FIND_DATAW fd = {};
    HANDLE h = FindFirstFileW((ext + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            std::wstring p = ext + L"\\" + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
                    RemoveDirectoryW(p.c_str());
                } else {
                    RemoveTestTreeRecursive(p);
                }
            } else {
                SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(p.c_str());
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    SetFileAttributesW(ext.c_str(), FILE_ATTRIBUTE_NORMAL);
    RemoveDirectoryW(ext.c_str());
}

static bool FindJobSnapshot(TransferManager& tm, int jobId, TransferJobSnapshot& out) {
    for (auto& s : tm.SnapshotJobs()) {
        if (s.id == jobId) {
            out = std::move(s);
            return true;
        }
    }
    return false;
}

// Makes linkDir a junction that points at targetDir (an absolute path). No administrator rights needed.
static bool CreateTestJunction(const std::wstring& linkDir, const std::wstring& targetDir) {
    if (!CreateDirectoryW(linkDir.c_str(), nullptr)) return false;
    HANDLE h = CreateFileW(linkDir.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        RemoveDirectoryW(linkDir.c_str());
        return false;
    }

    // REPARSE_DATA_BUFFER for a mount point: 8-byte header, four 16-bit name fields, then both names
    const std::wstring subst = L"\\??\\" + targetDir;
    const std::wstring print = targetDir;
    const USHORT substBytes = static_cast<USHORT>(subst.size() * sizeof(wchar_t));
    const USHORT printBytes = static_cast<USHORT>(print.size() * sizeof(wchar_t));
    const USHORT pathBytes = static_cast<USHORT>(substBytes + sizeof(wchar_t) + printBytes + sizeof(wchar_t));

    std::vector<BYTE> buf(static_cast<size_t>(16) + pathBytes, 0);
    auto put16 = [&](size_t off, USHORT v) { memcpy(buf.data() + off, &v, sizeof(v)); };
    const DWORD tag = IO_REPARSE_TAG_MOUNT_POINT;
    memcpy(buf.data(), &tag, sizeof(tag));
    put16(4, static_cast<USHORT>(8 + pathBytes));                       // ReparseDataLength
    put16(8, 0);                                                        // SubstituteNameOffset
    put16(10, substBytes);                                              // SubstituteNameLength
    put16(12, static_cast<USHORT>(substBytes + sizeof(wchar_t)));       // PrintNameOffset
    put16(14, printBytes);                                              // PrintNameLength
    memcpy(buf.data() + 16, subst.data(), substBytes);
    memcpy(buf.data() + 16 + substBytes + sizeof(wchar_t), print.data(), printBytes);

    DWORD returned = 0;
    const BOOL ok = DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, buf.data(), static_cast<DWORD>(buf.size()),
                                    nullptr, 0, &returned, nullptr);
    CloseHandle(h);
    if (!ok) RemoveDirectoryW(linkDir.c_str());
    return ok != FALSE;
}

// Looks up one original path in the current user's Recycle Bin on that path's drive (Windows 10+ record
// layout). On success returns the bin's record file ($I...) and data file ($R...).
static bool FindRecycleBinRecord(const std::wstring& originalPath, std::wstring& outInfoFile, std::wstring& outDataFile) {
#ifndef _WIN32
    const char* xdg = std::getenv("XDG_DATA_HOME");
    const char* home = std::getenv("HOME");
    std::string trashBase;
    if (xdg && *xdg) trashBase = std::string(xdg) + "/Trash";
    else if (home && *home) trashBase = std::string(home) + "/.local/share/Trash";
    else trashBase = "/tmp/Trash-" + std::to_string(::geteuid());

    const std::wstring infoDir = PathUtils::Utf8ToWide(trashBase + "/info");
    const std::wstring filesDir = PathUtils::Utf8ToWide(trashBase + "/files");
    const std::wstring wantKey = PathUtils::NormalizePathKey(originalPath);
    wchar_t parentLong[1024] = {};
    const std::wstring parentRaw = PathUtils::GetParentPath(originalPath);
    const std::wstring parentResolved = (GetLongPathNameW(parentRaw.c_str(), parentLong, 1024) > 0)
        ? std::wstring(parentLong) : parentRaw;
    const std::wstring wantResolvedKey = PathUtils::NormalizePathKey(
        PathUtils::EnsureTrailingSlash(parentResolved) + PathUtils::GetFileName(originalPath));

    auto urlDecodeUtf8 = [](const std::string& enc) -> std::string {
        std::string out;
        out.reserve(enc.size());
        auto hexVal = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
            if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
            return -1;
        };
        for (size_t i = 0; i < enc.size(); ++i) {
            if (enc[i] == '%' && i + 2 < enc.size()) {
                const int hi = hexVal(enc[i + 1]);
                const int lo = hexVal(enc[i + 2]);
                if (hi >= 0 && lo >= 0) {
                    out.push_back(static_cast<char>((hi << 4) | lo));
                    i += 2;
                    continue;
                }
            }
            out.push_back(enc[i]);
        }
        return out;
    };

    WIN32_FIND_DATAW fd = {};
    HANDLE h = FindFirstFileW((infoDir + L"\\*.trashinfo").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool found = false;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        const std::wstring infoName = fd.cFileName;
        if (infoName.size() <= 10) continue;
        const std::wstring infoPath = infoDir + L"\\" + infoName;
        std::vector<uint8_t> raw;
        if (!PathUtils::ReadFileBytes(infoPath, 16384, raw) || raw.empty()) continue;
        const std::string text(raw.begin(), raw.end());
        size_t pos = 0;
        while (pos < text.size()) {
            size_t eol = text.find('\n', pos);
            if (eol == std::string::npos) eol = text.size();
            std::string line = text.substr(pos, eol - pos);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            pos = eol + 1;
            if (line.rfind("Path=", 0) == 0) {
                const std::wstring recW = PathUtils::Utf8ToWide(urlDecodeUtf8(line.substr(5)));
                const std::wstring recKey = PathUtils::NormalizePathKey(recW);
                if (recKey == wantKey || recKey == wantResolvedKey) {
                    const std::wstring stem = infoName.substr(0, infoName.size() - 10);
                    outInfoFile = infoPath;
                    outDataFile = filesDir + L"\\" + stem;
                    found = true;
                }
                break;
            }
        }
    } while (!found && FindNextFileW(h, &fd));
    FindClose(h);
    return found;
#else
    if (originalPath.size() < 3 || originalPath[1] != L':') return false;

    std::wstring sidStr;
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        BYTE tokenBuf[256] = {};
        DWORD len = 0;
        if (GetTokenInformation(token, TokenUser, tokenBuf, sizeof(tokenBuf), &len)) {
            LPWSTR sidText = nullptr;
            if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(tokenBuf)->User.Sid, &sidText) && sidText) {
                sidStr = sidText;
                LocalFree(sidText);
            }
        }
        CloseHandle(token);
    }
    if (sidStr.empty()) return false;

    const std::wstring binDir = originalPath.substr(0, 2) + L"\\$Recycle.Bin\\" + sidStr;
    const std::wstring wantKey = PathUtils::NormalizePathKey(originalPath);
    WIN32_FIND_DATAW fd = {};
    HANDLE h = FindFirstFileW((binDir + L"\\$I*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;

    bool found = false;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        const std::wstring infoPath = binDir + L"\\" + fd.cFileName;
        std::vector<uint8_t> raw;
        if (!PathUtils::ReadFileBytes(infoPath, 8192, raw) || raw.size() < 30) continue;
        uint64_t version = 0;
        memcpy(&version, raw.data(), sizeof(version));
        if (version != 2) continue;
        uint32_t chars = 0;
        memcpy(&chars, raw.data() + 24, sizeof(chars));
        if (chars == 0 || 28 + static_cast<size_t>(chars) * sizeof(wchar_t) > raw.size()) continue;
        std::wstring recorded(chars, L'\0');
        memcpy(recorded.data(), raw.data() + 28, static_cast<size_t>(chars) * sizeof(wchar_t));
        while (!recorded.empty() && recorded.back() == L'\0') recorded.pop_back();
        if (PathUtils::NormalizePathKey(recorded) == wantKey) {
            outInfoFile = infoPath;
            outDataFile = binDir + L"\\$R" + (fd.cFileName + 2);
            found = true;
            break;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return found;
#endif
}

// A zlib stream that stores its data in plain blocks (what FBX writers do is pack them; the reader unpacks
// both the same way)
static std::vector<uint8_t> ZlibStoredForTest(const uint8_t* data, size_t len) {
    std::vector<uint8_t> z = { 0x78, 0x01 };
    size_t pos = 0;
    do {
        const size_t chunk = std::min<size_t>(len - pos, 65535);
        const bool last = (pos + chunk == len);
        z.push_back(last ? 1 : 0);
        z.push_back(static_cast<uint8_t>(chunk & 0xFF));
        z.push_back(static_cast<uint8_t>((chunk >> 8) & 0xFF));
        z.push_back(static_cast<uint8_t>(~chunk & 0xFF));
        z.push_back(static_cast<uint8_t>((~chunk >> 8) & 0xFF));
        z.insert(z.end(), data + pos, data + pos + chunk);
        pos += chunk;
    } while (pos < len);
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < len; ++i) {
        a = (a + data[i]) % 65521;
        b = (b + a) % 65521;
    }
    const uint32_t adler = (b << 16) | a;
    for (int shift = 24; shift >= 0; shift -= 8) z.push_back(static_cast<uint8_t>((adler >> shift) & 0xFF));
    return z;
}

// Builds binary FBX files for the tests: records with their properties and children
struct FbxTestNode {
    std::string name;
    std::vector<uint8_t> props;
    uint32_t propCount = 0;
    std::vector<FbxTestNode> children;

    explicit FbxTestNode(std::string n) : name(std::move(n)) {}
    void Raw(const void* p, size_t n) {
        const uint8_t* b = static_cast<const uint8_t*>(p);
        props.insert(props.end(), b, b + n);
    }
    FbxTestNode& Text(const std::string& s) {
        props.push_back('S');
        const uint32_t n = static_cast<uint32_t>(s.size());
        Raw(&n, 4);
        Raw(s.data(), s.size());
        ++propCount;
        return *this;
    }
    FbxTestNode& Long(int64_t v) { props.push_back('L'); Raw(&v, 8); ++propCount; return *this; }
    FbxTestNode& Int(int32_t v) { props.push_back('I'); Raw(&v, 4); ++propCount; return *this; }
    FbxTestNode& Num(double v) { props.push_back('D'); Raw(&v, 8); ++propCount; return *this; }
    FbxTestNode& Array(char type, const void* data, uint32_t count, size_t elemSize, bool packed) {
        props.push_back(static_cast<uint8_t>(type));
        const uint8_t* bytes = static_cast<const uint8_t*>(data);
        std::vector<uint8_t> payload(bytes, bytes + count * elemSize);
        if (packed) payload = ZlibStoredForTest(payload.data(), payload.size());
        const uint32_t encoding = packed ? 1 : 0;
        const uint32_t len = static_cast<uint32_t>(payload.size());
        Raw(&count, 4);
        Raw(&encoding, 4);
        Raw(&len, 4);
        Raw(payload.data(), payload.size());
        ++propCount;
        return *this;
    }
    FbxTestNode& Add(FbxTestNode child) { children.push_back(std::move(child)); return *this; }
};

static void WriteFbxTestNode(std::vector<uint8_t>& out, const FbxTestNode& n, bool wide) {
    const size_t headerAt = out.size();
    const size_t headerLen = wide ? 25 : 13;
    out.resize(out.size() + headerLen, 0);
    out.insert(out.end(), n.name.begin(), n.name.end());
    out.insert(out.end(), n.props.begin(), n.props.end());
    for (const FbxTestNode& c : n.children) WriteFbxTestNode(out, c, wide);
    if (!n.children.empty()) out.resize(out.size() + headerLen, 0);     // a null record ends the children
    const uint64_t fields[3] = { out.size(), n.propCount, n.props.size() };
    for (int k = 0; k < 3; ++k) {
        if (wide) std::memcpy(out.data() + headerAt + k * 8, &fields[k], 8);
        else {
            const uint32_t v = static_cast<uint32_t>(fields[k]);
            std::memcpy(out.data() + headerAt + k * 4, &v, 4);
        }
    }
    out[headerAt + headerLen - 1] = static_cast<uint8_t>(n.name.size());
}

static std::vector<uint8_t> BuildFbxBinaryForTest(const std::vector<FbxTestNode>& top, uint32_t version) {
    std::vector<uint8_t> out;
    const char magic[] = "Kaydara FBX Binary  ";
    out.insert(out.end(), magic, magic + 20);
    out.push_back(0x00);
    out.push_back(0x1A);
    out.push_back(0x00);
    out.insert(out.end(), reinterpret_cast<const uint8_t*>(&version), reinterpret_cast<const uint8_t*>(&version) + 4);
    for (const FbxTestNode& n : top) WriteFbxTestNode(out, n, version >= 7500);
    out.resize(out.size() + (version >= 7500 ? 25 : 13), 0);     // the top-level list ends
    return out;
}

static FbxTestNode FbxTestProperty(const char* name, double x, double y, double z) {
    FbxTestNode p("P");
    p.Text(name).Text(name).Text("").Text("A").Num(x).Num(y).Num(z);
    return p;
}

static FbxTestNode FbxTestIntProperty(const char* name, int32_t v) {
    FbxTestNode p("P");
    p.Text(name).Text("int").Text("Integer").Text("").Int(v);
    return p;
}

static std::string FbxTestName(const char* name, const char* cls) {
    return std::string(name) + std::string("\0\1", 2) + cls;
}

static std::vector<uint8_t> BuildStoreZipForTest(const std::vector<std::pair<std::string, std::vector<uint8_t>>>& files);

// Writes a PDF of `pages` pages (200 x 200 pt, a filled square on each) with a correct cross-reference
// table, which Windows.Data.Pdf accepts and renders
static bool WriteMultiPagePdfForTest(const std::wstring& path, int pages) {
    std::string pdf = "%PDF-1.4\n";
    std::vector<size_t> offsets;
    auto addObject = [&](const std::string& body) {
        offsets.push_back(pdf.size());
        pdf += std::to_string(offsets.size()) + " 0 obj\n" + body + "\nendobj\n";
    };
    addObject("<< /Type /Catalog /Pages 2 0 R >>");
    std::string kids;
    for (int i = 0; i < pages; ++i) kids += std::to_string(3 + i * 2) + " 0 R ";
    addObject("<< /Type /Pages /Kids [" + kids + "] /Count " + std::to_string(pages) + " >>");
    for (int i = 0; i < pages; ++i) {
        addObject("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents " + std::to_string(4 + i * 2) + " 0 R >>");
        const std::string content = "0.1 0.4 0.8 rg " + std::to_string(20 + i * 10) + " 20 120 120 re f";
        addObject("<< /Length " + std::to_string(content.size()) + " >>\nstream\n" + content + "\nendstream");
    }
    const size_t xrefPos = pdf.size();
    pdf += "xref\n0 " + std::to_string(offsets.size() + 1) + "\n0000000000 65535 f \n";
    for (size_t off : offsets) {
        char line[32] = {};
        sprintf_s(line, "%010zu 00000 n \n", off);
        pdf += line;
    }
    pdf += "trailer\n<< /Size " + std::to_string(offsets.size() + 1) + " /Root 1 0 R >>\nstartxref\n" +
           std::to_string(xrefPos) + "\n%%EOF\n";
    return PathUtils::WriteFileBytes(path, pdf.data(), pdf.size());
}

// A list entry for a file or folder, as the file list hands it to the preview pane
static FileEntry MakePreviewTestEntry(const std::wstring& path, bool isDirectory) {
    FileEntry e;
    e.fullPath = path;
    e.name = PathUtils::GetFileName(path);
    e.displayName = e.name;
    e.isDirectory = isDirectory;
    if (!isDirectory) {
        e.ext = PathUtils::GetExtension(path);
        WIN32_FILE_ATTRIBUTE_DATA fad = {};
        if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) {
            e.size = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        }
        e.sizeStr = FileEngine::FormatSizeKB(e.size);
    }
    return e;
}

// Waits for the preview worker's message to `window` and hands it to the pane, as the main window does.
// True when the pane took a result from it.
static bool WaitForPreviewResult(FileContentPane& pane, HWND window, DWORD timeoutMs) {
    const ULONGLONG until = GetTickCount64() + timeoutMs;
    for (;;) {
        MSG msg = {};
        while (PeekMessageW(&msg, window, WM_APP_PREVIEW_READY, WM_APP_PREVIEW_READY, PM_REMOVE)) {
            if (pane.OnPreviewLoaded()) return true;
        }
        if (GetTickCount64() >= until) return false;
        Sleep(5);
    }
}

// Hands every message the worker has posted so far to the pane. True when one of them brought a result.
static bool TakeLatePreviewResults(FileContentPane& pane, HWND window) {
    bool took = false;
    MSG msg = {};
    while (PeekMessageW(&msg, window, WM_APP_PREVIEW_READY, WM_APP_PREVIEW_READY, PM_REMOVE)) {
        took = pane.OnPreviewLoaded() || took;
    }
    return took;
}

static HWND CreatePreviewTestWindow() {
    return CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPED, 0, 0, 64, 64, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
}

static void RunStage13Tests(TestCounter& tc) {
    std::wstring baseDir = GetScratchTestDir() + L"\\Stage13_Transfers";
    RemoveTestTreeRecursive(baseDir);
    CreateDirectoryW(baseDir.c_str(), nullptr);

    TransferManager tm;
    tm.Initialize(nullptr);

    // Test 13.1: Deep folder tree + 9 MB Double-Buffered Ring + Multi-Worker Pool + Streamed XXH64 Verify
    {
        std::wstring srcRoot = baseDir + L"\\t1_src";
        std::wstring dstRoot = baseDir + L"\\t1_dst";
        CreateDirectoryW(srcRoot.c_str(), nullptr);
        CreateDirectoryW((srcRoot + L"\\subA").c_str(), nullptr);
        CreateDirectoryW((srcRoot + L"\\subA\\nested").c_str(), nullptr);
        CreateDirectoryW(dstRoot.c_str(), nullptr);

        std::string small1 = "Explorer2 CopyHandler Small File #1";
        std::vector<uint8_t> small2(65536);
        for (size_t i = 0; i < small2.size(); ++i) small2[i] = static_cast<uint8_t>((i * 37 + 11) & 0xFF);

        // 9 MB file (> 8 MB threshold) triggers 2-slot double-buffered async VirtualAlloc ring!
        std::vector<uint8_t> big9mb(9 * 1024 * 1024 + 12345);
        for (size_t i = 0; i < big9mb.size(); ++i) big9mb[i] = static_cast<uint8_t>((i * 131 + (i >> 9)) & 0xFF);

        PathUtils::WriteFileBytes(srcRoot + L"\\subA\\nested\\small1.txt", small1.data(), small1.size());
        PathUtils::WriteFileBytes(srcRoot + L"\\small2.bin", small2.data(), small2.size());
        PathUtils::WriteFileBytes(srcRoot + L"\\subA\\big_9mb.bin", big9mb.data(), big9mb.size());

        TransferConfig cfg;
        cfg.verifyMode = TransferVerifyMode::XxHash64;
        cfg.workerThreads = 4;
        cfg.usePartFiles = true;

        int jid = tm.EnqueueTransfer({ srcRoot }, dstRoot, TransferOp::Copy, &cfg);
        bool waited = tm.WaitForJob(jid, 30000);

        uint64_t hMem = TransferManager::ComputeXxHash64Memory(big9mb.data(), big9mb.size());
        uint64_t hDisk = 0;
        bool hashOk = TransferManager::ComputeXxHash64File(dstRoot + L"\\t1_src\\subA\\big_9mb.bin", hDisk) && (hMem == hDisk);

        bool snapOk = false;
        for (const auto& s : tm.SnapshotJobs()) {
            if (s.id == jid) {
                snapOk = (s.state == TransferJobState::Completed && s.doneFiles == 3 && s.verifiedFiles == 3 && s.errors.empty());
            }
        }
        tc.Record(waited && snapOk && hashOk, L"Stage13.Test1_DoubleBuffer9MB_MultiWorker_And_XXH64Verify");
    }

    // Test 13.2: Crash / Network-Drop Byte-Offset Partial Resume via .e2part
    {
        std::wstring srcDir = baseDir + L"\\t2_src";
        std::wstring dstDir = baseDir + L"\\t2_dst";
        CreateDirectoryW(srcDir.c_str(), nullptr);
        CreateDirectoryW(dstDir.c_str(), nullptr);

        std::vector<uint8_t> fullData(2 * 1024 * 1024 + 777);
        for (size_t i = 0; i < fullData.size(); ++i) fullData[i] = static_cast<uint8_t>((i * 71 + (i >> 7)) & 0xFF);

        std::wstring srcFile = srcDir + L"\\movie_chunk.bin";
        std::wstring dstFile = dstDir + L"\\movie_chunk.bin";
        std::wstring partFile = dstFile + L".e2part";
        PathUtils::WriteFileBytes(srcFile, fullData.data(), fullData.size());

        // Read source LastWriteTime and tag pre-existing 768 KB .e2part with matching CreationTime
        WIN32_FILE_ATTRIBUTE_DATA srcFad = {};
        GetFileAttributesExW(srcFile.c_str(), GetFileExInfoStandard, &srcFad);

        const size_t preBytes = 768 * 1024;
        PathUtils::WriteFileBytes(partFile, fullData.data(), preBytes);
        HANDLE hPart = CreateFileW(partFile.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hPart != INVALID_HANDLE_VALUE) {
            SetFileTime(hPart, &srcFad.ftLastWriteTime, nullptr, nullptr);
            CloseHandle(hPart);
        }

        TransferConfig cfg;
        cfg.usePartFiles = true;
        cfg.conflictPolicy = TransferConflictPolicy::ResumePartial;
        cfg.verifyMode = TransferVerifyMode::XxHash64;

        int jid = tm.EnqueueTransfer({ srcFile }, dstDir, TransferOp::Copy, &cfg);
        bool waited = tm.WaitForJob(jid, 20000);

        uint64_t hExpected = TransferManager::ComputeXxHash64Memory(fullData.data(), fullData.size());
        uint64_t hActual = 0;
        bool fileOk = (GetFileAttributesW(partFile.c_str()) == INVALID_FILE_ATTRIBUTES) &&
                      TransferManager::ComputeXxHash64File(dstFile, hActual) && (hActual == hExpected);
        bool resumedFlag = false;
        for (const auto& s : tm.SnapshotJobs()) {
            if (s.id == jid) {
                resumedFlag = (s.state == TransferJobState::Completed && s.resumedFiles == 1 && s.errors.empty());
            }
        }
        tc.Record(waited && fileOk && resumedFlag, L"Stage13.Test2_ByteOffsetResume_PartFileRecovery");
    }

    // Test 13.3: Live Pause & Resume + Token-Bucket Speed Limiter
    {
        std::wstring srcDir = baseDir + L"\\t3_src";
        std::wstring dstDir = baseDir + L"\\t3_dst";
        CreateDirectoryW(srcDir.c_str(), nullptr);
        CreateDirectoryW(dstDir.c_str(), nullptr);

        std::vector<uint8_t> payload(6 * 1024 * 1024, 0x5A);
        std::wstring srcFile = srcDir + L"\\throttled.bin";
        PathUtils::WriteFileBytes(srcFile, payload.data(), payload.size());

        TransferConfig cfg;
        cfg.speedLimitMBps = 25; // ~240 ms transfer window so Pause/Resume hits live I/O
        cfg.bufferSizeKB = 1024;
        cfg.verifyMode = TransferVerifyMode::XxHash64;

        int jid = tm.EnqueueTransfer({ srcFile }, dstDir, TransferOp::Copy, &cfg);
        Sleep(25);
        tm.PauseJob(jid);
        Sleep(35);
        tm.ResumeJob(jid);
        bool waited = tm.WaitForJob(jid, 20000);

        uint64_t hSrc = 0, hDst = 0;
        bool ok = waited &&
                  TransferManager::ComputeXxHash64File(srcFile, hSrc) &&
                  TransferManager::ComputeXxHash64File(dstDir + L"\\throttled.bin", hDst) &&
                  (hSrc == hDst);
        tc.Record(ok, L"Stage13.Test3_PauseResume_And_SpeedLimiter");
    }

    // Test 13.4: Conflict Policies (RenameCollision "name (2).ext", SkipExisting, OverwriteAll)
    {
        std::wstring srcDir = baseDir + L"\\t4_src";
        std::wstring dstDir = baseDir + L"\\t4_dst";
        CreateDirectoryW(srcDir.c_str(), nullptr);
        CreateDirectoryW(dstDir.c_str(), nullptr);

        std::string v1 = "ORIGINAL_VERSION_1";
        std::string v2 = "UPDATED_VERSION_2_LONGER";
        PathUtils::WriteFileBytes(dstDir + L"\\doc.txt", v1.data(), v1.size());
        PathUtils::WriteFileBytes(srcDir + L"\\doc.txt", v2.data(), v2.size());

        // 1) RenameCollision -> creates "doc (2).txt" and keeps "doc.txt" untouched
        TransferConfig cfgRen;
        cfgRen.conflictPolicy = TransferConflictPolicy::RenameCollision;
        int j1 = tm.EnqueueTransfer({ srcDir + L"\\doc.txt" }, dstDir, TransferOp::Copy, &cfgRen);
        tm.WaitForJob(j1, 10000);

        std::vector<uint8_t> rbOrig, rbRen;
        bool okRen = PathUtils::ReadFileBytes(dstDir + L"\\doc.txt", 1024, rbOrig) &&
                     PathUtils::ReadFileBytes(dstDir + L"\\doc (2).txt", 1024, rbRen) &&
                     rbOrig.size() == v1.size() && rbRen.size() == v2.size();

        // 2) SkipExisting -> skips "doc.txt"
        TransferConfig cfgSkip;
        cfgSkip.conflictPolicy = TransferConflictPolicy::SkipExisting;
        int j2 = tm.EnqueueTransfer({ srcDir + L"\\doc.txt" }, dstDir, TransferOp::Copy, &cfgSkip);
        tm.WaitForJob(j2, 10000);
        std::vector<uint8_t> rbAfterSkip;
        bool okSkip = PathUtils::ReadFileBytes(dstDir + L"\\doc.txt", 1024, rbAfterSkip) && rbAfterSkip.size() == v1.size();

        // 3) OverwriteAll -> overwrites "doc.txt" with v2
        TransferConfig cfgOvr;
        cfgOvr.conflictPolicy = TransferConflictPolicy::OverwriteAll;
        int j3 = tm.EnqueueTransfer({ srcDir + L"\\doc.txt" }, dstDir, TransferOp::Copy, &cfgOvr);
        tm.WaitForJob(j3, 10000);
        std::vector<uint8_t> rbAfterOvr;
        bool okOvr = PathUtils::ReadFileBytes(dstDir + L"\\doc.txt", 1024, rbAfterOvr) && rbAfterOvr.size() == v2.size();

        tc.Record(okRen && okSkip && okOvr, L"Stage13.Test4_ConflictPolicies_Rename_Skip_Overwrite");
    }

    // Test 13.5: Same-Volume O(1) Instant Move & Source Cleanup
    {
        std::wstring moveSrc = baseDir + L"\\t5_move_folder";
        std::wstring moveDst = baseDir + L"\\t5_target";
        CreateDirectoryW(moveSrc.c_str(), nullptr);
        CreateDirectoryW((moveSrc + L"\\deep").c_str(), nullptr);
        CreateDirectoryW(moveDst.c_str(), nullptr);

        std::string msg = "INSTANT_O1_MOVE_PAYLOAD";
        PathUtils::WriteFileBytes(moveSrc + L"\\deep\\item.dat", msg.data(), msg.size());

        int jid = tm.EnqueueTransfer({ moveSrc }, moveDst, TransferOp::Move, nullptr);
        bool waited = tm.WaitForJob(jid, 10000);

        std::vector<uint8_t> movedBytes;
        bool srcGone = (GetFileAttributesW(moveSrc.c_str()) == INVALID_FILE_ATTRIBUTES);
        bool dstHere = PathUtils::ReadFileBytes(moveDst + L"\\t5_move_folder\\deep\\item.dat", 1024, movedBytes) &&
                       movedBytes.size() == msg.size() &&
                       std::memcmp(movedBytes.data(), msg.data(), msg.size()) == 0;
        tc.Record(waited && srcGone && dstHere, L"Stage13.Test5_SameVolume_InstantMove_And_Cleanup");
    }

    // Test 13.6: Multi-Worker Concurrent Intra-Batch Duplicate Filenames (e.g. Search Results -> Single Target Folder)
    {
        std::wstring dA = baseDir + L"\\t6_a", dB = baseDir + L"\\t6_b", dC = baseDir + L"\\t6_c", dOut = baseDir + L"\\t6_out";
        CreateDirectoryW(dA.c_str(), nullptr);
        CreateDirectoryW(dB.c_str(), nullptr);
        CreateDirectoryW(dC.c_str(), nullptr);
        CreateDirectoryW(dOut.c_str(), nullptr);

        std::string pA(8192, 'A'), pB(8192, 'B'), pC(8192, 'C');
        PathUtils::WriteFileBytes(dA + L"\\dup.bin", pA.data(), pA.size());
        PathUtils::WriteFileBytes(dB + L"\\dup.bin", pB.data(), pB.size());
        PathUtils::WriteFileBytes(dC + L"\\dup.bin", pC.data(), pC.size());

        TransferConfig cfgDup;
        cfgDup.workerThreads = 4;
        cfgDup.conflictPolicy = TransferConflictPolicy::RenameCollision;
        cfgDup.verifyMode = TransferVerifyMode::XxHash64;
        int jid = tm.EnqueueTransfer({ dA + L"\\dup.bin", dB + L"\\dup.bin", dC + L"\\dup.bin" }, dOut, TransferOp::Copy, &cfgDup);
        bool waited = tm.WaitForJob(jid, 10000);

        std::vector<uint8_t> r1, r2, r3;
        bool allThreeExist = PathUtils::ReadFileBytes(dOut + L"\\dup.bin", 16384, r1) &&
                             PathUtils::ReadFileBytes(dOut + L"\\dup (2).bin", 16384, r2) &&
                             PathUtils::ReadFileBytes(dOut + L"\\dup (3).bin", 16384, r3) &&
                             r1.size() == 8192 && r2.size() == 8192 && r3.size() == 8192 &&
                             (r1[0] + r2[0] + r3[0]) == ('A' + 'B' + 'C');
        tc.Record(waited && allThreeExist, L"Stage13.Test6_MultiWorker_IntraBatch_DuplicateNames");
    }

    // Test 13.7: Partial .e2part Byte-Offset Resume under VerifyMode::None + FileAllocationInfo Pre-Allocation
    {
        std::wstring rSrc = baseDir + L"\\t7_src", rDst = baseDir + L"\\t7_dst";
        CreateDirectoryW(rSrc.c_str(), nullptr);
        CreateDirectoryW(rDst.c_str(), nullptr);

        std::vector<uint8_t> fullData(512 * 1024);
        for (size_t i = 0; i < fullData.size(); ++i) fullData[i] = static_cast<uint8_t>((i * 131u + 17u) & 0xFFu);
        std::wstring srcFile = rSrc + L"\\big.dat";
        std::wstring dstFile = rDst + L"\\big.dat";
        std::wstring partFile = dstFile + L".e2part";
        PathUtils::WriteFileBytes(srcFile, fullData.data(), fullData.size());
        PathUtils::WriteFileBytes(partFile, fullData.data(), 200 * 1024);

        WIN32_FILE_ATTRIBUTE_DATA srcFad = {};
        GetFileAttributesExW(srcFile.c_str(), GetFileExInfoStandard, &srcFad);
        HANDLE hPart = CreateFileW(partFile.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hPart != INVALID_HANDLE_VALUE) {
            FILE_BASIC_INFO bi = {};
            bi.CreationTime.LowPart = srcFad.ftLastWriteTime.dwLowDateTime;
            bi.CreationTime.HighPart = static_cast<LONG>(srcFad.ftLastWriteTime.dwHighDateTime);
            SetFileInformationByHandle(hPart, FileBasicInfo, &bi, sizeof(bi));
            CloseHandle(hPart);
        }

        TransferConfig cfgRes;
        cfgRes.usePartFiles = true;
        cfgRes.verifyMode = TransferVerifyMode::None;
        cfgRes.conflictPolicy = TransferConflictPolicy::ResumePartial;
        int jid = tm.EnqueueTransfer({ srcFile }, rDst, TransferOp::Copy, &cfgRes);
        bool waited = tm.WaitForJob(jid, 10000);

        uint64_t hExpected = TransferManager::ComputeXxHash64Memory(fullData.data(), fullData.size());
        uint64_t hActual = 0;
        bool hashMatch = TransferManager::ComputeXxHash64File(dstFile, hActual) && (hActual == hExpected);
        bool noPartLeft = (GetFileAttributesW(partFile.c_str()) == INVALID_FILE_ATTRIBUTES);
        tc.Record(waited && hashMatch && noPartLeft, L"Stage13.Test7_PartFile_ByteOffsetResume_And_CleanCommit");
    }

    // Test 13.8: Non-Zero Windows Shell Icon Indices for .exe and .dll (No Blank White Sheet Regression)
    {
        std::wstring icDir = baseDir + L"\\t8_icons";
        CreateDirectoryW(icDir.c_str(), nullptr);
        const char dummyMz[] = "MZ_DUMMY_PE";
        PathUtils::WriteFileBytes(icDir + L"\\DestructionBasicFirst.exe", dummyMz, sizeof(dummyMz));
        PathUtils::WriteFileBytes(icDir + L"\\SDL2.dll", dummyMz, sizeof(dummyMz));

        FileEngine fe;
        fe.Initialize(nullptr);
        auto entries = fe.EnumerateDirectory(icDir, true, true, Lang::PL);
        fe.WaitUntilIconsResolved(15000);       // icons of types not seen before come from the icon worker
        fe.RefreshIconIndices(entries);
        fe.Shutdown();

        int exeIcon = -1, dllIcon = -1;
        for (const auto& e : entries) {
            if (e.ext == L".exe") exeIcon = e.sysIconIndex;
            if (e.ext == L".dll") dllIcon = e.sysIconIndex;
        }
        tc.Record(exeIcon > 0 && dllIcon > 0,
            L"Stage13.Test8_ExeAndDll_RealWindowsSystemIcons",
            L"exeIcon=" + std::to_wstring(exeIcon) + L", dllIcon=" + std::to_wstring(dllIcon));
    }

    // Test 13.9: High-Speed Fresh-Tree Small-File IOPS + 4-Slot Persistent Async Ring + Work-Stealing Benchmark
    {
        std::wstring bSmallSrc = baseDir + L"\\t9_small_src";
        std::wstring bSmallDst = baseDir + L"\\t9_small_dst";
        CreateDirectoryW(bSmallSrc.c_str(), nullptr);

        std::string smallPayload(4096, 'S');
        for (int sub = 0; sub < 8; ++sub) {
            std::wstring subDir = bSmallSrc + L"\\sub_" + std::to_wstring(sub);
            CreateDirectoryW(subDir.c_str(), nullptr);
            for (int f = 0; f < 50; ++f) {
                smallPayload[0] = static_cast<char>('A' + (sub % 26));
                smallPayload[1] = static_cast<char>('0' + (f % 10));
                PathUtils::WriteFileBytes(subDir + L"\\f_" + std::to_wstring(f) + L".bin", smallPayload.data(), smallPayload.size());
            }
        }

        LARGE_INTEGER qpf = {}, t0 = {}, t1 = {};
        QueryPerformanceFrequency(&qpf);

        TransferConfig fastCfg;
        fastCfg.workerThreads = 0; // Auto (NVMe: up to 8 workers)
        fastCfg.bufferSizeKB = 0;  // Auto (4x4 MB Persistent Async Ring)
        fastCfg.verifyMode = TransferVerifyMode::None;

        QueryPerformanceCounter(&t0);
        int jSmall = tm.EnqueueTransfer({ bSmallSrc }, bSmallDst, TransferOp::Copy, &fastCfg);
        bool okSmallWait = tm.WaitForJob(jSmall, 20000);
        QueryPerformanceCounter(&t1);
        double smallSec = std::max(0.0001, static_cast<double>(t1.QuadPart - t0.QuadPart) / static_cast<double>(qpf.QuadPart));
        double smallIops = 400.0 / smallSec;

        // Mixed 4-Slot Persistent Ring + Small Work-Stealing batch (2 x 32 MB large files + 40 small files)
        std::wstring bMixSrc = baseDir + L"\\t9_mix_src";
        std::wstring bMixDst = baseDir + L"\\t9_mix_dst";
        CreateDirectoryW(bMixSrc.c_str(), nullptr);

        std::vector<uint8_t> bigBuf(32 * 1024 * 1024);
        for (size_t i = 0; i < bigBuf.size(); ++i) bigBuf[i] = static_cast<uint8_t>((i * 29u + (i >> 11)) & 0xFFu);
        uint64_t expectedBigHash = TransferManager::ComputeXxHash64Memory(bigBuf.data(), bigBuf.size());

        PathUtils::WriteFileBytes(bMixSrc + L"\\stream_A.pak", bigBuf.data(), bigBuf.size());
        PathUtils::WriteFileBytes(bMixSrc + L"\\stream_B.pak", bigBuf.data(), bigBuf.size());
        for (int f = 0; f < 40; ++f) {
            PathUtils::WriteFileBytes(bMixSrc + L"\\tiny_" + std::to_wstring(f) + L".cfg", smallPayload.data(), 512);
        }

        QueryPerformanceCounter(&t0);
        int jMix = tm.EnqueueTransfer({ bMixSrc }, bMixDst, TransferOp::Copy, &fastCfg);
        bool okMixWait = tm.WaitForJob(jMix, 20000);
        QueryPerformanceCounter(&t1);
        double mixSec = std::max(0.0001, static_cast<double>(t1.QuadPart - t0.QuadPart) / static_cast<double>(qpf.QuadPart));
        double mixMBps = 64.0 / mixSec;

        uint64_t hA = 0, hB = 0;
        bool mixIntegrity =
            (GetFileAttributesW((bSmallDst + L"\\t9_small_src\\sub_7\\f_49.bin").c_str()) != INVALID_FILE_ATTRIBUTES) &&
            (GetFileAttributesW((bMixDst + L"\\t9_mix_src\\tiny_39.cfg").c_str()) != INVALID_FILE_ATTRIBUTES) &&
            TransferManager::ComputeXxHash64File(bMixDst + L"\\t9_mix_src\\stream_A.pak", hA) && (hA == expectedBigHash) &&
            TransferManager::ComputeXxHash64File(bMixDst + L"\\t9_mix_src\\stream_B.pak", hB) && (hB == expectedBigHash);

        wchar_t perfNote[160] = {};
        swprintf_s(perfNote, L"400 small=%.1f ms (%.0f files/s), 2x32MB+40mix=%.1f ms (%.0f MB/s)",
            smallSec * 1000.0, smallIops, mixSec * 1000.0, mixMBps);
        tc.Record(okSmallWait && okMixWait && mixIntegrity,
            L"Stage13.Test9_HighSpeed_SmallFileIOPS_And_4SlotRingThroughput",
            perfNote);
    }

    // Test 13.10: NTFS Sparse File Fast-Path (FSCTL_SET_SPARSE + FSCTL_QUERY_ALLOCATED_RANGES + XXH64)
    {
        std::wstring spSrcDir = baseDir + L"\\t10_sparse_src";
        std::wstring spDstDir = baseDir + L"\\t10_sparse_dst";
        CreateDirectoryW(spSrcDir.c_str(), nullptr);
        CreateDirectoryW(spDstDir.c_str(), nullptr);

        std::wstring spSrc = spSrcDir + L"\\vhdx_sample.sparse";
        std::wstring spDst = spDstDir + L"\\vhdx_sample.sparse";
        constexpr uint64_t kLogicalSize = 64ULL * 1024ULL * 1024ULL; // 64 MB logical, only 128 KB physical data

        bool createdSparse = false;
        HANDLE hSp = CreateFileW(spSrc.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hSp != INVALID_HANDLE_VALUE) {
            DWORD tmpBytes = 0;
            BOOL sparseOk = DeviceIoControl(hSp, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &tmpBytes, nullptr);
            std::vector<uint8_t> islandA(64 * 1024, 0xA5);
            std::vector<uint8_t> islandB(64 * 1024, 0x3C);
            LARGE_INTEGER pos = {};
            DWORD wrA = 0, wrB = 0;
            pos.QuadPart = 4LL * 1024LL * 1024LL;
            SetFilePointerEx(hSp, pos, nullptr, FILE_BEGIN);
            WriteFile(hSp, islandA.data(), static_cast<DWORD>(islandA.size()), &wrA, nullptr);

            pos.QuadPart = 48LL * 1024LL * 1024LL;
            SetFilePointerEx(hSp, pos, nullptr, FILE_BEGIN);
            WriteFile(hSp, islandB.data(), static_cast<DWORD>(islandB.size()), &wrB, nullptr);

            // Leave a ~15.9 MB trailing hole up to 64 MB
            pos.QuadPart = static_cast<LONGLONG>(kLogicalSize);
            SetFilePointerEx(hSp, pos, nullptr, FILE_BEGIN);
            SetEndOfFile(hSp);
            CloseHandle(hSp);
            createdSparse = (sparseOk != FALSE) && (wrA == islandA.size()) && (wrB == islandB.size());
        }

        TransferConfig spCfg;
        spCfg.verifyMode = TransferVerifyMode::XxHash64;
        int jSp = tm.EnqueueTransfer({ spSrc }, spDstDir, TransferOp::Copy, &spCfg);
        bool waitedSp = tm.WaitForJob(jSp, 15000);

        DWORD dstAttrs = GetFileAttributesW(spDst.c_str());
        bool dstIsSparse = (dstAttrs != INVALID_FILE_ATTRIBUTES) && ((dstAttrs & FILE_ATTRIBUTE_SPARSE_FILE) != 0);

        WIN32_FILE_ATTRIBUTE_DATA dstFad = {};
        uint64_t dstLogical = 0;
        if (GetFileAttributesExW(spDst.c_str(), GetFileExInfoStandard, &dstFad)) {
            dstLogical = (static_cast<uint64_t>(dstFad.nFileSizeHigh) << 32) | dstFad.nFileSizeLow;
        }
        DWORD compHigh = 0;
        DWORD compLow = GetCompressedFileSizeW(spDst.c_str(), &compHigh);
        uint64_t dstAllocated = (compLow == INVALID_FILE_SIZE && GetLastError() != NO_ERROR)
            ? kLogicalSize
            : ((static_cast<uint64_t>(compHigh) << 32) | compLow);

        uint64_t hSrc = 0, hDst = 0;
        bool hashOk = TransferManager::ComputeXxHash64File(spSrc, hSrc) &&
                      TransferManager::ComputeXxHash64File(spDst, hDst) &&
                      (hSrc == hDst);

        tc.Record(createdSparse && waitedSp && dstIsSparse && dstLogical == kLogicalSize &&
                  dstAllocated < (4ULL * 1024ULL * 1024ULL) && hashOk,
            L"Stage13.Test10_SparseFile_FastRangeCopy_And_XXH64",
            L"logical=" + std::to_wstring(dstLogical >> 20) + L"MB, onDiskKB=" + std::to_wstring(dstAllocated >> 10));
    }

    // Test 13.11: Pre-Flight Low Disk Space Check -> Auto-Pause + Yellow Taskbar State + Resume After Space Freed
    {
        std::wstring dsSrcDir = baseDir + L"\\t11_disk_src";
        std::wstring dsDstDir = baseDir + L"\\t11_disk_dst";
        CreateDirectoryW(dsSrcDir.c_str(), nullptr);
        CreateDirectoryW(dsDstDir.c_str(), nullptr);

        std::vector<uint8_t> data2MB(2 * 1024 * 1024, 0x7E);
        std::wstring src2MB = dsSrcDir + L"\\payload_2mb.bin";
        PathUtils::WriteFileBytes(src2MB, data2MB.data(), data2MB.size());

        // Simulate only 512 KB available on destination volume
        tm.SetSimulatedFreeSpaceForTesting(512 * 1024, true);

        TransferConfig cfgLow;
        cfgLow.verifyMode = TransferVerifyMode::XxHash64;
        int jLow = tm.EnqueueTransfer({ src2MB }, dsDstDir, TransferOp::Copy, &cfgLow);

        bool autoPaused = false;
        std::wstring pauseSummary;
        for (int waitIter = 0; waitIter < 100; ++waitIter) {
            auto snaps = tm.SnapshotJobs();
            for (const auto& s : snaps) {
                if (s.id == jLow && s.state == TransferJobState::Paused) {
                    autoPaused = true;
                    pauseSummary = s.summaryText;
                    break;
                }
            }
            if (autoPaused) break;
            Sleep(20);
        }

        uint64_t tbDone = 0, tbTotal = 0;
        int tbStateWhilePaused = tm.GetTaskbarProgressInfo(tbDone, tbTotal);

        // Restore normal disk space and resume job
        tm.SetSimulatedFreeSpaceForTesting(0, false);
        tm.ResumeJob(jLow);
        bool resumedAndFinished = tm.WaitForJob(jLow, 15000);

        uint64_t hSrc = 0, hDst = 0;
        bool hashOk = TransferManager::ComputeXxHash64File(src2MB, hSrc) &&
                      TransferManager::ComputeXxHash64File(dsDstDir + L"\\payload_2mb.bin", hDst) &&
                      (hSrc == hDst);

        tc.Record(autoPaused && !pauseSummary.empty() && tbStateWhilePaused == 3 && resumedAndFinished && hashOk,
            L"Stage13.Test11_PreFlight_LowDiskSpace_AutoPause_And_TaskbarState",
            pauseSummary);
    }

    // Test 13.12: Crash-Safe Persistent Queue (transfer_queue.dat) + Mid-Flight .e2part Recovery Without Duplicate "(2)" Files
    {
        std::wstring qSrcDir = baseDir + L"\\t12_q_src";
        std::wstring qDstDir = baseDir + L"\\t12_q_dst";
        std::wstring queueDat = baseDir + L"\\t12_transfer_queue.dat";
        CreateDirectoryW(qSrcDir.c_str(), nullptr);
        CreateDirectoryW(qDstDir.c_str(), nullptr);
        DeleteFileW(queueDat.c_str());

        std::vector<uint8_t> liveBuf(8 * 1024 * 1024);
        for (size_t i = 0; i < liveBuf.size(); ++i) liveBuf[i] = static_cast<uint8_t>((i * 73u + 11u) & 0xFFu);
        std::vector<uint8_t> f1Buf(256 * 1024, 0x11);
        std::vector<uint8_t> f2Buf(2 * 1024 * 1024);
        for (size_t i = 0; i < f2Buf.size(); ++i) f2Buf[i] = static_cast<uint8_t>((i * 19u + 3u) & 0xFFu);
        std::vector<uint8_t> f3Buf(512 * 1024, 0x33);

        std::wstring sLive = qSrcDir + L"\\00_live_stream.bin";
        std::wstring sF1   = qSrcDir + L"\\01_already_done.bin";
        std::wstring sF2   = qSrcDir + L"\\02_half_part.bin";
        std::wstring sF3   = qSrcDir + L"\\03_unstarted.bin";

        PathUtils::WriteFileBytes(sLive, liveBuf.data(), liveBuf.size());
        PathUtils::WriteFileBytes(sF1,   f1Buf.data(),   f1Buf.size());
        PathUtils::WriteFileBytes(sF2,   f2Buf.data(),   f2Buf.size());
        PathUtils::WriteFileBytes(sF3,   f3Buf.data(),   f3Buf.size());

        // Pre-seed 01_already_done.bin in destination with identical size & writeTime (as if finished before crash)
        std::wstring dF1 = qDstDir + L"\\01_already_done.bin";
        PathUtils::WriteFileBytes(dF1, f1Buf.data(), f1Buf.size());
        {
            WIN32_FILE_ATTRIBUTE_DATA sfad = {};
            GetFileAttributesExW(sF1.c_str(), GetFileExInfoStandard, &sfad);
            HANDLE hDf1 = CreateFileW(dF1.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hDf1 != INVALID_HANDLE_VALUE) {
                FILE_BASIC_INFO bi = {};
                bi.LastWriteTime.LowPart = sfad.ftLastWriteTime.dwLowDateTime;
                bi.LastWriteTime.HighPart = static_cast<LONG>(sfad.ftLastWriteTime.dwHighDateTime);
                SetFileInformationByHandle(hDf1, FileBasicInfo, &bi, sizeof(bi));
                CloseHandle(hDf1);
            }
        }

        // Pre-seed 02_half_part.bin.e2part with valid 1 MB prefix & source mtime fingerprint
        std::wstring dF2Part = qDstDir + L"\\02_half_part.bin.e2part";
        PathUtils::WriteFileBytes(dF2Part, f2Buf.data(), 1024 * 1024);
        {
            WIN32_FILE_ATTRIBUTE_DATA sfad2 = {};
            GetFileAttributesExW(sF2.c_str(), GetFileExInfoStandard, &sfad2);
            HANDLE hPart2 = CreateFileW(dF2Part.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hPart2 != INVALID_HANDLE_VALUE) {
                FILE_BASIC_INFO bi = {};
                bi.CreationTime.LowPart = sfad2.ftLastWriteTime.dwLowDateTime;
                bi.CreationTime.HighPart = static_cast<LONG>(sfad2.ftLastWriteTime.dwHighDateTime);
                SetFileInformationByHandle(hPart2, FileBasicInfo, &bi, sizeof(bi));
                CloseHandle(hPart2);
            }
        }

        // Session 1: Start transfer and shut down mid-stream while 00_live_stream.bin is actively copying
        {
            TransferManager tm1;
            tm1.Initialize(nullptr);
            tm1.EnableQueuePersistence(queueDat);

            TransferConfig qCfg;
            qCfg.workerThreads = 1;
            qCfg.speedLimitMBps = 10; // ~800 ms for 8 MB so mid-flight shutdown is deterministic
            qCfg.bufferSizeKB = 512;
            qCfg.usePartFiles = true;
            qCfg.conflictPolicy = TransferConflictPolicy::RenameCollision;
            qCfg.verifyMode = TransferVerifyMode::None;

            int jid1 = tm1.EnqueueTransfer({ sLive, sF1, sF2, sF3 }, qDstDir, TransferOp::Copy, &qCfg);
            for (int w = 0; w < 80; ++w) {
                auto snaps = tm1.SnapshotJobs();
                if (!snaps.empty() && snaps[0].id == jid1 && snaps[0].doneBytes >= 512 * 1024) break;
                Sleep(15);
            }
            // Graceful shutdown / crash persistence: must NOT delete .e2part or drop unfinished job
            tm1.Shutdown();
        }

        bool queueFileSaved = (GetFileAttributesW(queueDat.c_str()) != INVALID_FILE_ATTRIBUTES);

        // Session 2: Fresh TransferManager reloads transfer_queue.dat as Paused, then resumes seamlessly
        size_t recoveredCount = 0;
        int tbPausedState = 0;
        bool resumedDone = false;
        uint64_t resumedFilesCount = 0;
        {
            TransferManager tm2;
            tm2.Initialize(nullptr);
            recoveredCount = tm2.EnableQueuePersistence(queueDat);

            uint64_t c0 = 0, t0 = 0;
            tbPausedState = tm2.GetTaskbarProgressInfo(c0, t0);

            auto snapsBefore = tm2.SnapshotJobs();
            int recJobId = snapsBefore.empty() ? 0 : snapsBefore[0].id;
            tm2.ResumeAll();
            if (recJobId > 0) {
                resumedDone = tm2.WaitForJob(recJobId, 25000);
            }
            auto snapsAfter = tm2.SnapshotJobs();
            if (!snapsAfter.empty()) {
                resumedFilesCount = snapsAfter[0].resumedFiles;
            }
            tm2.Shutdown();
        }

        bool queueCleanedUp = (GetFileAttributesW(queueDat.c_str()) == INVALID_FILE_ATTRIBUTES);
        bool noDuplicateCreated = (GetFileAttributesW((qDstDir + L"\\01_already_done (2).bin").c_str()) == INVALID_FILE_ATTRIBUTES);

        uint64_t hLive = 0, h1 = 0, h2 = 0, h3 = 0;
        bool allHashesMatch =
            TransferManager::ComputeXxHash64File(qDstDir + L"\\00_live_stream.bin", hLive) &&
            (hLive == TransferManager::ComputeXxHash64Memory(liveBuf.data(), liveBuf.size())) &&
            TransferManager::ComputeXxHash64File(qDstDir + L"\\01_already_done.bin", h1) &&
            (h1 == TransferManager::ComputeXxHash64Memory(f1Buf.data(), f1Buf.size())) &&
            TransferManager::ComputeXxHash64File(qDstDir + L"\\02_half_part.bin", h2) &&
            (h2 == TransferManager::ComputeXxHash64Memory(f2Buf.data(), f2Buf.size())) &&
            TransferManager::ComputeXxHash64File(qDstDir + L"\\03_unstarted.bin", h3) &&
            (h3 == TransferManager::ComputeXxHash64Memory(f3Buf.data(), f3Buf.size()));

        tc.Record(queueFileSaved && recoveredCount == 1 && tbPausedState == 3 && resumedDone &&
                  queueCleanedUp && noDuplicateCreated && resumedFilesCount >= 1 && allHashesMatch,
            L"Stage13.Test12_CrashSafe_QueuePersistence_And_PartResume_Recovery",
            L"recovered=" + std::to_wstring(recoveredCount) + L", resumedParts=" + std::to_wstring(resumedFilesCount));
    }

    // Test 13.13: Async Non-Blocking FTP Transfers (FTP->Local, Local->FTP, FTP->FTP Move) + Watcher Guard
    {
        FtpClient::ClearMockFtpData();
        std::vector<uint8_t> readmeBytes(130 * 1024, 0x42);
        std::vector<uint8_t> fwBytes(260 * 1024, 0x99);

        const char* pubListing =
            "drwxr-xr-x 2 root root   4096 Nov 10 12:00 firmware\r\n"
            "-rw-r--r-- 1 root root 133120 Nov 10 12:01 readme.txt\r\n";
        const char* fwListing =
            "-rw-r--r-- 1 root root 266240 Nov 10 12:02 boot.bin\r\n";

        FtpClient::RegisterMockFtpListing(L"ftp://xfer.local/pub", pubListing);
        FtpClient::RegisterMockFtpListing(L"ftp://xfer.local/pub/firmware", fwListing);
        FtpClient::RegisterMockFtpListing(L"ftp://xfer.local/upload", "");
        FtpClient::RegisterMockFtpListing(L"ftp://xfer.local/archive", "");
        FtpClient::RegisterMockFtpFileContent(L"ftp://xfer.local/pub/readme.txt", readmeBytes);
        FtpClient::RegisterMockFtpFileContent(L"ftp://xfer.local/pub/firmware/boot.bin", fwBytes);

        std::wstring ftpLocalDst = baseDir + L"\\t13_ftp_dl";
        CreateDirectoryW(ftpLocalDst.c_str(), nullptr);

        // 1) Async FTP -> Local recursive folder + file download
        int jDl = tm.EnqueueTransfer(
            { L"ftp://xfer.local/pub/firmware", L"ftp://xfer.local/pub/readme.txt" },
            ftpLocalDst, TransferOp::Copy, nullptr);
        bool okDl = tm.WaitForJob(jDl, 15000);

        uint64_t hDlReadme = 0, hDlBoot = 0;
        bool dlVerified = okDl &&
            TransferManager::ComputeXxHash64File(ftpLocalDst + L"\\readme.txt", hDlReadme) &&
            (hDlReadme == TransferManager::ComputeXxHash64Memory(readmeBytes.data(), readmeBytes.size())) &&
            TransferManager::ComputeXxHash64File(ftpLocalDst + L"\\firmware\\boot.bin", hDlBoot) &&
            (hDlBoot == TransferManager::ComputeXxHash64Memory(fwBytes.data(), fwBytes.size()));

        // 2) Async Local -> FTP recursive upload
        int jUl = tm.EnqueueTransfer({ ftpLocalDst + L"\\firmware" }, L"ftp://xfer.local/upload", TransferOp::Copy, nullptr);
        bool okUl = tm.WaitForJob(jUl, 15000);
        std::vector<FileEntry> ulEntries;
        FtpClient::EnumerateFtpDirectory(L"ftp://xfer.local/upload/firmware", true, true, Lang::PL, ulEntries);
        bool ulVerified = okUl && !ulEntries.empty() && ulEntries[0].name == L"boot.bin" && ulEntries[0].size == fwBytes.size();

        // 3) Async FTP -> FTP Move (stages via temp file, uploads to archive, deletes source from pub)
        int jMv = tm.EnqueueTransfer({ L"ftp://xfer.local/pub/readme.txt" }, L"ftp://xfer.local/archive", TransferOp::Move, nullptr);
        bool okMv = tm.WaitForJob(jMv, 15000);
        std::vector<FileEntry> arcEntries, pubAfterEntries;
        FtpClient::EnumerateFtpDirectory(L"ftp://xfer.local/archive", true, true, Lang::PL, arcEntries);
        FtpClient::EnumerateFtpDirectory(L"ftp://xfer.local/pub", true, true, Lang::PL, pubAfterEntries);
        bool mvInArchive = false, mvGoneFromPub = true;
        for (const auto& e : arcEntries) {
            if (e.name == L"readme.txt" && e.size == readmeBytes.size()) mvInArchive = true;
        }
        for (const auto& e : pubAfterEntries) {
            if (e.name == L"readme.txt") mvGoneFromPub = false;
        }

        // 4) Verify IsTouchingDirectory watcher storm guard:
        //    - During Copy: destination is guarded (true), read-only source is NOT suppressed (false)
        std::wstring wSrcDir = baseDir + L"\\t13_watch_src";
        std::wstring wDstDir = baseDir + L"\\t13_watch_dst";
        CreateDirectoryW(wSrcDir.c_str(), nullptr);
        CreateDirectoryW(wDstDir.c_str(), nullptr);
        std::vector<uint8_t> watchBuf(4 * 1024 * 1024, 0x55);
        PathUtils::WriteFileBytes(wSrcDir + L"\\watch.bin", watchBuf.data(), watchBuf.size());
        TransferConfig wCfg;
        wCfg.bufferSizeKB = 512;
        wCfg.speedLimitMBps = 8; // ~500 ms across 8 x 512 KB chunks
        int jWatch = tm.EnqueueTransfer({ wSrcDir + L"\\watch.bin" }, wDstDir, TransferOp::Copy, &wCfg);
        bool dstGuardedWhileActive = false;
        bool srcUnguardedDuringCopy = false;
        for (int i = 0; i < 40; ++i) {
            if (tm.IsTouchingDirectory(PathUtils::NormalizePathKey(wDstDir))) {
                dstGuardedWhileActive = true;
                srcUnguardedDuringCopy = !tm.IsTouchingDirectory(PathUtils::NormalizePathKey(wSrcDir));
                break;
            }
            Sleep(10);
        }
        tm.WaitForJob(jWatch, 15000);
        bool notTouchingAfterDone = !tm.IsTouchingDirectory(PathUtils::NormalizePathKey(wDstDir));

        FtpClient::ClearMockFtpData();
        wchar_t t13Detail[192] = {};
        swprintf_s(t13Detail, L"dl=%d, ul=%d, mv=%d(arc=%d,gone=%d), watchDst=%d, watchSrcCopy=%d, after=%d",
            dlVerified ? 1 : 0, ulVerified ? 1 : 0, okMv ? 1 : 0, mvInArchive ? 1 : 0, mvGoneFromPub ? 1 : 0,
            dstGuardedWhileActive ? 1 : 0, srcUnguardedDuringCopy ? 1 : 0, notTouchingAfterDone ? 1 : 0);
        tc.Record(dlVerified && ulVerified && okMv && mvInArchive && mvGoneFromPub &&
                  dstGuardedWhileActive && srcUnguardedDuringCopy && notTouchingAfterDone,
            L"Stage13.Test13_AsyncFtpTransfers_WatcherGuard_And_TaskbarStates",
            t13Detail);
    }

    // ------------------------------------------------------------------------
    // Delete engine (Tests 13.14 - 13.20). Every path used here lies inside baseDir.
    // ------------------------------------------------------------------------
    auto extPath = [](const std::wstring& p) { return L"\\\\?\\" + p; };
    auto existsOnDisk = [&](const std::wstring& p) {
        return GetFileAttributesW(extPath(p).c_str()) != INVALID_FILE_ATTRIBUTES;
    };

    // Test 13.14: paths the engine refuses outright. Only strings are checked here: a whole drive or a
    // share is never handed to the engine, not even to prove that it would say no.
    {
        bool refuses = true;
        for (const wchar_t* p : { L"", L"THIS_PC", L"C:", L"C:\\", L"c:/", L"\\\\?\\C:\\", L"\\\\server\\share",
                                  L"\\\\server\\share\\", L"\\\\?\\UNC\\server\\share", L"relative\\path.txt",
                                  L"C:relative.txt", L"C:\\a\\..\\b", L"C:\\a\\.\\b", L"C:\\a\\\\b" }) {
            refuses = refuses && TransferManager::IsDeleteRefused(p);
        }
        bool accepts = true;
        for (const wchar_t* p : { L"C:\\a", L"C:\\a\\b.txt", L"C:\\a\\trailing dot.", L"C:\\a\\...three",
                                  L"\\\\server\\share\\dir", L"\\\\?\\C:\\a", L"ftp://host/pub/file.txt" }) {
            accepts = accepts && !TransferManager::IsDeleteRefused(p);
        }
        // A list that holds nothing usable creates no job at all
        const bool noJob = tm.EnqueueDelete({ L"", L"relative\\nothing.txt" }, true) == 0;
        std::vector<TransferFileError> nowErrors;
        const bool nowRefuses = !TransferManager::DeleteTreeNow(L"relative\\nothing.txt", &nowErrors) && nowErrors.size() == 1;
        tc.Record(refuses && accepts && noJob && nowRefuses, L"Stage13.Test14_Delete_RefusesDrivesSharesAndRelativePaths",
            L"refuses=" + std::to_wstring(refuses) + L", accepts=" + std::to_wstring(accepts) +
            L", noJob=" + std::to_wstring(noJob) + L", now=" + std::to_wstring(nowRefuses));
    }

    // Test 13.15: permanent delete of a tree that is far deeper than MAX_PATH, with read-only and hidden
    // items, names the plain Win32 API cannot address, and enough files for the multi-threaded path
    {
        const std::wstring root = baseDir + L"\\t15_tree";
        uint64_t expectItems = 0;
        bool built = CreateDirectoryW(extPath(root).c_str(), nullptr) != FALSE;
        ++expectItems;

        std::wstring deep = root;
        for (int lvl = 0; lvl < 45; ++lvl) {
            wchar_t nm[32] = {};
            swprintf_s(nm, L"\\level_%02d_abcdefghi", lvl);
            deep += nm;
            built = built && CreateDirectoryW(extPath(deep).c_str(), nullptr) != FALSE;
            ++expectItems;
            const std::wstring note = deep + L"\\note.txt";
            built = built && PathUtils::WriteFileBytes(extPath(note), "x", 1);
            ++expectItems;
            if (lvl % 7 == 0) SetFileAttributesW(extPath(note).c_str(), FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN);
            if (lvl % 11 == 0) SetFileAttributesW(extPath(deep).c_str(), FILE_ATTRIBUTE_READONLY);
        }
        const size_t deepestLen = deep.size();

        const std::wstring odd = root + L"\\odd names";
        built = built && CreateDirectoryW(extPath(odd).c_str(), nullptr) != FALSE;
        ++expectItems;
        for (const wchar_t* n : { L"trailing dot.", L"trailing space ", L"nul" }) {
            built = built && PathUtils::WriteFileBytes(extPath(odd + L"\\" + n), "y", 1);
            ++expectItems;
        }

        const std::wstring wide = root + L"\\wide";
        built = built && CreateDirectoryW(extPath(wide).c_str(), nullptr) != FALSE;
        ++expectItems;
        for (int i = 0; i < 600; ++i) {
            wchar_t nm[32] = {};
            swprintf_s(nm, L"\\f_%04d.bin", i);
            built = built && PathUtils::WriteFileBytes(extPath(wide + nm), "zz", 2);
            ++expectItems;
        }

        const int jid = tm.EnqueueDelete({ root }, true);
        const bool waited = tm.WaitForJob(jid, 60000);
        TransferJobSnapshot snap;
        const bool have = FindJobSnapshot(tm, jid, snap);
        const bool gone = !existsOnDisk(root);
        const bool ok = built && waited && have && snap.state == TransferJobState::Completed && snap.errors.empty() &&
                        snap.totalFiles == expectItems && snap.doneFiles == expectItems && gone;
        wchar_t detail[256] = {};
        swprintf_s(detail, L"built=%d, deepestPath=%zu chars, items=%llu/%llu (expected %llu), errors=%zu, gone=%d",
            built ? 1 : 0, deepestLen, static_cast<unsigned long long>(snap.doneFiles),
            static_cast<unsigned long long>(snap.totalFiles), static_cast<unsigned long long>(expectItems),
            snap.errors.size(), gone ? 1 : 0);
        if (!gone) RemoveTestTreeRecursive(root);
        tc.Record(ok, L"Stage13.Test15_Delete_DeepTree_LongPaths_ReadOnly_OddNames", detail);
    }

    // Test 13.16: a junction inside the deleted tree is removed as a link; what it points to is not touched.
    // The same holds when the link itself is the item to delete.
    {
        const std::wstring keep = baseDir + L"\\t16_keep";
        const std::wstring victim = baseDir + L"\\t16_victim";
        const std::wstring link2 = baseDir + L"\\t16_link2";
        CreateDirectoryW(keep.c_str(), nullptr);
        PathUtils::WriteFileBytes(keep + L"\\keep.txt", "keep", 4);
        CreateDirectoryW(victim.c_str(), nullptr);
        CreateDirectoryW((victim + L"\\sub").c_str(), nullptr);
        PathUtils::WriteFileBytes(victim + L"\\sub\\gone.txt", "gone", 4);

        wchar_t longBuf[1024] = {};
        const std::wstring keepLong = (GetLongPathNameW(keep.c_str(), longBuf, 1024) > 0) ? std::wstring(longBuf) : keep;
        const bool linkMade = CreateTestJunction(victim + L"\\sub\\link_to_keep", keepLong);
        const bool link2Made = CreateTestJunction(link2, keepLong);
        const bool seenThroughLink = linkMade && existsOnDisk(victim + L"\\sub\\link_to_keep\\keep.txt");

        const int jid = tm.EnqueueDelete({ victim }, true);
        const bool waited = tm.WaitForJob(jid, 30000);
        TransferJobSnapshot snap;
        const bool have = FindJobSnapshot(tm, jid, snap);
        const bool victimGone = !existsOnDisk(victim);
        const bool keptAfterJob = existsOnDisk(keep + L"\\keep.txt");

        const bool link2Removed = !link2Made || TransferManager::DeleteTreeNow(link2);
        const bool link2Gone = !existsOnDisk(link2);
        const bool keptAfterNow = existsOnDisk(keep + L"\\keep.txt");

        const bool ok = waited && have && snap.state == TransferJobState::Completed && snap.errors.empty() &&
                        victimGone && keptAfterJob && link2Removed && link2Gone && keptAfterNow &&
                        (!linkMade || seenThroughLink);
        wchar_t detail[224] = {};
        swprintf_s(detail, L"junctions=%d+%d, seenThroughLink=%d, victimGone=%d, targetKept=%d/%d, linkOnlyRemoved=%d",
            linkMade ? 1 : 0, link2Made ? 1 : 0, seenThroughLink ? 1 : 0, victimGone ? 1 : 0,
            keptAfterJob ? 1 : 0, keptAfterNow ? 1 : 0, (link2Removed && link2Gone) ? 1 : 0);
        tc.Record(ok, L"Stage13.Test16_Delete_NeverFollowsJunctions", detail);
    }

    // Test 13.17: pause holds, resume continues, cancel stops; a job that starts paused deletes nothing
    {
        const std::wstring dir = baseDir + L"\\t17_slow";
        CreateDirectoryW(dir.c_str(), nullptr);
        const int kFiles = 150;
        for (int i = 0; i < kFiles; ++i) {
            wchar_t nm[32] = {};
            swprintf_s(nm, L"\\s_%03d.tmp", i);
            PathUtils::WriteFileBytes(dir + nm, "s", 1);
        }
        auto countLeft = [&]() {
            int n = 0;
            WIN32_FIND_DATAW fd = {};
            HANDLE h = FindFirstFileW((dir + L"\\*.tmp").c_str(), &fd);
            if (h != INVALID_HANDLE_VALUE) {
                do { ++n; } while (FindNextFileW(h, &fd));
                FindClose(h);
            }
            return n;
        };
        auto doneOf = [&](int id) {
            TransferJobSnapshot s;
            return FindJobSnapshot(tm, id, s) ? s.doneFiles : 0ULL;
        };
        auto waitForDone = [&](int id, uint64_t atLeast, DWORD timeoutMs) {
            const ULONGLONG t0 = GetTickCount64();
            while (GetTickCount64() - t0 < timeoutMs) {
                if (doneOf(id) >= atLeast) return true;
                Sleep(5);
            }
            return false;
        };

        tm.SetDeleteItemDelayForTesting(5);
        const int jid = tm.EnqueueDelete({ dir }, true);
        const bool started = waitForDone(jid, 10, 10000);
        tm.PauseJob(jid);
        Sleep(150);
        const uint64_t doneA = doneOf(jid);
        const int leftA = countLeft();
        Sleep(250);
        const uint64_t doneB = doneOf(jid);
        const int leftB = countLeft();
        TransferJobSnapshot pausedSnap;
        FindJobSnapshot(tm, jid, pausedSnap);
        const bool pauseHolds = started && doneA == doneB && leftA == leftB && leftA > 0 &&
                                pausedSnap.state == TransferJobState::Paused;

        tm.ResumeJob(jid);
        const bool resumed = waitForDone(jid, doneB + 10, 10000);
        tm.CancelOrRemoveJob(jid);
        const bool waited = tm.WaitForJob(jid, 15000);
        TransferJobSnapshot cancelSnap;
        const bool have = FindJobSnapshot(tm, jid, cancelSnap);
        const int leftC = countLeft();
        const bool cancelStops = resumed && waited && have && cancelSnap.state == TransferJobState::Cancelled &&
                                 leftC > 0 && static_cast<uint64_t>(kFiles - leftC) == cancelSnap.doneFiles &&
                                 cancelSnap.errors.empty();
        tm.SetDeleteItemDelayForTesting(0);

        const std::wstring parkedDir = baseDir + L"\\t17_parked";
        CreateDirectoryW(parkedDir.c_str(), nullptr);
        PathUtils::WriteFileBytes(parkedDir + L"\\stay.txt", "s", 1);
        const int parkedId = tm.EnqueueDelete({ parkedDir }, true, nullptr, true);
        Sleep(200);
        TransferJobSnapshot parkedSnap;
        const bool parked = FindJobSnapshot(tm, parkedId, parkedSnap) && parkedSnap.state == TransferJobState::Paused &&
                            existsOnDisk(parkedDir + L"\\stay.txt");
        tm.CancelOrRemoveJob(parkedId);
        Sleep(100);
        const bool neverRan = existsOnDisk(parkedDir + L"\\stay.txt");
        // Even a job dropped before it ran reports back, so the window can show its items again
        bool droppedJobReported = false;
        for (const auto& ev : tm.TakeCompletionEvents()) {
            if (ev.jobId == parkedId && ev.op == TransferOp::Delete &&
                ev.finalState == TransferJobState::Cancelled && ev.sources.size() == 1) {
                droppedJobReported = true;
            }
        }

        wchar_t detail[288] = {};
        swprintf_s(detail, L"pauseHolds=%d (done %llu=%llu, left %d=%d), resumed=%d, cancelStops=%d (left %d, done %llu), parked=%d, neverRan=%d, droppedJobReported=%d",
            pauseHolds ? 1 : 0, static_cast<unsigned long long>(doneA), static_cast<unsigned long long>(doneB), leftA, leftB,
            resumed ? 1 : 0, cancelStops ? 1 : 0, leftC, static_cast<unsigned long long>(cancelSnap.doneFiles),
            parked ? 1 : 0, neverRan ? 1 : 0, droppedJobReported ? 1 : 0);
        tc.Record(pauseHolds && cancelStops && parked && neverRan && droppedJobReported,
            L"Stage13.Test17_Delete_Pause_Resume_Cancel", detail);
    }

    // Test 13.18: a file another program holds open is reported (once, with its real error), everything
    // else goes, and "retry" finishes the job after the file is released
    {
        const std::wstring dir = baseDir + L"\\t18_lock";
        CreateDirectoryW(dir.c_str(), nullptr);
        CreateDirectoryW((dir + L"\\sub").c_str(), nullptr);
        PathUtils::WriteFileBytes(dir + L"\\a.txt", "a", 1);
        PathUtils::WriteFileBytes(dir + L"\\sub\\other.txt", "o", 1);
        const std::wstring locked = dir + L"\\sub\\locked.bin";
        PathUtils::WriteFileBytes(locked, "L", 1);
        HANDLE hold = CreateFileW(locked.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);

        TransferConfig cfg;
        cfg.maxAutoRetries = 1;
        const int jid = tm.EnqueueDelete({ dir }, true, &cfg);
        const bool waited1 = tm.WaitForJob(jid, 30000);
        TransferJobSnapshot s1;
        const bool have1 = FindJobSnapshot(tm, jid, s1);
        const bool reported = hold != INVALID_HANDLE_VALUE && waited1 && have1 &&
                              s1.state == TransferJobState::CompletedWithErrors && s1.errors.size() == 1 &&
                              s1.errors[0].win32Error == ERROR_SHARING_VIOLATION &&
                              PathUtils::NormalizePathKey(s1.errors[0].srcPath) == PathUtils::NormalizePathKey(locked);
        const bool restGone = !existsOnDisk(dir + L"\\a.txt") && !existsOnDisk(dir + L"\\sub\\other.txt");
        const bool lockedKept = existsOnDisk(locked);

        if (hold != INVALID_HANDLE_VALUE) CloseHandle(hold);
        const bool retried = tm.RetryFailedInJob(jid);
        const bool waited2 = tm.WaitForJob(jid, 30000);
        TransferJobSnapshot s2;
        const bool have2 = FindJobSnapshot(tm, jid, s2);
        const bool finished = retried && waited2 && have2 && s2.state == TransferJobState::Completed &&
                              s2.errors.empty() && s2.doneFiles == s2.totalFiles && !existsOnDisk(dir);

        wchar_t detail[224] = {};
        swprintf_s(detail, L"reported=%d (errors=%zu, code=%lu), restGone=%d, lockedKept=%d, retryFinished=%d (%llu/%llu)",
            reported ? 1 : 0, s1.errors.size(), s1.errors.empty() ? 0UL : s1.errors[0].win32Error,
            restGone ? 1 : 0, lockedKept ? 1 : 0, finished ? 1 : 0,
            static_cast<unsigned long long>(s2.doneFiles), static_cast<unsigned long long>(s2.totalFiles));
        tc.Record(reported && restGone && lockedKept && finished, L"Stage13.Test18_Delete_LockedFile_Reported_Then_Retry", detail);
    }

    // Test 13.19: a selection that names a folder and a file inside it, a plain file and something that is
    // already gone; plus the engine's synchronous form
    {
        const std::wstring dir = baseDir + L"\\t19_mixed";
        CreateDirectoryW(dir.c_str(), nullptr);
        CreateDirectoryW((dir + L"\\folder").c_str(), nullptr);
        CreateDirectoryW((dir + L"\\folder\\sub").c_str(), nullptr);
        PathUtils::WriteFileBytes(dir + L"\\folder\\f1.txt", "1", 1);
        PathUtils::WriteFileBytes(dir + L"\\folder\\sub\\f2.txt", "2", 1);
        PathUtils::WriteFileBytes(dir + L"\\single.txt", "3", 1);

        const int jid = tm.EnqueueDelete({ dir + L"\\folder", dir + L"\\folder\\sub\\f2.txt", dir + L"\\single.txt",
                                           dir + L"\\was_never_here.txt", dir + L"\\FOLDER\\" }, true);
        const bool waited = tm.WaitForJob(jid, 30000);
        TransferJobSnapshot snap;
        const bool have = FindJobSnapshot(tm, jid, snap);
        const bool jobOk = waited && have && snap.state == TransferJobState::Completed && snap.errors.empty() &&
                           snap.sources.size() == 3 && snap.doneFiles == 5 && snap.totalFiles == 5 &&
                           !existsOnDisk(dir + L"\\folder") && !existsOnDisk(dir + L"\\single.txt") && existsOnDisk(dir);

        CreateDirectoryW((dir + L"\\now").c_str(), nullptr);
        PathUtils::WriteFileBytes(dir + L"\\now\\ro.txt", "r", 1);
        SetFileAttributesW((dir + L"\\now\\ro.txt").c_str(), FILE_ATTRIBUTE_READONLY);
        const bool nowTree = TransferManager::DeleteTreeNow(dir + L"\\now") && !existsOnDisk(dir + L"\\now");
        const bool nowMissing = TransferManager::DeleteTreeNow(dir + L"\\now");   // already gone counts as done

        // A path that runs through a file (an entry shown inside an archive) never was an item on disk.
        // That is an error to report, not a delete to announce.
        const std::wstring container = dir + L"\\container.zip";
        PathUtils::WriteFileBytes(container, "PK", 2);
        const int insideId = tm.EnqueueDelete({ container + L"\\docs\\inner.txt" }, true);
        const bool insideWaited = tm.WaitForJob(insideId, 30000);
        TransferJobSnapshot insideSnap;
        const bool insideReported = insideWaited && FindJobSnapshot(tm, insideId, insideSnap) &&
                                    insideSnap.state == TransferJobState::CompletedWithErrors &&
                                    insideSnap.errors.size() == 1 && insideSnap.errors[0].win32Error == ERROR_DIRECTORY &&
                                    existsOnDisk(container);

        wchar_t detail[224] = {};
        swprintf_s(detail, L"job=%d (sources=%zu, items=%llu/%llu, errors=%zu), nowTree=%d, nowMissing=%d, insideArchiveReported=%d",
            jobOk ? 1 : 0, snap.sources.size(), static_cast<unsigned long long>(snap.doneFiles),
            static_cast<unsigned long long>(snap.totalFiles), snap.errors.size(), nowTree ? 1 : 0, nowMissing ? 1 : 0,
            insideReported ? 1 : 0);
        tc.Record(jobOk && nowTree && nowMissing && insideReported,
            L"Stage13.Test19_Delete_NestedSelection_MissingItems_And_SyncForm", detail);
    }

    // Test 13.20: a Recycle Bin delete really ends up in the bin with its content intact. Where the volume has
    // no usable bin, the engine has to report that and keep the file; deleting it for good is never acceptable.
    {
        const std::wstring rDir = baseDir + L"\\t20_recycle";
        CreateDirectoryW(rDir.c_str(), nullptr);
        wchar_t longBuf[1024] = {};
        const std::wstring rDirLong = (GetLongPathNameW(rDir.c_str(), longBuf, 1024) > 0) ? std::wstring(longBuf) : rDir;
        const std::wstring rFile = rDirLong + L"\\e2_selftest_recycle_" + std::to_wstring(GetTickCount64()) + L".txt";
        const std::string body = "Explorer2 self-test: this file went to the Recycle Bin and was taken out again.";
        PathUtils::WriteFileBytes(rFile, body.data(), body.size());

        const int jid = tm.EnqueueDelete({ rFile }, false);
        const bool waited = tm.WaitForJob(jid, 30000);
        TransferJobSnapshot snap;
        const bool have = FindJobSnapshot(tm, jid, snap);
        const bool stillThere = existsOnDisk(rFile);

        bool ok = false;
        std::wstring detail;
        if (waited && have && snap.state == TransferJobState::Completed && !stillThere) {
            std::wstring infoFile, dataFile;
            bool inBin = false;
            for (int i = 0; i < 40 && !inBin; ++i) {
                inBin = FindRecycleBinRecord(rFile, infoFile, dataFile);
                if (!inBin) Sleep(50);
            }
            std::vector<uint8_t> back;
            const bool sameContent = inBin && PathUtils::ReadFileBytes(dataFile, 4096, back) &&
                                     back.size() == body.size() && memcmp(back.data(), body.data(), body.size()) == 0;
            if (inBin) {
                // Take the test file out of the user's Recycle Bin again
                DeleteFileW(infoFile.c_str());
                DeleteFileW(dataFile.c_str());
            }
            ok = inBin && sameContent && snap.recycle && snap.doneFiles == 1 && snap.errors.empty();
            detail = L"recycled: inBin=" + std::to_wstring(inBin) + L", contentIntact=" + std::to_wstring(sameContent);
        } else if (waited && have && snap.state == TransferJobState::CompletedWithErrors && stillThere) {
            ok = true;
            detail = L"no usable Recycle Bin on this volume: reported and kept, not deleted for good";
            DeleteFileW(rFile.c_str());
        } else {
            detail = L"unexpected: waited=" + std::to_wstring(waited) + L", state=" +
                     std::to_wstring(have ? static_cast<int>(snap.state) : -1) + L", stillThere=" + std::to_wstring(stillThere) +
                     (have && !snap.errors.empty() ? (L", error=" + snap.errors[0].message) : std::wstring());
        }
        tc.Record(ok, L"Stage13.Test20_Delete_RecycleBin_RoundTrip_NeverPermanent", detail);
    }

    // Test 13.20b: Network shares (UNC / DRIVE_REMOTE) report PathHasNoRecycleBin == true, and permanent delete
    // cleanly removes customized SYSTEM+READONLY+HIDDEN folder trees (e.g. "Pobrane z ..." with desktop.ini).
    {
        const bool uncDetected =
            TransferManager::PathHasNoRecycleBin(L"\\\\nas01\\public\\Pobrane z\\folder1") &&
            TransferManager::PathHasNoRecycleBin(L"\\\\?\\UNC\\nas01\\public\\Pobrane z\\folder2") &&
            !TransferManager::PathHasNoRecycleBin(L"ftp://user@host/dir/file.bin") &&
            (GetDriveTypeW(L"C:\\") != DRIVE_FIXED || !TransferManager::PathHasNoRecycleBin(L"C:\\Users\\test\\file.txt"));

        const std::wstring sysDir = baseDir + L"\\t20b_Pobrane_z_NAS";
        const std::wstring subDir = sysDir + L"\\SubFolder_System";
        CreateDirectoryW(sysDir.c_str(), nullptr);
        CreateDirectoryW(subDir.c_str(), nullptr);
        const std::wstring deskIni = subDir + L"\\desktop.ini";
        PathUtils::WriteFileBytes(deskIni, "[.ShellClassInfo]\r\n", 19);
        SetFileAttributesW(deskIni.c_str(), FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_READONLY);
        SetFileAttributesW(subDir.c_str(), FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_READONLY);
        SetFileAttributesW(sysDir.c_str(), FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_READONLY);

        const int jid = tm.EnqueueDelete({ sysDir }, true);
        const bool waited = tm.WaitForJob(jid, 15000);
        TransferJobSnapshot snap;
        const bool have = FindJobSnapshot(tm, jid, snap);
        const bool gone = !existsOnDisk(sysDir);
        const bool ok = uncDetected && waited && have && snap.state == TransferJobState::Completed && gone && snap.errors.empty();
        std::wstring detail = L"unc=" + std::to_wstring(uncDetected) + L", waited=" + std::to_wstring(waited) +
                              L", state=" + std::to_wstring(have ? static_cast<int>(snap.state) : -1) +
                              L", gone=" + std::to_wstring(gone) +
                              (have && !snap.errors.empty() ? (L", err=" + snap.errors[0].message) : std::wstring());
        tc.Record(ok, L"Stage13.Test20b_Delete_NetworkNoRecycleBinAndSystemReadOnlyFolderTree", detail);
    }

    // Test 13.20c: Address-bar "Kosz" / "Recycle Bin" aliases, Win7 v1 + Win10/11 v2 $I record parsing,
    // collision-safe Restore (recreating missing parent folders), permanent $R+$I purge, and live RECYCLE_BIN listing.
    {
        const std::wstring subRelDir = baseDir + L"\\t20c_relsub";
        CreateDirectoryW(subRelDir.c_str(), nullptr);

        const bool aliasOk =
            FileEngine::ResolveAddressInput(L"Kosz") == L"RECYCLE_BIN" &&
            FileEngine::ResolveAddressInput(L"  kosz  ") == L"RECYCLE_BIN" &&
            FileEngine::ResolveAddressInput(L"\"KOSZ\"") == L"RECYCLE_BIN" &&
            FileEngine::ResolveAddressInput(L"Recycle Bin") == L"RECYCLE_BIN" &&
            FileEngine::ResolveAddressInput(L"dustbin") == L"RECYCLE_BIN" &&
            FileEngine::ResolveAddressInput(L"shell:RecycleBinFolder") == L"RECYCLE_BIN" &&
            FileEngine::ResolveAddressInput(L"::{645FF040-5081-101B-9F08-00AA002F954E}") == L"RECYCLE_BIN" &&
            FileEngine::ResolveAddressInput(L"Ten komputer") == L"THIS_PC" &&
            FileEngine::ResolveAddressInput(L"This PC") == L"THIS_PC" &&
            PathUtils::NormalizePathKey(FileEngine::ResolveAddressInput(L"t20c_relsub", baseDir)) == PathUtils::NormalizePathKey(subRelDir);

        // Synthetic Win7 Version 1 (544-byte) and Win10+ Version 2 $I metadata + scratch $Recycle.Bin restore/purge
        const std::wstring mockBin = baseDir + L"\\$Recycle.Bin\\S-1-5-21-TEST";
        CreateDirectoryW((baseDir + L"\\$Recycle.Bin").c_str(), nullptr);
        CreateDirectoryW(mockBin.c_str(), nullptr);

        const std::wstring missingParentTarget = baseDir + L"\\t20c_restored_parent\\nested\\raport_v1.txt";
        std::vector<uint8_t> v1Bytes(544, 0);
        const uint64_t ver1 = 1, sz1 = 12;
        FILETIME ftNow = {};
        GetSystemTimeAsFileTime(&ftNow);
        std::memcpy(v1Bytes.data(), &ver1, 8);
        std::memcpy(v1Bytes.data() + 8, &sz1, 8);
        std::memcpy(v1Bytes.data() + 16, &ftNow, 8);
        std::memcpy(v1Bytes.data() + 24, missingParentTarget.c_str(),
                    std::min<size_t>((missingParentTarget.size() + 1) * sizeof(wchar_t), 520));

        RecycleBinRecord parsedV1;
        RecycleBinRecord badRec;
        const bool parseV1Ok =
            FileEngine::ParseRecycleBinInfoBytes(v1Bytes, parsedV1) &&
            parsedV1.version == 1 && parsedV1.fileSize == 12 &&
            parsedV1.originalPath == missingParentTarget &&
            !FileEngine::ParseRecycleBinInfoBytes({ 1, 2, 3 }, badRec);

        const std::wstring v1Info = mockBin + L"\\$IA1B2C3.txt";
        const std::wstring v1Data = mockBin + L"\\$RA1B2C3.txt";
        PathUtils::WriteFileBytes(v1Info, v1Bytes.data(), v1Bytes.size());
        PathUtils::WriteFileBytes(v1Data, "hello_win7_1", 12);

        std::wstring restored1;
        const bool restore1Ok =
            FileEngine::RestoreRecycleBinItem(v1Data, Lang::PL, restored1) &&
            PathUtils::NormalizePathKey(restored1) == PathUtils::NormalizePathKey(missingParentTarget) &&
            existsOnDisk(missingParentTarget) && !existsOnDisk(v1Data) && !existsOnDisk(v1Info);

        // Collision test with Version 2 record when missingParentTarget already exists
        std::vector<uint8_t> v2Bytes(28 + (missingParentTarget.size() + 1) * sizeof(wchar_t), 0);
        const uint64_t ver2 = 2, sz2 = 12;
        const uint32_t chars2 = static_cast<uint32_t>(missingParentTarget.size() + 1);
        std::memcpy(v2Bytes.data(), &ver2, 8);
        std::memcpy(v2Bytes.data() + 8, &sz2, 8);
        std::memcpy(v2Bytes.data() + 16, &ftNow, 8);
        std::memcpy(v2Bytes.data() + 24, &chars2, 4);
        std::memcpy(v2Bytes.data() + 28, missingParentTarget.c_str(), chars2 * sizeof(wchar_t));

        const std::wstring v2Info = mockBin + L"\\$ID4E5F6.txt";
        const std::wstring v2Data = mockBin + L"\\$RD4E5F6.txt";
        PathUtils::WriteFileBytes(v2Info, v2Bytes.data(), v2Bytes.size());
        PathUtils::WriteFileBytes(v2Data, "hello_win10!", 12);

        std::wstring restored2;
        const bool restore2Ok =
            FileEngine::RestoreRecycleBinItem(v2Data, Lang::PL, restored2) &&
            PathUtils::NormalizePathKey(restored2) != PathUtils::NormalizePathKey(missingParentTarget) &&
            restored2.find(L"przywrócony") != std::wstring::npos &&
            existsOnDisk(restored2) && existsOnDisk(missingParentTarget) && !existsOnDisk(v2Info);

        // Permanent purge of recycled folder tree + $I sidecar
        const std::wstring pInfo = mockBin + L"\\$IPURGE1";
        const std::wstring pData = mockBin + L"\\$RPURGE1";
        PathUtils::WriteFileBytes(pInfo, v2Bytes.data(), v2Bytes.size());
        CreateDirectoryW(pData.c_str(), nullptr);
        PathUtils::WriteFileBytes(pData + L"\\inner.bin", "xyz", 3);
        const bool purgeOk =
            FileEngine::DeleteRecycleBinItemPermanently(pData) &&
            !existsOnDisk(pData) && !existsOnDisk(pInfo);

        // Live Windows Recycle Bin enumeration + Restore round-trip (when volume has an active Recycle Bin)
        bool liveRoundTripOk = true;
        {
            wchar_t longBuf[1024] = {};
            const std::wstring baseLong = (GetLongPathNameW(baseDir.c_str(), longBuf, 1024) > 0) ? std::wstring(longBuf) : baseDir;
            const std::wstring liveFile = baseLong + L"\\e2_kosz_enum_" + std::to_wstring(GetTickCount64()) + L".txt";
            PathUtils::WriteFileBytes(liveFile, "kosz_live_test", 14);
            const int jid = tm.EnqueueDelete({ liveFile }, false);
            if (tm.WaitForJob(jid, 20000) && !existsOnDisk(liveFile)) {
                FileEngine fe;
                auto binEntries = fe.EnumerateDirectory(L"RECYCLE_BIN", true, true, Lang::PL);
                std::wstring foundDataPath;
                for (const auto& be : binEntries) {
                    if (PathUtils::NormalizePathKey(be.originalPath) == PathUtils::NormalizePathKey(liveFile)) {
                        foundDataPath = be.fullPath;
                        break;
                    }
                }
                std::wstring liveRestored;
                liveRoundTripOk = !foundDataPath.empty() &&
                                  FileEngine::RestoreRecycleBinItem(foundDataPath, Lang::PL, liveRestored) &&
                                  existsOnDisk(liveFile);
            }
            DeleteFileW(liveFile.c_str());
        }

        const bool ok = aliasOk && parseV1Ok && restore1Ok && restore2Ok && purgeOk && liveRoundTripOk;
        wchar_t detail[200] = {};
        swprintf_s(detail, L"alias=%d, v1=%d, rest1=%d, rest2=%d, purge=%d, live=%d",
                   aliasOk ? 1 : 0, parseV1Ok ? 1 : 0, restore1Ok ? 1 : 0,
                   restore2Ok ? 1 : 0, purgeOk ? 1 : 0, liveRoundTripOk ? 1 : 0);
        tc.Record(ok, L"Stage13.Test20c_RecycleBin_KoszAddressAliasAndV1V2RestorePurge", detail);
    }

    // Test 13.20d: a folder (with a file in it) in the Recycle Bin: listed there, restored from there whole, and
    // after a second delete brought back with Ctrl+Z, which takes it out of the bin again (no undo copy can be made
    // of a folder: only files had undo). A forum user on Linux could not get deleted folders back. Where the drive
    // has no usable bin the delete is reported and the folder kept, and there is nothing more to test.
    {
        const std::wstring made = baseDir + L"\\t20d_folder_" + std::to_wstring(GetTickCount64());
        CreateDirectoryW(made.c_str(), nullptr);
        wchar_t longBuf[1024] = {};
        const std::wstring folder = (GetLongPathNameW(made.c_str(), longBuf, 1024) > 0) ? std::wstring(longBuf) : made;
        const std::wstring inner = folder + L"\\inside.txt";
        PathUtils::WriteFileBytes(inner, "t20d", 4);

        const int jid = tm.EnqueueDelete({ folder }, false);
        const bool waited = tm.WaitForJob(jid, 30000);
        TransferJobSnapshot snap;
        const bool have = FindJobSnapshot(tm, jid, snap);
        const bool noBin = waited && have && snap.state == TransferJobState::CompletedWithErrors && existsOnDisk(inner);
        bool listed = false, restored = false, undone = false;
        if (!noBin && waited && !existsOnDisk(folder)) {
            FileEngine fe;
            std::wstring dataPath;
            for (const FileEntry& be : fe.EnumerateDirectory(L"RECYCLE_BIN", true, true, Lang::PL)) {
                if (be.isDirectory && PathUtils::NormalizePathKey(be.originalPath) == PathUtils::NormalizePathKey(folder)) dataPath = be.fullPath;
            }
            listed = !dataPath.empty();
            std::wstring back;
            restored = listed && FileEngine::RestoreRecycleBinItem(dataPath, Lang::PL, back) && existsOnDisk(inner);
            if (restored) {
                // Again as the window does it: the undo record first, then the delete job, then Ctrl+Z
                fe.BeginDelete({ folder }, false);
                const int jid2 = tm.EnqueueDelete({ folder }, false);
                const bool gone2 = tm.WaitForJob(jid2, 30000) && !existsOnDisk(folder);
                fe.EndDelete({ folder });
                std::wstring restoredDir;
                undone = gone2 && fe.UndoLastDelete(restoredDir) && existsOnDisk(inner);
            }
        }
        TransferManager::DeleteTreeNow(folder);      // nothing of the test stays behind, nor in the bin
        tc.Record(noBin || (listed && restored && undone), L"Stage13.Test20d_RecycleBin_Folder_RestoredFromBin_And_ByUndo",
                  noBin ? std::wstring(L"no usable Recycle Bin on this drive: reported and kept")
                        : (L"listed=" + std::to_wstring(listed ? 1 : 0) + L", restored=" + std::to_wstring(restored ? 1 : 0) +
                           L", undone=" + std::to_wstring(undone ? 1 : 0)));
    }

#ifndef _WIN32
    // Test 13.20e: a drive's own trash, as on a USB stick or another partition: "<top>/.Trash-<uid>", with Path=
    // relative to the drive's top folder (the item finds its place when the stick is mounted elsewhere next time),
    // its .trashinfo found from the item and the item restored by the Recycle Bin view's code. A scratch folder stands
    // in for the drive's top folder (a test cannot mount one). With a sticky "<top>/.Trash" (made by an
    // administrator) the trash is "<top>/.Trash/<uid>". Before this, an item on another drive had no bin at all.
    {
        std::string top = Explorer2::Compat::NativePath((baseDir + L"\\t20e_drive_" + std::to_wstring(GetTickCount64())).c_str());
        LinuxTrash::MakePrivateDirs(top + "/photos/2026");
        char realBuf[PATH_MAX] = {};
        if (::realpath(top.c_str(), realBuf)) top = realBuf;    // MoveToTrash writes the resolved path
        const std::string uid = std::to_string(::geteuid());
        const std::wstring photo = PathUtils::Utf8ToWide(top + "/photos/2026/a b.jpg");
        PathUtils::WriteFileBytes(photo, "jpeg", 4);

        const std::string trash = LinuxTrash::TopDirTrash(top, true);
        const bool trashOk = trash == top + "/.Trash-" + uid && LinuxTrash::RelativePathBase(trash) == top;
        const bool moved = trashOk && LinuxTrash::MoveToTrash(top + "/photos/2026/a b.jpg", trash) == 0 && !existsOnDisk(photo);
        std::vector<uint8_t> info;
        PathUtils::ReadFileBytes(PathUtils::Utf8ToWide(trash + "/info/a b.jpg.trashinfo"), 4096, info);
        const std::string infoText(info.begin(), info.end());
        const bool relative = moved && infoText.find("\nPath=photos/2026/a%20b.jpg\n") != std::string::npos;
        const std::wstring dataPath = PathUtils::Utf8ToWide(trash + "/files/a b.jpg");
        std::wstring infoPathW, back;
        const bool companion = FileEngine::GetRecycleBinCompanionInfoPath(dataPath, infoPathW) &&
                               infoPathW == PathUtils::Utf8ToWide(trash + "/info/a b.jpg.trashinfo");
        const bool restored = companion && FileEngine::RestoreRecycleBinItem(dataPath, Lang::PL, back) &&
                              back == photo && existsOnDisk(photo);

        const std::string top2 = top + "_shared";
        LinuxTrash::MakePrivateDirs(top2 + "/.Trash");
        ::chmod((top2 + "/.Trash").c_str(), 01777);
        const bool shared = LinuxTrash::TopDirTrash(top2, true) == top2 + "/.Trash/" + uid;

        TransferManager::DeleteTreeNow(PathUtils::Utf8ToWide(top));
        TransferManager::DeleteTreeNow(PathUtils::Utf8ToWide(top2));
        tc.Record(trashOk && moved && relative && companion && restored && shared, L"Stage13.Test20e_LinuxTrash_DriveOwnTrash_RelativePathRestored",
                  L"trash=" + std::to_wstring(trashOk ? 1 : 0) + L", moved=" + std::to_wstring(moved ? 1 : 0) +
                  L", relative=" + std::to_wstring(relative ? 1 : 0) + L", companion=" + std::to_wstring(companion ? 1 : 0) +
                  L", restored=" + std::to_wstring(restored ? 1 : 0) + L", sharedTrash=" + std::to_wstring(shared ? 1 : 0));
    }
#endif

    // Test 13.20f: Ctrl+Z after a file went to the Recycle Bin takes it out of the bin too (forum #44: restored files
    // were still in the trash on Linux, so each was there twice; Windows did the same). The undo copy is a second name
    // of the deleted file, so only the bin entry that is that very file goes: an older file deleted from the same
    // place under the same name stays in the bin. Where the drive has no usable bin there is nothing to test.
    {
        const std::wstring made = baseDir + L"\\t20f_" + std::to_wstring(GetTickCount64());
        CreateDirectoryW(made.c_str(), nullptr);
        wchar_t longBuf[1024] = {};
        const std::wstring folder = (GetLongPathNameW(made.c_str(), longBuf, 1024) > 0) ? std::wstring(longBuf) : made;
        const std::wstring file = folder + L"\\notes.txt";
        FileEngine fe;
        auto binEntriesOf = [&fe, &file]() {
            std::vector<std::wstring> out;
            for (const FileEntry& be : fe.EnumerateDirectory(L"RECYCLE_BIN", true, true, Lang::PL)) {
                if (!be.isDirectory && PathUtils::NormalizePathKey(be.originalPath) == PathUtils::NormalizePathKey(file)) out.push_back(be.fullPath);
            }
            return out;
        };

        // An older file of the same name goes to the bin first, with no undo record
        PathUtils::WriteFileBytes(file, "older", 5);
        const int jidOld = tm.EnqueueDelete({ file }, false);
        const bool oldGone = tm.WaitForJob(jidOld, 30000) && !existsOnDisk(file);
        const std::vector<std::wstring> before = oldGone ? binEntriesOf() : std::vector<std::wstring>();
        const bool noBin = before.size() != 1;

        bool twoInBin = false, undone = false, contentOk = false, binTaken = false, olderKept = false;
        if (!noBin) {
            PathUtils::WriteFileBytes(file, "newer", 5);
            // As the window does it: the undo record first, then the delete job, then Ctrl+Z
            fe.BeginDelete({ file }, false);
            const int jid = tm.EnqueueDelete({ file }, false);
            const bool gone = tm.WaitForJob(jid, 30000) && !existsOnDisk(file);
            fe.EndDelete({ file });
            twoInBin = gone && binEntriesOf().size() == 2;
            std::wstring restoredDir;
            undone = twoInBin && fe.UndoLastDelete(restoredDir) && existsOnDisk(file);
            std::vector<uint8_t> bytes;
            PathUtils::ReadFileBytes(file, 64, bytes);
            contentOk = undone && std::string(bytes.begin(), bytes.end()) == "newer";
            const std::vector<std::wstring> after = binEntriesOf();
            binTaken = undone && after.size() == 1;
            olderKept = binTaken && after[0] == before[0];
        }
        for (const std::wstring& p : binEntriesOf()) FileEngine::DeleteRecycleBinItemPermanently(p);   // nothing stays in the bin
        TransferManager::DeleteTreeNow(folder);
        tc.Record(noBin || (undone && contentOk && binTaken && olderKept), L"Stage13.Test20f_RecycleBin_UndoOfFileDelete_TakesItOutOfTheBin",
                  noBin ? std::wstring(L"no usable Recycle Bin on this drive")
                        : (L"twoInBin=" + std::to_wstring(twoInBin ? 1 : 0) + L", undone=" + std::to_wstring(undone ? 1 : 0) +
                           L", content=" + std::to_wstring(contentOk ? 1 : 0) + L", binTaken=" + std::to_wstring(binTaken ? 1 : 0) +
                           L", olderKept=" + std::to_wstring(olderKept ? 1 : 0)));
    }

    // Test 13.21: a file that appears in a folder after the folder was listed (a thumbnail cache, a log,
    // a late download) does not leave the folder behind: the engine takes a second pass
    {
        const std::wstring dir = baseDir + L"\\t21_late";
        CreateDirectoryW(dir.c_str(), nullptr);
        CreateDirectoryW((dir + L"\\listed_empty").c_str(), nullptr);
        for (int i = 0; i < 40; ++i) {
            wchar_t nm[32] = {};
            swprintf_s(nm, L"\\l_%02d.tmp", i);
            PathUtils::WriteFileBytes(dir + nm, "l", 1);
        }

        tm.SetDeleteItemDelayForTesting(5);
        const int jid = tm.EnqueueDelete({ dir }, true);
        bool deleting = false;
        for (int i = 0; i < 2000 && !deleting; ++i) {
            TransferJobSnapshot s;
            deleting = FindJobSnapshot(tm, jid, s) && s.doneFiles >= 3;
            if (!deleting) Sleep(5);
        }
        // The folder was listed as empty; now something lands in it while the job is busy elsewhere
        const bool arrived = deleting && PathUtils::WriteFileBytes(dir + L"\\listed_empty\\arrived_late.txt", "late", 4);
        const bool waited = tm.WaitForJob(jid, 30000);
        tm.SetDeleteItemDelayForTesting(0);

        TransferJobSnapshot snap;
        const bool have = FindJobSnapshot(tm, jid, snap);
        const bool ok = arrived && waited && have && snap.state == TransferJobState::Completed &&
                        snap.errors.empty() && !existsOnDisk(dir);
        wchar_t detail[160] = {};
        swprintf_s(detail, L"arrivedMidJob=%d, state=%d, errors=%zu, gone=%d",
            arrived ? 1 : 0, have ? static_cast<int>(snap.state) : -1, snap.errors.size(), existsOnDisk(dir) ? 0 : 1);
        if (existsOnDisk(dir)) RemoveTestTreeRecursive(dir);
        tc.Record(ok, L"Stage13.Test21_Delete_LateArrivals_SecondPass", detail);
    }

    // Test 13.22: the hidden copies kept for Ctrl+Z. What an earlier session left behind is removed at the
    // next start; the copies of a running session, this session's own and anything foreign are not touched.
    {
        const std::wstring root = baseDir + L"\\t22_undo_staging";
        CreateDirectoryW(root.c_str(), nullptr);
        auto put = [&](const wchar_t* rel) { PathUtils::WriteFileBytes(root + L"\\" + rel, "u", 1); };
        auto makeDir = [&](const wchar_t* rel) { CreateDirectoryW((root + L"\\" + rel).c_str(), nullptr); };

        put(L"undo_7_old_picture.png");            // kept the old way, directly in the staging folder
        makeDir(L"s_4242_1a2b3c");                 // abandoned session: no lock file
        put(L"s_4242_1a2b3c\\undo_1_a.txt");
        put(L"s_4242_1a2b3c\\undo_2_b.txt");
        makeDir(L"s_4243_ffff");                   // abandoned session: a lock file that nobody holds
        put(L"s_4243_ffff\\undo_1_c.txt");
        put(L"s_4243_ffff\\session.lock");
        makeDir(L"s_4244_abcd");                   // running session: its lock file is held open
        put(L"s_4244_abcd\\undo_1_live.txt");
        HANDLE liveLock = CreateFileW((root + L"\\s_4244_abcd\\session.lock").c_str(), GENERIC_WRITE, 0, nullptr,
                                      CREATE_ALWAYS, FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        makeDir(L"s_4245_own");                    // this session's own folder
        put(L"s_4245_own\\undo_1_mine.txt");
        put(L"notes.txt");                         // not Explorer2's
        makeDir(L"other");
        put(L"other\\x.txt");
        const std::wstring ownDir = root + L"\\s_4245_own";

        // A session folder that is only seconds old may belong to a session that is just starting
        const size_t removedYoung = FileEngine::SweepStaleUndoStaging(root, ownDir, 3600);
        const bool youngKept = existsOnDisk(root + L"\\s_4242_1a2b3c\\undo_1_a.txt") &&
                               !existsOnDisk(root + L"\\undo_7_old_picture.png");

        const size_t removed = FileEngine::SweepStaleUndoStaging(root, ownDir, 0);
        const bool staleGone = !existsOnDisk(root + L"\\s_4242_1a2b3c") && !existsOnDisk(root + L"\\s_4243_ffff");
        const bool liveKept = liveLock != INVALID_HANDLE_VALUE && existsOnDisk(root + L"\\s_4244_abcd\\undo_1_live.txt");
        const bool ownKept = existsOnDisk(root + L"\\s_4245_own\\undo_1_mine.txt");
        const bool foreignKept = existsOnDisk(root + L"\\notes.txt") && existsOnDisk(root + L"\\other\\x.txt");

        // When the running session ends, its lock file disappears with the handle and its copies are leftovers
        if (liveLock != INVALID_HANDLE_VALUE) CloseHandle(liveLock);
        const size_t removedAfterExit = FileEngine::SweepStaleUndoStaging(root, ownDir, 0);
        const bool liveGoneAfterExit = !existsOnDisk(root + L"\\s_4244_abcd");

        // The staging folder itself goes once nothing is left in it
        DeleteFileW((root + L"\\notes.txt").c_str());
        DeleteFileW((root + L"\\other\\x.txt").c_str());
        RemoveDirectoryW((root + L"\\other").c_str());
        const size_t removedLast = FileEngine::SweepStaleUndoStaging(root, L"", 0);
        const bool rootGone = !existsOnDisk(root);

        const bool ok = removedYoung == 1 && youngKept && removed == 2 && staleGone && liveKept && ownKept &&
                        foreignKept && removedAfterExit == 1 && liveGoneAfterExit && removedLast == 1 && rootGone;
        wchar_t detail[256] = {};
        swprintf_s(detail, L"removed=%zu+%zu+%zu+%zu, youngKept=%d, staleGone=%d, liveKept=%d, ownKept=%d, foreignKept=%d, liveGoneAfterExit=%d, folderGone=%d",
            removedYoung, removed, removedAfterExit, removedLast, youngKept ? 1 : 0, staleGone ? 1 : 0, liveKept ? 1 : 0,
            ownKept ? 1 : 0, foreignKept ? 1 : 0, liveGoneAfterExit ? 1 : 0, rootGone ? 1 : 0);
        if (!rootGone) RemoveTestTreeRecursive(root);
        tc.Record(ok, L"Stage13.Test22_Delete_UndoCopies_LeftoversRemoved_LiveKept", detail);
    }

    auto readSmallFile = [](const std::wstring& p) {
        std::vector<uint8_t> bytes;
        PathUtils::ReadFileBytes(p, 4096, bytes);
        return std::string(bytes.begin(), bytes.end());
    };

    // Test 13.23: unpacking an archive never replaces a file that is already in the destination, and an
    // entry whose name points outside the destination ("..", a drive) is refused instead of written
    {
        const std::wstring dir = baseDir + L"\\t23_extract";
        const std::wstring dest = dir + L"\\dest";
        CreateDirectoryW(dir.c_str(), nullptr);
        CreateDirectoryW(dest.c_str(), nullptr);
        CreateDirectoryW((dest + L"\\docs").c_str(), nullptr);
        PathUtils::WriteFileBytes(dest + L"\\docs\\readme.txt", "old", 3);

        auto bytesOf = [](const char* s) { return std::vector<uint8_t>(s, s + strlen(s)); };
        const std::vector<uint8_t> zip = BuildStoreZipForTest({
            { "docs/readme.txt", bytesOf("new") },
            { "docs/fresh.txt", bytesOf("fresh") },
            { "../outside.txt", bytesOf("escape 1") },
            { "docs/../../outside2.txt", bytesOf("escape 2") },
            { "C:/e2_selftest_absolute.txt", bytesOf("escape 3") },
        });
        const std::wstring zipPath = dir + L"\\bundle.zip";
        PathUtils::WriteFileBytes(zipPath, zip.data(), zip.size());

        size_t keptExisting = 0;
        size_t refused = 0;
        const bool extracted = ArchiveExplorer::ExtractEntireArchiveToFolder(zipPath, dest, &keptExisting, &refused);
        const bool oldKept = readSmallFile(dest + L"\\docs\\readme.txt") == "old";
        const bool newBeside = readSmallFile(dest + L"\\docs\\readme (2).txt") == "new";
        const bool freshOk = readSmallFile(dest + L"\\docs\\fresh.txt") == "fresh";
        const bool nothingOutside = !existsOnDisk(dir + L"\\outside.txt") && !existsOnDisk(dir + L"\\outside2.txt") &&
                                    !existsOnDisk(baseDir + L"\\outside2.txt") && !existsOnDisk(dest + L"\\outside.txt");

        wchar_t detail[192] = {};
        swprintf_s(detail, L"extracted=%d, oldKept=%d, newBeside=%d, fresh=%d, nothingOutside=%d, keptExisting=%zu, refused=%zu",
            extracted ? 1 : 0, oldKept ? 1 : 0, newBeside ? 1 : 0, freshOk ? 1 : 0, nothingOutside ? 1 : 0, keptExisting, refused);
        tc.Record(extracted && oldKept && newBeside && freshOk && nothingOutside && keptExisting == 1 && refused == 3,
            L"Stage13.Test23_Extract_KeepsExistingFiles_And_StaysInsideDestination", detail);
    }

    // Test 13.24: undoing a delete never replaces what is in the old place by then
    {
        const std::wstring dir = baseDir + L"\\t24_undo";
        CreateDirectoryW(dir.c_str(), nullptr);
        const std::wstring report = dir + L"\\report.txt";
        const std::wstring untouched = dir + L"\\untouched.txt";
        PathUtils::WriteFileBytes(report, "first version", 13);
        PathUtils::WriteFileBytes(untouched, "still here", 10);

        FileEngine fe;
        fe.Initialize(nullptr);
        std::wstring restoredDir;

        // 1) The file is deleted, and a new file takes its name before the user asks for the old one back
        fe.BeginDelete({ report }, false);
        DeleteFileW(report.c_str());                                   // stands in for the move to the Recycle Bin
        PathUtils::WriteFileBytes(report, "second version", 14);
        const bool undone = fe.UndoLastDelete(restoredDir);
        const bool newUntouched = readSmallFile(report) == "second version";
        const bool oldBeside = readSmallFile(dir + L"\\report (restored).txt") == "first version";

        // 2) The delete never went through, so the file is still in place: undo must not give it a second name
        fe.BeginDelete({ untouched }, false);
        const bool undoneInPlace = fe.UndoLastDelete(restoredDir);
        const bool noSecondName = readSmallFile(untouched) == "still here" && !existsOnDisk(dir + L"\\untouched (restored).txt");
        fe.EndDelete({ report, untouched });
        fe.Shutdown();

        if (!undone && !undoneInPlace) {
            // No undo copies can be kept on this drive (no hard links, or its root is not writable): nothing to test
            tc.Record(newUntouched, L"Stage13.Test24_Undo_NeverReplacesANewerFile", L"skipped: this drive keeps no undo copies");
        } else {
            wchar_t detail[160] = {};
            swprintf_s(detail, L"undone=%d, newerFileUntouched=%d, oldOneBeside=%d, inPlaceUndo=%d, noSecondName=%d",
                undone ? 1 : 0, newUntouched ? 1 : 0, oldBeside ? 1 : 0, undoneInPlace ? 1 : 0, noSecondName ? 1 : 0);
            tc.Record(undone && newUntouched && oldBeside && undoneInPlace && noSecondName,
                L"Stage13.Test24_Undo_NeverReplacesANewerFile", detail);
        }
    }

    // Test 13.25: damaged files. Four readers used to crash or run out of memory on these exact inputs
    // (found by tools/fuzz_samples.py); they now have to turn them down or read them, and without needing
    // the safety net. The safety net itself is checked with a reader that fails on purpose.
    {
        const std::wstring dir = baseDir + L"\\t25_damaged";
        CreateDirectoryW(dir.c_str(), nullptr);
        const std::wstring samples = GetTestDataDir();
        auto damagedCopy = [&](const wchar_t* sample, const std::function<bool(std::vector<uint8_t>&)>& damage, std::wstring& outPath) {
            std::vector<uint8_t> bytes;
            if (!PathUtils::ReadFileBytes(samples + L"\\" + sample, 8 * 1024 * 1024, bytes) || !damage(bytes)) return false;
            outPath = dir + L"\\damaged_" + sample;
            return PathUtils::WriteFileBytes(outPath, bytes.data(), bytes.size());
        };
        auto replaceText = [](std::vector<uint8_t>& bytes, const std::string& from, const std::string& to) {
            std::string text(bytes.begin(), bytes.end());
            const size_t at = text.find(from);
            if (at == std::string::npos) return false;
            text.replace(at, from.size(), to);
            bytes.assign(text.begin(), text.end());
            return true;
        };
        auto put32 = [](std::vector<uint8_t>& bytes, size_t at, uint32_t value) {
            if (at + 4 > bytes.size()) return false;
            memcpy(bytes.data() + at, &value, 4);
            return true;
        };

        const uint64_t stoppedBefore = ReaderGuard::StoppedCount();
        std::wstring md2Path, plyPath, xpmPath, aniPath;
        const bool prepared =
            damagedCopy(L"quake2_sphere.md2", [&](std::vector<uint8_t>& b) { return put32(b, 24, 0x7FFFFFFFu); }, md2Path) &&   // vertex count
            damagedCopy(L"octahedron_mesh.ply", [&](std::vector<uint8_t>& b) { return replaceText(b, "element vertex 6", "element vertex 99999999999"); }, plyPath) &&
            damagedCopy(L"hopper.xpm", [&](std::vector<uint8_t>& b) { return replaceText(b, "128 128 44 1", "128 128 4294967295 1"); }, xpmPath) &&
            damagedCopy(L"sample.ani", [&](std::vector<uint8_t>& b) { return put32(b, 82, 0xFFFFFFFFu); }, aniPath);         // image offset

        LoadedMesh3D md2Mesh, plyMesh;
        ExtendedImageInfo xpmImage, aniImage;
        bool readersBehaved = false;
        if (prepared) {
            Model3DViewer::InspectMeshFile(md2Path, md2Mesh);
            Model3DViewer::InspectMeshFile(plyPath, plyMesh);
            const bool xpmAccepted = ImageFormatLoader::DecodeImageFile(xpmPath, 512, xpmImage);
            ImageFormatLoader::DecodeImageFile(aniPath, 512, aniImage);
            readersBehaved = md2Mesh.vertices.size() < 100000 && plyMesh.vertices.size() < 1000 && !xpmAccepted &&
                             aniImage.bgraPixels.size() <= 256u * 256u * 4u;
        }
        const bool netNotNeeded = ReaderGuard::StoppedCount() == stoppedBefore;

        // The safety net: an exception that escapes a reader ends there and is put on record
        struct FailingReader {
            static bool Read(const std::wstring& path, int& out) try {
                out = 1;
                throw std::bad_alloc();
            } E2_READER_CATCH(L"Test reader", path, { out = -1; return false; })
        };
        int netOut = 0;
        const bool netReturned = !FailingReader::Read(L"deliberately_failing.bin", netOut) && netOut == -1;
        const bool netCounted = ReaderGuard::StoppedCount() == stoppedBefore + 1 && !ReaderGuard::LastMessage().empty();
        bool netLogged = false;
        for (const auto& entry : AppLog::Snapshot()) {
            if (entry.category == L"Reader" && entry.message.find(L"deliberately_failing.bin") != std::wstring::npos) netLogged = true;
        }

        wchar_t detail[224] = {};
        swprintf_s(detail, L"prepared=%d, readersBehaved=%d (md2 verts=%zu, ply verts=%zu), safetyNetNotNeeded=%d, safetyNet: returned=%d, counted=%d, logged=%d",
            prepared ? 1 : 0, readersBehaved ? 1 : 0, md2Mesh.vertices.size(), plyMesh.vertices.size(), netNotNeeded ? 1 : 0,
            netReturned ? 1 : 0, netCounted ? 1 : 0, netLogged ? 1 : 0);
        tc.Record(prepared && readersBehaved && netNotNeeded && netReturned && netCounted && netLogged,
            L"Stage13.Test25_DamagedFiles_TurnedDown_And_ReaderSafetyNet", detail);
    }

    // Test 13.26: the program ends without an error after a PDF page was shown. Windows' PDF library has to
    // be unloaded before the process ends (PdfViewer::ReleaseRenderer); left loaded, it frees its graphics
    // device during process teardown and Windows ends the program with exception 0x87A. Checked twice: in
    // this process the library is loaded by a page and gone after the release, and a process of its own
    // shows a page and then ends the way the program ends, which has to give exit code 0.
    {
        const std::wstring pdfPath = baseDir + L"\\t26_page.pdf";
        const bool wrote = WriteRenderablePdfForTest(pdfPath);
        auto libraryLoaded = []() { return GetModuleHandleW(L"Windows.Data.Pdf.dll") != nullptr; };
        std::vector<uint8_t> bgra;
        uint32_t w = 0, h = 0, pages = 0;
        const bool rendered = wrote && PdfViewer::RenderPdfPageToBgra(pdfPath, 0, 300, bgra, w, h, &pages) && w == 300;
        const bool loadedByPage = libraryLoaded();
        PdfViewer::ReleaseRenderer();
        const bool released = !libraryLoaded();
        const bool renderedAgain = PdfViewer::RenderPdfPageToBgra(pdfPath, 0, 300, bgra, w, h, &pages) && w == 300;
        PdfViewer::ReleaseRenderer();
        const bool releasedAgain = !libraryLoaded();

        const std::wstring report = baseDir + L"\\t26_child_report.txt";
        wchar_t exePath[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        std::wstring cmd = L"\"" + std::wstring(exePath) + L"\" --self-test pdf-exit-child \"" + report + L"\"";
        STARTUPINFOW si = {};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi = {};
        DWORD childExit = 0xFFFFFFFFu;
        bool childEnded = false;
        if (CreateProcessW(exePath, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            if (WaitForSingleObject(pi.hProcess, 60000) == WAIT_OBJECT_0) {
                childEnded = GetExitCodeProcess(pi.hProcess, &childExit) != 0;
            } else {
                TerminateProcess(pi.hProcess, 1);
            }
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        std::vector<uint8_t> reportBytes;
        PathUtils::ReadFileBytes(report, 4096, reportBytes);
        const std::string reportText(reportBytes.begin(), reportBytes.end());
        const bool childShowedPage = reportText.find("drew=1 rendered=1 libraryLoaded=1") != std::string::npos;

        wchar_t detail[256] = {};
        swprintf_s(detail, L"here: page=%d, libraryLoaded=%d, released=%d, pageAgain=%d, releasedAgain=%d; own process: ended=%d, page=%d, exitCode=0x%lX",
            rendered ? 1 : 0, loadedByPage ? 1 : 0, released ? 1 : 0, renderedAgain ? 1 : 0, releasedAgain ? 1 : 0,
            childEnded ? 1 : 0, childShowedPage ? 1 : 0, childExit);
        tc.Record(rendered && loadedByPage && released && renderedAgain && releasedAgain && childEnded && childShowedPage && childExit == 0,
            L"Stage13.Test26_PdfPage_ThenCleanExit_LibraryReleased", detail);
    }

    // Test 13.27: packed data that is damaged or ends too early. The unpacker used to read zeros past the
    // end of its input and to turn them into output until it hit its size limit: a damaged stream of 580
    // bytes produced 128 MB and held the PDF reader up for seconds (found by tools/fuzz_samples.py). It now
    // stops where the input ends, so it can never produce more than DEFLATE allows (1032 bytes per byte).
    {
        std::vector<uint8_t> pdf;
        const bool haveSample = PathUtils::ReadFileBytes(GetTestDataDir() + L"\\minimal_document.pdf", 8 * 1024 * 1024, pdf);
        // The sample's first stream: zlib data between "stream\n" and "endstream"
        size_t streamStart = 0, streamLen = 0;
        if (haveSample) {
            const std::string text(pdf.begin(), pdf.end());
            const size_t keyword = text.find("stream\n");
            const size_t end = (keyword == std::string::npos) ? std::string::npos : text.find("endstream", keyword);
            if (end != std::string::npos) {
                streamStart = keyword + 7;
                streamLen = end - streamStart;
                while (streamLen > 0 && (pdf[streamStart + streamLen - 1] == '\n' || pdf[streamStart + streamLen - 1] == '\r')) --streamLen;
            }
        }
        const bool haveStream = streamLen > 64 && streamStart < 90 && streamStart + streamLen <= pdf.size();
        const size_t mostPossible = streamLen * 1032 + 1024;

        std::vector<uint8_t> whole, fromDamaged, fromCut;
        bool wholeOk = false, damagedBounded = false, cutTurnedDown = false, pdfStillReadQuickly = false;
        ULONGLONG pdfMs = 0;
        if (haveStream) {
            wholeOk = ZipDeflate::InflateZlib(pdf.data() + streamStart, streamLen, whole) && !whole.empty() && whole.size() <= mostPossible;

            // The damage the robustness run found: a 32-bit value written over the block's code tables
            std::vector<uint8_t> damaged = pdf;
            const uint32_t extreme = 0x7FFFFFFFu;
            memcpy(damaged.data() + 90, &extreme, 4);
            ZipDeflate::InflateZlib(damaged.data() + streamStart, streamLen, fromDamaged);
            damagedBounded = fromDamaged.size() <= mostPossible;

            // The same stream cut off in the middle of its block
            cutTurnedDown = !ZipDeflate::InflateZlib(pdf.data() + streamStart, streamLen / 2, fromCut) && fromCut.size() <= mostPossible;

            const std::wstring damagedPath = baseDir + L"\\t27_damaged_stream.pdf";
            PathUtils::WriteFileBytes(damagedPath, damaged.data(), damaged.size());
            PdfDocumentSummary summary;
            const ULONGLONG started = GetTickCount64();
            const bool stillAPdf = PdfViewer::InspectPdfFile(damagedPath, summary) && summary.valid;
            pdfMs = GetTickCount64() - started;
            pdfStillReadQuickly = stillAPdf && pdfMs < 1500;
        }

        wchar_t detail[288] = {};
        swprintf_s(detail, L"sample=%d, stream=%zu bytes, whole: ok=%d (%zu bytes), damaged: %zu bytes out (limit %zu) bounded=%d, cut: turnedDown=%d, damaged PDF read in %llu ms ok=%d",
            haveSample ? 1 : 0, streamLen, wholeOk ? 1 : 0, whole.size(), fromDamaged.size(), mostPossible, damagedBounded ? 1 : 0,
            cutTurnedDown ? 1 : 0, pdfMs, pdfStillReadQuickly ? 1 : 0);
        tc.Record(haveSample && haveStream && wholeOk && damagedBounded && cutTurnedDown && pdfStillReadQuickly,
            L"Stage13.Test27_Unpacker_StopsWhereItsInputEnds", detail);
    }

    // Test 13.28: external archive tools (7-Zip, UnRAR, tar) are run with a time limit when a preview waits
    // for them. A tool that runs over its time has to be ended, not left working in the background while
    // the program moves on. Checked with programs every Windows has: one that succeeds, one that fails,
    // and one that takes half a minute and gets one second.
    {
#ifndef _WIN32
        const std::wstring cmdExe = (::access("/bin/sh", X_OK) == 0) ? L"/bin/sh" : L"/usr/bin/sh";
        const std::wstring pingExe = (::access("/bin/sleep", X_OK) == 0) ? L"/bin/sleep" : L"/usr/bin/sleep";
        const wchar_t* kSlowProcName = L"sleep";
        const wchar_t* kOkArgs = L"-c \"exit 0\"";
        const wchar_t* kFailArgs = L"-c \"exit 3\"";
        const wchar_t* kSlowArgs = L"30";
#else
        wchar_t sysDir[MAX_PATH] = {};
        GetSystemDirectoryW(sysDir, MAX_PATH);
        const std::wstring cmdExe = std::wstring(sysDir) + L"\\cmd.exe";
        const std::wstring pingExe = std::wstring(sysDir) + L"\\PING.EXE";
        const wchar_t* kSlowProcName = L"PING.EXE";
        const wchar_t* kOkArgs = L"/c exit 0";
        const wchar_t* kFailArgs = L"/c exit 3";
        const wchar_t* kSlowArgs = L"-n 30 127.0.0.1";
#endif

        // Number of slow child processes that this process started and that are still running
        auto ourPingsRunning = [&]() {
            int count = 0;
            HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
            if (snap == INVALID_HANDLE_VALUE) return -1;
            PROCESSENTRY32W pe = {};
            pe.dwSize = sizeof(pe);
            if (Process32FirstW(snap, &pe)) {
                do {
                    if (pe.th32ParentProcessID == GetCurrentProcessId() && _wcsicmp(pe.szExeFile, kSlowProcName) == 0) ++count;
                } while (Process32NextW(snap, &pe));
            }
            CloseHandle(snap);
            return count;
        };

        const bool succeeded = ArchiveExplorer::RunToolAndWait(cmdExe, kOkArgs, 15000) == ArchiveExplorer::ToolRun::Succeeded;
        const bool failed = ArchiveExplorer::RunToolAndWait(cmdExe, kFailArgs, 15000) == ArchiveExplorer::ToolRun::Failed;
        const bool missing = ArchiveExplorer::RunToolAndWait(baseDir + L"\\no_such_tool.exe", L"", 15000) == ArchiveExplorer::ToolRun::Failed;

        const int pingsBefore = ourPingsRunning();
        const ULONGLONG started = GetTickCount64();
        const bool timedOut = ArchiveExplorer::RunToolAndWait(pingExe, kSlowArgs, 1000) == ArchiveExplorer::ToolRun::TimedOut;
        const ULONGLONG tookMs = GetTickCount64() - started;
        const int pingsAfter = ourPingsRunning();

        wchar_t detail[224] = {};
        swprintf_s(detail, L"succeeded=%d, failed=%d, missingTool=%d, slow tool: timedOut=%d after %llu ms, still running: %d before / %d after",
            succeeded ? 1 : 0, failed ? 1 : 0, missing ? 1 : 0, timedOut ? 1 : 0, tookMs, pingsBefore, pingsAfter);
        tc.Record(succeeded && failed && missing && timedOut && tookMs < 10000 && pingsBefore == 0 && pingsAfter == 0,
            L"Stage13.Test28_ExternalTool_EndedWhenItsTimeIsUp", detail);
    }

    // Test 13.29: the main window draws its text through TextLayoutCache, which keeps the layouts of earlier
    // paints. Drawing through the cache has to give exactly the picture DrawText gives, also after the
    // shared format's alignment was changed between calls (the drawing code does that all the time); a
    // second paint has to reuse every layout; and the cache has to stay within its size.
    {
        Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
        Microsoft::WRL::ComPtr<ID2D1Factory> d2d;
        Microsoft::WRL::ComPtr<IDWriteFactory> dwrite;
        Microsoft::WRL::ComPtr<IDWriteTextFormat> format;
        bool ready = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
                     SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf())) &&
                     SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dwrite.GetAddressOf()))) &&
                     SUCCEEDED(dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                                        DWRITE_FONT_STRETCH_NORMAL, 12.0f, L"pl-PL", &format));
        if (ready) {
            // Set up like the window's own formats: one line, centred vertically, cut off with an ellipsis
            format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            DWRITE_TRIMMING trim = { DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
            Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
            dwrite->CreateEllipsisTrimmingSign(format.Get(), &ellipsis);
            format->SetTrimming(&trim, ellipsis.Get());
        }
        const wchar_t* texts[] = {
            L"Dokumenty", L"Zażółć gęślą jaźń", L"\x263E", L"PL \x21C4 EN", L"\x25BE", L"348.1 MB",
            L"A name long enough to be cut off with an ellipsis at the end of its box.txt", L""
        };
        const DWRITE_TEXT_ALIGNMENT alignments[] = { DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_TEXT_ALIGNMENT_TRAILING };
        constexpr UINT kW = 420, kH = 8 * 24;
        TextLayoutCache cache;
        auto paint = [&](bool useCache, std::vector<uint8_t>& pixels) -> bool {
            Microsoft::WRL::ComPtr<IWICBitmap> bitmap;
            Microsoft::WRL::ComPtr<ID2D1RenderTarget> rt;
            Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
            if (FAILED(wic->CreateBitmap(kW, kH, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &bitmap)) ||
                FAILED(d2d->CreateWicBitmapRenderTarget(bitmap.Get(), D2D1::RenderTargetProperties(), &rt)) ||
                FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(0x1E1E1E), &brush))) {
                return false;
            }
            rt->BeginDraw();
            rt->Clear(D2D1::ColorF(D2D1::ColorF::White));
            for (int i = 0; i < 8; ++i) {
                for (int a = 0; a < 3; ++a) {
                    format->SetTextAlignment(alignments[a]);      // changed between calls, as the window does
                    const D2D1_RECT_F box = D2D1::RectF(4.0f + a * 138.0f, i * 24.0f, 4.0f + a * 138.0f + 130.0f, i * 24.0f + 22.0f);
                    const UINT32 len = static_cast<UINT32>(wcslen(texts[i]));
                    if (useCache) cache.Draw(dwrite.Get(), rt.Get(), texts[i], len, format.Get(), box, brush.Get());
                    else rt->DrawText(texts[i], len, format.Get(), box, brush.Get());
                }
            }
            if (FAILED(rt->EndDraw())) return false;
            format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            pixels.assign(static_cast<size_t>(kW) * kH * 4, 0);
            return SUCCEEDED(bitmap->CopyPixels(nullptr, kW * 4, static_cast<UINT>(pixels.size()), pixels.data()));
        };
        std::vector<uint8_t> direct, firstPaint, secondPaint;
        bool painted = ready && paint(false, direct) && paint(true, firstPaint);
        const uint64_t missesAfterFirst = cache.Misses();
        const uint64_t hitsBefore = cache.Hits();
        painted = painted && paint(true, secondPaint);
        const bool samePicture = painted && direct == firstPaint && direct == secondPaint;
        size_t inkPixels = 0;
        for (size_t p = 0; p < direct.size(); p += 4) {
            if (direct[p] < 0x80) ++inkPixels;
        }
        const bool reused = painted && missesAfterFirst == 24 && cache.Size() == 24 &&
                            cache.Hits() - hitsBefore == 24 && cache.Misses() == missesAfterFirst;

        TextLayoutCache fourOnly(4);       // ("small" is a macro in the Windows headers)
        for (int i = 0; ready && i < 7; ++i) {
            fourOnly.Get(dwrite.Get(), texts[i], static_cast<UINT32>(wcslen(texts[i])), format.Get(), D2D1::RectF(0, 0, 100, 20));
        }
        bool bounded = fourOnly.Size() == 4;

        // A box turned inside out draws nothing, as with DrawText; a long text (a git log) is drawn but not kept
        bool invertedDrawsNothing = false, longDrawnNotKept = false;
        if (ready) {
            Microsoft::WRL::ComPtr<IWICBitmap> bmp;
            Microsoft::WRL::ComPtr<ID2D1RenderTarget> target;
            Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> ink;
            if (SUCCEEDED(wic->CreateBitmap(kW, kH, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &bmp)) &&
                SUCCEEDED(d2d->CreateWicBitmapRenderTarget(bmp.Get(), D2D1::RenderTargetProperties(), &target)) &&
                SUCCEEDED(target->CreateSolidColorBrush(D2D1::ColorF(0x1E1E1E), &ink))) {
                auto inkAfter = [&](const std::function<void()>& draw) {
                    target->BeginDraw();
                    target->Clear(D2D1::ColorF(D2D1::ColorF::White));
                    draw();
                    target->EndDraw();
                    std::vector<uint8_t> px(static_cast<size_t>(kW) * kH * 4);
                    bmp->CopyPixels(nullptr, kW * 4, static_cast<UINT>(px.size()), px.data());
                    size_t n = 0;
                    for (size_t i = 0; i < px.size(); i += 4) if (px[i] < 0x80) ++n;
                    return n;
                };
                const size_t keptBefore = cache.Size();
                const size_t invertedInk = inkAfter([&]() {
                    cache.Draw(dwrite.Get(), target.Get(), L"\x203A", 1, format.Get(), D2D1::RectF(200.0f, 10.0f, 190.0f, 30.0f), ink.Get());
                });
                const std::wstring longText(600, L'W');
                const size_t longInk = inkAfter([&]() {
                    cache.Draw(dwrite.Get(), target.Get(), longText.c_str(), static_cast<UINT32>(longText.size()), format.Get(),
                               D2D1::RectF(0.0f, 0.0f, static_cast<float>(kW), 40.0f), ink.Get());
                });
                invertedDrawsNothing = invertedInk == 0;
                longDrawnNotKept = longInk > 100 && cache.Size() == keptBefore;
            }
        }
        bounded = bounded && invertedDrawsNothing && longDrawnNotKept;

        wchar_t detail[224] = {};
        swprintf_s(detail, L"ready=%d, painted=%d, samePicture=%d (%zu ink pixels), layouts: made=%llu, kept=%zu, reused on 2nd paint=%llu, bounded/inverted/long=%d",
            ready ? 1 : 0, painted ? 1 : 0, samePicture ? 1 : 0, inkPixels, static_cast<unsigned long long>(missesAfterFirst), cache.Size(),
            static_cast<unsigned long long>(cache.Hits() - hitsBefore), bounded ? 1 : 0);
        tc.Record(ready && painted && samePicture && inkPixels > 500 && reused && bounded,
            L"Stage13.Test29_TextLayouts_ReusedBetweenPaints_SamePicture", detail);
    }

    // Test 13.30: opening a folder does not wait for file-type icons. Asking Windows for a type's icon reads the
    // registry and took a few hundred milliseconds on the UI thread for a folder full of types not seen before.
    // Types not seen before are now listed with the generic icon at once, a worker looks the real icons up, the
    // window is told (WM_APP_EXT_ICONS_READY), and the listing then shows exactly the icons Windows gives.
    {
        const std::wstring dir = baseDir + L"\\t30_icons";
        CreateDirectoryW(dir.c_str(), nullptr);
        const wchar_t* candidates[] = { L".reg", L".vbs", L".cab", L".ttf", L".msc", L".hta", L".wsf", L".cpl", L".theme", L".evtx", L".diagcab" };
        std::vector<std::wstring> fresh;
        for (const wchar_t* ext : candidates) {
            if (fresh.size() < 4 && !FileEngine::IsTypeIconKnown(ext)) fresh.push_back(ext);
        }
        for (const auto& ext : fresh) {
            const char data[] = "sample";
            PathUtils::WriteFileBytes(dir + L"\\sample" + ext, data, sizeof(data));
        }
        HWND notify = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
        FileEngine fe;
        fe.Initialize(notify);
        auto entries = fe.EnumerateDirectory(dir, true, true, Lang::EN);
        int standIn = -2;
        bool standInFirst = entries.size() == fresh.size() && !fresh.empty();
        for (const auto& e : entries) {
            if (standIn == -2) standIn = e.sysIconIndex;
            standInFirst = standInFirst && e.sysIconIndex == standIn;
        }
        const bool resolved = fe.WaitUntilIconsResolved(15000);
        const bool changed = fe.RefreshIconIndices(entries);
        bool matchesWindows = !entries.empty();
        int ownIcons = 0;
        for (const auto& e : entries) {
            SHFILEINFOW sfi = {};
            SHGetFileInfoW((L"file" + e.ext).c_str(), FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX | SHGFI_USEFILEATTRIBUTES);
            if (e.sysIconIndex != sfi.iIcon) matchesWindows = false;
            if (e.sysIconIndex != standIn) ++ownIcons;
        }
        bool notified = false;
        MSG msg = {};
        while (notify && PeekMessageW(&msg, notify, WM_APP_EXT_ICONS_READY, WM_APP_EXT_ICONS_READY, PM_REMOVE)) notified = true;
        fe.Shutdown();
        if (notify) DestroyWindow(notify);

        wchar_t detail[224] = {};
        swprintf_s(detail, L"types not seen before: %zu, listed at once with the generic icon=%d, looked up=%d, icons updated=%d, same as Windows=%d (%d with an icon of their own), window told=%d",
            fresh.size(), standInFirst ? 1 : 0, resolved ? 1 : 0, changed ? 1 : 0, matchesWindows ? 1 : 0, ownIcons, notified ? 1 : 0);
        tc.Record(fresh.size() >= 2 && standInFirst && resolved && changed && matchesWindows && ownIcons >= 1 && notified,
            L"Stage13.Test30_FolderListing_DoesNotWaitForTypeIcons", detail);
    }

    // Test 13.31: a paint makes only as many new icons as fit in its time budget and says that it left some for
    // the next paint; with time left, or outside a paint (no budget), the icon is made at once. Every paint
    // makes at least two, even with its budget spent before it started, so that a slow machine still gets
    // its icons instead of repainting for ever. (Switching to a new icon size used to make every icon of the
    // folder in one paint: 138 ms measured.)
    {
        Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
        Microsoft::WRL::ComPtr<ID2D1Factory> d2d;
        Microsoft::WRL::ComPtr<IWICBitmap> bitmap;
        Microsoft::WRL::ComPtr<ID2D1RenderTarget> rt;
        const bool ready = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
                           SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf())) &&
                           SUCCEEDED(wic->CreateBitmap(64, 64, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &bitmap)) &&
                           SUCCEEDED(d2d->CreateWicBitmapRenderTarget(bitmap.Get(), D2D1::RenderTargetProperties(), &rt));
        // Three different icons
        std::vector<int> three;
        for (const wchar_t* name : { L"file.txt", L"file.pdf", L"file.zip", L"file.dll", L"file.bat", L"file.ini" }) {
            SHFILEINFOW sfi = {};
            SHGetFileInfoW(name, FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX | SHGFI_USEFILEATTRIBUTES);
            if (three.size() < 3 && std::find(three.begin(), three.end(), sfi.iIcon) == three.end()) three.push_back(sfi.iIcon);
        }
        SHFILEINFOW dir = {};
        SHGetFileInfoW(L"folder", FILE_ATTRIBUTE_DIRECTORY, &dir, sizeof(dir), SHGFI_SYSICONINDEX | SHGFI_USEFILEATTRIBUTES);
        bool firstTwoMade = false, thirdLeft = false, deferredFlag = false, madeWithTime = false, noRepaintNeeded = false, madeOutsidePaint = false;
        {
            ImageCache icons;                       // not initialized: system icons need no worker threads
            if (ready && three.size() == 3) {
                icons.BeginPaintBudget(0.0);        // a paint whose budget is already spent
                firstTwoMade = static_cast<bool>(icons.GetSystemIcon(rt.Get(), three[0], 1)) &&
                               static_cast<bool>(icons.GetSystemIcon(rt.Get(), three[1], 1));
                thirdLeft = !icons.GetSystemIcon(rt.Get(), three[2], 1);
                deferredFlag = icons.TakePaintBudgetExceeded();
                icons.BeginPaintBudget(1000.0);
                madeWithTime = static_cast<bool>(icons.GetSystemIcon(rt.Get(), three[2], 1));
                noRepaintNeeded = !icons.TakePaintBudgetExceeded();
                madeOutsidePaint = static_cast<bool>(icons.GetSystemIcon(rt.Get(), dir.iIcon, 0));
            }
            icons.DiscardDeviceResources();
        }
        wchar_t detail[224] = {};
        swprintf_s(detail, L"ready=%d, budget spent: first two made anyway=%d, third left for the next paint=%d (told=%d); time left: made=%d (no repaint needed=%d); outside a paint: made=%d",
            ready ? 1 : 0, firstTwoMade ? 1 : 0, thirdLeft ? 1 : 0, deferredFlag ? 1 : 0, madeWithTime ? 1 : 0, noRepaintNeeded ? 1 : 0, madeOutsidePaint ? 1 : 0);
        tc.Record(ready && firstTwoMade && thirdLeft && deferredFlag && madeWithTime && noRepaintNeeded && madeOutsidePaint,
            L"Stage13.Test31_Paint_MakesNewIconsWithinItsBudget", detail);
    }

    // Test 13.32: in the running program, system icons are made by the icon worker, not by the paint. Windows
    // extracts some icons from their files on first use, up to tens of milliseconds for a single icon, which
    // made switching to another icon size stall for 130-190 ms (measured). The first request returns nothing
    // (the window draws a placeholder), the worker tells the window, and the next request has the icon.
    {
        Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
        Microsoft::WRL::ComPtr<ID2D1Factory> d2d;
        Microsoft::WRL::ComPtr<IWICBitmap> bitmap;
        Microsoft::WRL::ComPtr<ID2D1RenderTarget> rt;
        const bool ready = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
                           SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf())) &&
                           SUCCEEDED(wic->CreateBitmap(64, 64, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &bitmap)) &&
                           SUCCEEDED(d2d->CreateWicBitmapRenderTarget(bitmap.Get(), D2D1::RenderTargetProperties(), &rt));
        SHFILEINFOW pdf = {};
        SHGetFileInfoW(L"file.pdf", FILE_ATTRIBUTE_NORMAL, &pdf, sizeof(pdf), SHGFI_SYSICONINDEX | SHGFI_USEFILEATTRIBUTES);
        HWND notify = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
        bool notAtOnce = false, told = false, madeAfter = false, sameAgain = false;
        ULONGLONG waitedMs = 0;
        {
            ImageCache icons;
            icons.Initialize(notify);
            if (ready && notify) {
                notAtOnce = !icons.GetSystemIcon(rt.Get(), pdf.iIcon, 2);
                const ULONGLONG started = GetTickCount64();
                MSG msg = {};
                while (!told && GetTickCount64() - started < 15000) {
                    if (PeekMessageW(&msg, notify, WM_APP_THUMB_READY, WM_APP_THUMB_READY, PM_REMOVE)) told = true;
                    else Sleep(5);
                }
                waitedMs = GetTickCount64() - started;
                const ImageCache::SystemIcon made = icons.GetSystemIcon(rt.Get(), pdf.iIcon, 2);
                madeAfter = static_cast<bool>(made);
                const ImageCache::SystemIcon again = icons.GetSystemIcon(rt.Get(), pdf.iIcon, 2);
                sameAgain = madeAfter && again.texture == made.texture && again.source.left == made.source.left &&
                            again.source.top == made.source.top;
            }
            icons.DiscardDeviceResources();
            icons.Shutdown();
        }
        if (notify) DestroyWindow(notify);
        wchar_t detail[192] = {};
        swprintf_s(detail, L"ready=%d, first request: nothing yet=%d; worker told the window=%d after %llu ms; then made=%d, kept=%d",
            ready ? 1 : 0, notAtOnce ? 1 : 0, told ? 1 : 0, waitedMs, madeAfter ? 1 : 0, sameAgain ? 1 : 0);
        tc.Record(ready && notAtOnce && told && madeAfter && sameAgain,
            L"Stage13.Test32_SystemIcons_MadeByTheIconWorker", detail);
    }

    // Test 13.33: the icons of one size share a texture (a new icon is copied into a free cell instead of
    // getting a texture of its own, which made the graphics driver stall when a view showed many new icons).
    // Every icon gets a place of its own, places keep a free pixel between them (so that drawing one scaled
    // up never picks up a neighbour), and drawing one stays within the box it was given.
    {
        Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
        Microsoft::WRL::ComPtr<ID2D1Factory> d2d;
        Microsoft::WRL::ComPtr<IWICBitmap> bitmap;
        Microsoft::WRL::ComPtr<ID2D1RenderTarget> rt;
        constexpr UINT kSide = 256;
        const bool ready = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
                           SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf())) &&
                           SUCCEEDED(wic->CreateBitmap(kSide, kSide, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &bitmap)) &&
                           SUCCEEDED(d2d->CreateWicBitmapRenderTarget(bitmap.Get(), D2D1::RenderTargetProperties(), &rt));
        const wchar_t* names[] = { L"a.txt", L"a.pdf", L"a.zip", L"a.dll", L"a.bat", L"a.ini", L"a.png", L"a.html", L"a.reg", L"a.cab", L"a.ttf", L"a.wav" };
        std::vector<int> indices;
        for (const wchar_t* name : names) {
            SHFILEINFOW sfi = {};
            SHGetFileInfoW(name, FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX | SHGFI_USEFILEATTRIBUTES);
            if (std::find(indices.begin(), indices.end(), sfi.iIcon) == indices.end()) indices.push_back(sfi.iIcon);
        }
        bool allMade = ready && indices.size() >= 6, oneTexture = true, apart = true, inPlace = false;
        size_t inkInside = 0, inkOutside = 0;
        {
            ImageCache icons;                       // not initialized: icons are made at once
            std::vector<ImageCache::SystemIcon> made;
            for (int index : indices) {
                const ImageCache::SystemIcon icon = ready ? icons.GetSystemIcon(rt.Get(), index, 1) : ImageCache::SystemIcon();
                if (!icon) allMade = false;
                else made.push_back(icon);
            }
            for (size_t i = 0; i < made.size(); ++i) {
                if (made[i].texture != made[0].texture) oneTexture = false;
                for (size_t j = i + 1; j < made.size(); ++j) {
                    const D2D1_RECT_F& a = made[i].source;
                    const D2D1_RECT_F& b = made[j].source;
                    // apart: not even touching (each keeps its border)
                    if (a.left < b.right + 1.0f && b.left < a.right + 1.0f && a.top < b.bottom + 1.0f && b.top < a.bottom + 1.0f) apart = false;
                }
            }
            if (allMade && !made.empty()) {
                // Each icon drawn three times its size in the middle of an empty picture
                const D2D1_RECT_F box = D2D1::RectF(64.0f, 64.0f, 64.0f + 128.0f, 64.0f + 128.0f);
                inPlace = true;
                for (const auto& icon : made) {
                    rt->BeginDraw();
                    rt->Clear(D2D1::ColorF(0, 0.0f));
                    ImageCache::DrawSystemIcon(rt.Get(), icon, PathUtils::FitRectCentered(box, icon.width, icon.height), 1.0f);
                    if (FAILED(rt->EndDraw())) { inPlace = false; break; }
                    std::vector<uint8_t> px(static_cast<size_t>(kSide) * kSide * 4);
                    bitmap->CopyPixels(nullptr, kSide * 4, static_cast<UINT>(px.size()), px.data());
                    for (UINT y = 0; y < kSide; ++y) {
                        for (UINT x = 0; x < kSide; ++x) {
                            if (px[(static_cast<size_t>(y) * kSide + x) * 4 + 3] == 0) continue;
                            const bool inside = x >= 63 && x < 64 + 128 + 1 && y >= 63 && y < 64 + 128 + 1;
                            if (inside) ++inkInside; else ++inkOutside;
                        }
                    }
                }
                inPlace = inPlace && inkInside > 0 && inkOutside == 0;
            }
            icons.DiscardDeviceResources();
        }
        wchar_t detail[224] = {};
        swprintf_s(detail, L"icons=%zu, all made=%d, one shared texture=%d, places apart=%d, drawn in place=%d (pixels inside %zu, outside %zu)",
            indices.size(), allMade ? 1 : 0, oneTexture ? 1 : 0, apart ? 1 : 0, inPlace ? 1 : 0, inkInside, inkOutside);
        tc.Record(allMade && oneTexture && apart && inPlace, L"Stage13.Test33_SystemIcons_ShareOneTexture", detail);
    }

    // Test 13.34: the floating transfer cards show the jobs still to finish, one card each: running ones first,
    // then paused ones, at most as many as there is room for, plus how many there are in all (for the
    // "+ 4 zadania" line). Finished jobs do not count.
    {
        const std::wstring dir = baseDir + L"\\t34_pending";
        CreateDirectoryW(dir.c_str(), nullptr);
        const std::wstring slow = dir + L"\\slow";
        CreateDirectoryW(slow.c_str(), nullptr);
        for (int i = 0; i < 60; ++i) {
            PathUtils::WriteFileBytes(slow + L"\\f" + std::to_wstring(i) + L".txt", "x", 1);
        }
        TransferManager pm;                  // a queue of its own: only these jobs
        pm.Initialize(nullptr);
        std::vector<int> parkedIds;
        for (int i = 0; i < 4; ++i) {
            const std::wstring parked = dir + L"\\parked" + std::to_wstring(i);
            CreateDirectoryW(parked.c_str(), nullptr);
            PathUtils::WriteFileBytes(parked + L"\\stay.txt", "s", 1);
            parkedIds.push_back(pm.EnqueueDelete({ parked }, true, nullptr, true));     // waits, paused
        }
        pm.SetDeleteItemDelayForTesting(40);
        const int runningId = pm.EnqueueDelete({ slow }, true);
        bool running = false;
        for (int i = 0; i < 200 && !running; ++i) {
            TransferJobSnapshot snap;
            running = FindJobSnapshot(pm, runningId, snap) &&
                      (snap.state == TransferJobState::Running || snap.state == TransferJobState::Scanning);
            if (!running) Sleep(10);
        }
        size_t total = 0;
        const std::vector<TransferJobSnapshot> cards = pm.SnapshotPendingJobs(3, &total);
        const bool order = cards.size() == 3 && cards[0].id == runningId &&
                           cards[1].state == TransferJobState::Paused && cards[2].state == TransferJobState::Paused;

        pm.SetDeleteItemDelayForTesting(0);
        for (int id : parkedIds) pm.CancelOrRemoveJob(id);
        pm.CancelOrRemoveJob(runningId);
        // A job cancelled before it ever ran is simply removed, so wait for the list to be empty
        size_t totalAfter = 99;
        std::vector<TransferJobSnapshot> after;
        const ULONGLONG cancelStarted = GetTickCount64();
        do {
            after = pm.SnapshotPendingJobs(3, &totalAfter);
            if (totalAfter != 0) Sleep(20);
        } while (totalAfter != 0 && GetTickCount64() - cancelStarted < 15000);
        const bool allEnded = totalAfter == 0;
        pm.Shutdown();

        wchar_t detail[192] = {};
        swprintf_s(detail, L"started=%d, jobs to finish=%zu, cards=%zu, running first then paused=%d; after cancelling: jobs to finish=%zu, cards=%zu",
            running ? 1 : 0, total, cards.size(), order ? 1 : 0, totalAfter, after.size());
        tc.Record(running && total == 5 && order && allEnded && totalAfter == 0 && after.empty(),
            L"Stage13.Test34_TransferCards_PendingJobsInOrder", detail);
    }

    // Test 13.35: selecting a file whose preview takes long to read does not hold the window up. The pane
    // hands the reading to its worker thread, shows a note meanwhile, and shows the preview once the worker
    // says that it is done (WM_APP_PREVIEW_READY). A PDF, an archive or a document of some size used to hold
    // the window for a second or two, a file on an FTP server for as long as its download took. Closing the
    // pane while a file is being read does not wait for the file either.
    {
        const std::wstring dir = baseDir + L"\\t35_preview";
        CreateDirectoryW(dir.c_str(), nullptr);
        const std::wstring pdfPath = dir + L"\\slow.pdf";
        const bool wrote = WriteMultiPagePdfForTest(pdfPath, 2);
        HWND window = CreatePreviewTestWindow();
        FileContentPane pane;
        pane.Initialize(window, GetModuleHandleW(nullptr), nullptr, nullptr);
        pane.SetPreviewDelayForTesting(800);        // every file now takes 0.8 s to read

        const FileEntry entry = MakePreviewTestEntry(pdfPath, false);
        const ULONGLONG t0 = GetTickCount64();
        pane.SyncToSelection(&entry, true);
        const ULONGLONG heldMs = GetTickCount64() - t0;
        const FileContentPane::PreviewTestState during = pane.GetPreviewStateForTesting();
        const bool arrived = WaitForPreviewResult(pane, window, 20000);
        const FileContentPane::PreviewTestState after = pane.GetPreviewStateForTesting();

        const std::wstring secondPath = dir + L"\\second.pdf";
        WriteMultiPagePdfForTest(secondPath, 1);
        pane.SetPreviewDelayForTesting(5000);
        const FileEntry second = MakePreviewTestEntry(secondPath, false);
        pane.SyncToSelection(&second, true);
        const ULONGLONG t1 = GetTickCount64();
        pane.Shutdown();
        const ULONGLONG closeMs = GetTickCount64() - t1;
        if (window) DestroyWindow(window);

        const bool shown = arrived && !after.loading && after.pdfPath == pdfPath && after.pdfPages == 2 &&
                           after.pdfPicturePage == 0 && after.pdfPictureWidth > 0;
        wchar_t detail[256] = {};
        swprintf_s(detail, L"window held %llu ms (the file takes 800), loading meanwhile=%d, then shown=%d (%u pages, picture %u px wide), closing during a read took %llu ms",
            heldMs, during.loading ? 1 : 0, shown ? 1 : 0, after.pdfPages, after.pdfPictureWidth, closeMs);
        tc.Record(wrote && heldMs < 300 && during.loading && during.kind == ResolvedContentKind::PdfDocument && during.pdfPath.empty() &&
                  shown && closeMs < 2000,
            L"Stage13.Test35_Preview_SlowFile_DoesNotHoldTheWindow", detail);
    }

    // Test 13.36: only the newest selection is read. Files selected quickly one after another (walking a
    // folder with the arrow keys) are not all read: a job not begun yet is replaced by the newer one, and
    // one that is waiting to be read is given up. A file shown without the worker (Hex) ends the wait for
    // the PDF before it, and the PDF is read again when it is selected again: it never stays "loading".
    {
        const std::wstring dir = baseDir + L"\\t36_newest";
        CreateDirectoryW(dir.c_str(), nullptr);
        const std::wstring pdfPath = dir + L"\\a.pdf";
        WriteMultiPagePdfForTest(pdfPath, 1);
        const std::wstring zipPath = dir + L"\\b.zip";
        const std::vector<uint8_t> zip = BuildStoreZipForTest({ { "inner.txt", { 'h', 'i' } } });
        PathUtils::WriteFileBytes(zipPath, zip.data(), zip.size());
        const std::wstring folderPath = dir + L"\\c_folder";
        CreateDirectoryW(folderPath.c_str(), nullptr);
        for (int i = 0; i < 3; ++i) {
            PathUtils::WriteFileBytes(folderPath + L"\\f" + std::to_wstring(i) + L".dat", "x", 1);
        }
        const std::wstring binPath = dir + L"\\d.bin";
        const uint8_t binBytes[4] = { 0, 1, 2, 3 };
        PathUtils::WriteFileBytes(binPath, binBytes, sizeof(binBytes));

        HWND window = CreatePreviewTestWindow();
        FileContentPane pane;
        pane.Initialize(window, GetModuleHandleW(nullptr), nullptr, nullptr);
        pane.SetPreviewDelayForTesting(400);
        const FileEntry ePdf = MakePreviewTestEntry(pdfPath, false);
        const FileEntry eZip = MakePreviewTestEntry(zipPath, false);
        const FileEntry eFolder = MakePreviewTestEntry(folderPath, true);
        const FileEntry eBin = MakePreviewTestEntry(binPath, false);

        // a.pdf, b.zip and the folder, one right after the other: only the folder is read and shown
        pane.SyncToSelection(&ePdf, true);
        pane.SyncToSelection(&eZip, true);
        pane.SyncToSelection(&eFolder, true);
        const bool arrived = WaitForPreviewResult(pane, window, 20000);
        Sleep(300);
        const bool more = TakeLatePreviewResults(pane, window);
        const FileContentPane::PreviewTestState s1 = pane.GetPreviewStateForTesting();
        const bool newest = arrived && !more && s1.kind == ResolvedContentKind::DirectoryInfo && s1.folderPath == folderPath &&
                            s1.folderItems == 3 && s1.pdfPath.empty() && s1.archivePath.empty() &&
                            s1.jobsRead == 1 && s1.resultsShown == 1;

        // a.pdf again, and the binary file (Hex, no worker) before a.pdf is read: the wait ends at once
        pane.SyncToSelection(&ePdf, true);
        const bool pdfLoading = pane.GetPreviewStateForTesting().loading;
        pane.SyncToSelection(&eBin, true);
        const FileContentPane::PreviewTestState s2 = pane.GetPreviewStateForTesting();
        Sleep(700);
        const bool late = TakeLatePreviewResults(pane, window);
        const FileContentPane::PreviewTestState s3 = pane.GetPreviewStateForTesting();
        const bool waitEnded = pdfLoading && !s2.loading && s2.kind == ResolvedContentKind::HexInspector && !late &&
                               s3.pdfPath.empty() && s3.jobsRead == 1;

        // a.pdf once more: read, and shown
        pane.SetPreviewDelayForTesting(0);
        pane.SyncToSelection(&ePdf, true);
        bool again = !pane.GetPreviewStateForTesting().loading || WaitForPreviewResult(pane, window, 20000);
        const FileContentPane::PreviewTestState s4 = pane.GetPreviewStateForTesting();
        again = again && s4.kind == ResolvedContentKind::PdfDocument && s4.pdfPath == pdfPath && s4.pdfPages == 1;
        pane.Shutdown();
        if (window) DestroyWindow(window);

        wchar_t detail[256] = {};
        swprintf_s(detail, L"three quick selections: files read=%llu, results shown=%llu, the folder shown=%d; Hex selected while the PDF waited: wait ended=%d; the PDF selected again: shown=%d",
            static_cast<unsigned long long>(s1.jobsRead), static_cast<unsigned long long>(s1.resultsShown), newest ? 1 : 0, waitEnded ? 1 : 0, again ? 1 : 0);
        tc.Record(newest && waitEnded && again, L"Stage13.Test36_Preview_NewestSelectionWins", detail);
    }

    // Test 13.37: turning a PDF page does not hold the window up either. The view keeps the picture of the
    // page it had (with a note) until the worker has drawn the new page; pages turned past quickly are not
    // drawn at all, only the one the view stops at.
    {
        const std::wstring dir = baseDir + L"\\t37_pages";
        CreateDirectoryW(dir.c_str(), nullptr);
        const std::wstring pdfPath = dir + L"\\pages.pdf";
        const bool wrote = WriteMultiPagePdfForTest(pdfPath, 3);
        HWND window = CreatePreviewTestWindow();
        FileContentPane pane;
        pane.Initialize(window, GetModuleHandleW(nullptr), nullptr, nullptr);
        const FileEntry entry = MakePreviewTestEntry(pdfPath, false);
        pane.SyncToSelection(&entry, true);
        bool opened = !pane.GetPreviewStateForTesting().loading || WaitForPreviewResult(pane, window, 20000);
        const FileContentPane::PreviewTestState s0 = pane.GetPreviewStateForTesting();
        opened = opened && s0.pdfPath == pdfPath && s0.pdfPages == 3 && s0.pdfPicturePage == 0 && s0.pdfPictureWidth > 0;

        pane.SetPreviewDelayForTesting(400);
        const ULONGLONG t0 = GetTickCount64();
        pane.TurnPdfPageForTesting(+1);
        pane.TurnPdfPageForTesting(+1);
        const ULONGLONG heldMs = GetTickCount64() - t0;
        const FileContentPane::PreviewTestState s1 = pane.GetPreviewStateForTesting();
        const bool keptOld = s1.loading && s1.kind == ResolvedContentKind::PdfDocument && s1.pdfCurrentPage == 2 && s1.pdfPicturePage == 0;
        const bool drawn = WaitForPreviewResult(pane, window, 20000);
        const FileContentPane::PreviewTestState s2 = pane.GetPreviewStateForTesting();
        const bool newPage = drawn && !s2.loading && s2.pdfCurrentPage == 2 && s2.pdfPicturePage == 2 && s2.pdfPictureWidth > 0;
        const uint64_t pagesRead = s2.jobsRead - s0.jobsRead;
        pane.Shutdown();
        if (window) DestroyWindow(window);

        wchar_t detail[256] = {};
        swprintf_s(detail, L"opened=%d (%u pages); two pages turned: window held %llu ms, old picture kept meanwhile=%d, page 3 drawn=%d, pages drawn for it=%llu",
            opened ? 1 : 0, s0.pdfPages, heldMs, keptOld ? 1 : 0, newPage ? 1 : 0, static_cast<unsigned long long>(pagesRead));
        tc.Record(wrote && opened && heldMs < 300 && keptOld && newPage && pagesRead == 1,
            L"Stage13.Test37_Preview_PdfPagesTurnInTheBackground", detail);
    }

    // Test 13.38: a file inside an archive is unpacked by the worker too (as is a file on an FTP server,
    // which is downloaded), and its viewer is chosen and read once the copy is there.
    {
        const std::wstring dir = baseDir + L"\\t38_inarchive";
        CreateDirectoryW(dir.c_str(), nullptr);
        const std::wstring pdfSource = dir + L"\\source.pdf";
        WriteMultiPagePdfForTest(pdfSource, 2);
        std::vector<uint8_t> pdfBytes;
        PathUtils::ReadFileBytes(pdfSource, 1u << 20, pdfBytes);
        const std::wstring zipPath = dir + L"\\docs.zip";
        const std::vector<uint8_t> zip = BuildStoreZipForTest({ { "docs/inside.pdf", pdfBytes } });
        PathUtils::WriteFileBytes(zipPath, zip.data(), zip.size());

        HWND window = CreatePreviewTestWindow();
        FileContentPane pane;
        pane.Initialize(window, GetModuleHandleW(nullptr), nullptr, nullptr);
        pane.SetPreviewDelayForTesting(300);
        const FileEntry entry = MakePreviewTestEntry(zipPath + L"\\docs\\inside.pdf", false);   // as the archive's listing gives it
        const ULONGLONG t0 = GetTickCount64();
        pane.SyncToSelection(&entry, true);
        const ULONGLONG heldMs = GetTickCount64() - t0;
        const FileContentPane::PreviewTestState s0 = pane.GetPreviewStateForTesting();
        const bool unpacking = s0.fetching && s0.loading;
        const bool unpacked = WaitForPreviewResult(pane, window, 20000);
        const FileContentPane::PreviewTestState s1 = pane.GetPreviewStateForTesting();
        const bool readNext = unpacked && !s1.fetching && s1.loading && s1.kind == ResolvedContentKind::PdfDocument;
        const bool arrived = WaitForPreviewResult(pane, window, 20000);
        const FileContentPane::PreviewTestState s2 = pane.GetPreviewStateForTesting();
        const bool shown = arrived && !s2.loading && s2.pdfPath == s2.currentPath && s2.pdfPath != entry.fullPath &&
                           s2.pdfPages == 2 && GetFileAttributesW(s2.pdfPath.c_str()) != INVALID_FILE_ATTRIBUTES;
        pane.Shutdown();
        if (window) DestroyWindow(window);
        // The unpacked copy is in the preview cache, in a folder of its own
        if (!s2.currentPath.empty() && s2.currentPath != entry.fullPath) {
            DeleteFileW(s2.currentPath.c_str());
            RemoveDirectoryW(PathUtils::GetParentPath(s2.currentPath).c_str());
        }

        wchar_t detail[256] = {};
        swprintf_s(detail, L"window held %llu ms, unpacking meanwhile=%d, then the PDF read=%d and shown=%d (%u pages)",
            heldMs, unpacking ? 1 : 0, readNext ? 1 : 0, shown ? 1 : 0, s2.pdfPages);
        tc.Record(heldMs < 300 && unpacking && readNext && shown, L"Stage13.Test38_Preview_FileInsideArchive_UnpackedInTheBackground", detail);
    }

    // Test 13.39: FBX files are read: their meshes, put where their models put them (translation, rotation in
    // the model's order, scaling, pre-rotation, the geometric transform and the parent's transform), from
    // binary files with 32- and 64-bit records (with packed arrays) and from FBX 7 and FBX 6 text. A file
    // whose up axis is Z is stood upright. A damaged file, or one of another kind no reader takes, is turned
    // down and nothing is shown in its place: the 3D view used to show a made-up crystal for every FBX file.
    {
        const std::wstring dir = baseDir + L"\\t39_fbx";
        CreateDirectoryW(dir.c_str(), nullptr);

        // A quad (model QuadModel, a child of Parent), and a pentagon with two spare vertices (PentModel)
        const double quadV[] = { 0,0,0, 1,0,0, 1,1,0, 0,1,0 };
        const int32_t quadI[] = { 0, 1, 2, -4 };
        const double pentV[] = { 0,0,0, 2,0,0, 2,1,0, 1,2,0, 0,1,0, 0,0,0, 0,0,0 };
        const int32_t pentI[] = { 0, 1, 2, 3, -5 };
        // Where the vertices belong, worked out by hand:
        //   QuadModel: geometric translation (0,0,5), rotation about Z by 90, then Parent: scaling 2, translation (10,0,0)
        //   PentModel: pre-rotation about X by 90, translation (0,3,0)
        const float expected[11][3] = {
            { 10, 0, 10 }, { 10, 2, 10 }, { 8, 2, 10 }, { 8, 0, 10 },
            { 0, 3, 0 }, { 2, 3, 0 }, { 2, 3, 1 }, { 1, 3, 2 }, { 0, 3, 1 }, { 0, 3, 0 }, { 0, 3, 0 }
        };
        const uint32_t expectedTris[5][3] = { { 0, 1, 2 }, { 0, 2, 3 }, { 4, 5, 6 }, { 4, 6, 7 }, { 4, 7, 8 } };

        auto buildBinary = [&](uint32_t version, bool packQuadIndex, bool packPentVertices) {
            FbxTestNode settings("GlobalSettings");
            FbxTestNode settings70("Properties70");
            settings70.Add(FbxTestIntProperty("UpAxis", 1)).Add(FbxTestIntProperty("UpAxisSign", 1));
            settings.Add(settings70);

            FbxTestNode objects("Objects");
            FbxTestNode quad("Geometry");
            quad.Long(100).Text(FbxTestName("Quad", "Geometry")).Text("Mesh");
            quad.Add(std::move(FbxTestNode("Vertices").Array('d', quadV, 12, 8, false)));
            quad.Add(std::move(FbxTestNode("PolygonVertexIndex").Array('i', quadI, 4, 4, packQuadIndex)));
            FbxTestNode pent("Geometry");
            pent.Long(101).Text(FbxTestName("Pent", "Geometry")).Text("Mesh");
            pent.Add(std::move(FbxTestNode("Vertices").Array('d', pentV, 21, 8, packPentVertices)));
            pent.Add(std::move(FbxTestNode("PolygonVertexIndex").Array('i', pentI, 5, 4, false)));

            FbxTestNode parent("Model");
            parent.Long(200).Text(FbxTestName("Parent", "Model")).Text("Null");
            FbxTestNode parent70("Properties70");
            parent70.Add(FbxTestProperty("Lcl Translation", 10, 0, 0)).Add(FbxTestProperty("Lcl Scaling", 2, 2, 2));
            parent.Add(parent70);
            FbxTestNode quadModel("Model");
            quadModel.Long(201).Text(FbxTestName("QuadModel", "Model")).Text("Mesh");
            FbxTestNode quad70("Properties70");
            quad70.Add(FbxTestProperty("Lcl Rotation", 0, 0, 90)).Add(FbxTestProperty("GeometricTranslation", 0, 0, 5));
            quadModel.Add(quad70);
            FbxTestNode pentModel("Model");
            pentModel.Long(202).Text(FbxTestName("PentModel", "Model")).Text("Mesh");
            FbxTestNode pent70("Properties70");
            pent70.Add(FbxTestProperty("PreRotation", 90, 0, 0)).Add(FbxTestProperty("Lcl Translation", 0, 3, 0));
            pentModel.Add(pent70);
            objects.Add(quad).Add(pent).Add(parent).Add(quadModel).Add(pentModel);

            FbxTestNode connections("Connections");
            const int64_t links[5][2] = { { 100, 201 }, { 101, 202 }, { 201, 200 }, { 200, 0 }, { 202, 0 } };
            for (const auto& link : links) connections.Add(std::move(FbxTestNode("C").Text("OO").Long(link[0]).Long(link[1])));

            FbxTestNode header("FBXHeaderExtension");
            header.Add(std::move(FbxTestNode("FBXHeaderVersion").Int(1003)));
            return BuildFbxBinaryForTest({ header, settings, objects, connections }, version);
        };

        const char* text7 = R"FBX(; FBX 7.4.0 project file
FBXHeaderExtension:  {
	FBXHeaderVersion: 1003
}
GlobalSettings:  {
	Version: 1000
	Properties70:  {
		P: "UpAxis", "int", "Integer", "",1
		P: "UpAxisSign", "int", "Integer", "",1
	}
}
Objects:  {
	Geometry: 100, "Geometry::Quad", "Mesh" {
		Vertices: *12 {
			a: 0,0,0,1,0,0,1,1,0,0,1,0
		}
		PolygonVertexIndex: *4 {
			a: 0,1,2,-4
		}
	}
	Geometry: 101, "Geometry::Pent", "Mesh" {
		Vertices: *21 {
			a: 0,0,0,2,0,0,2,1,0,
			1,2,0,0,1,0,0,0,0,0,0,0
		}
		PolygonVertexIndex: *5 {
			a: 0,1,2,3,-5
		}
	}
	Model: 200, "Model::Parent", "Null" {
		Properties70:  {
			P: "Lcl Translation", "Lcl Translation", "", "A",10,0,0
			P: "Lcl Scaling", "Lcl Scaling", "", "A",2,2,2
		}
		Shading: Y
	}
	Model: 201, "Model::QuadModel", "Mesh" {
		Properties70:  {
			P: "Lcl Rotation", "Lcl Rotation", "", "A",0,0,90
			P: "GeometricTranslation", "Vector3D", "Vector", "",0,0,5
		}
	}
	Model: 202, "Model::PentModel", "Mesh" {
		Properties70:  {
			P: "PreRotation", "Vector3D", "Vector", "",90,0,0
			P: "Lcl Translation", "Lcl Translation", "", "A",0,3,0
		}
	}
}
Connections:  {
	;Geometry::Quad, Model::QuadModel
	C: "OO",100,201
	C: "OO",101,202
	C: "OO",201,200
	C: "OO",200,0
	C: "OO",202,0
}
)FBX";

        const char* text6 = R"FBX(; FBX 6.1.0 project file
FBXHeaderExtension:  {
	FBXHeaderVersion: 1003
	FBXVersion: 6100
}
Objects:  {
	Model: "Model::Parent", "Null" {
		Version: 232
		Properties60:  {
			Property: "Lcl Translation", "Lcl Translation", "A+",10,0,0
			Property: "Lcl Scaling", "Lcl Scaling", "A+",2,2,2
		}
	}
	Model: "Model::QuadModel", "Mesh" {
		Version: 232
		Properties60:  {
			Property: "Lcl Rotation", "Lcl Rotation", "A+",0,0,90
			Property: "GeometricTranslation", "Vector3D", "",0,0,5
		}
		Vertices: 0,0,0,1,0,0,1,1,0,0,1,0
		PolygonVertexIndex: 0,1,2,-4
	}
	Model: "Model::PentModel", "Mesh" {
		Properties60:  {
			Property: "PreRotation", "Vector3D", "",90,0,0
			Property: "Lcl Translation", "Lcl Translation", "A+",0,3,0
		}
		Vertices: 0,0,0,2,0,0,2,1,0,1,2,0,0,1,0,
		0,0,0,0,0,0
		PolygonVertexIndex: 0,1,2,3,-5
	}
}
Connections:  {
	Connect: "OO", "Model::QuadModel", "Model::Parent"
	Connect: "OO", "Model::Parent", "Model::Scene"
	Connect: "OO", "Model::PentModel", "Model::Scene"
}
)FBX";

        const char* zUp = R"FBX(; FBX 7.4.0 project file
GlobalSettings:  {
	Properties70:  {
		P: "UpAxis", "int", "Integer", "",2
		P: "UpAxisSign", "int", "Integer", "",1
	}
}
Objects:  {
	Geometry: 1, "Geometry::Tri", "Mesh" {
		Vertices: *9 {
			a: 0,0,0,1,0,0,0,0,2
		}
		PolygonVertexIndex: *3 {
			a: 0,1,-3
		}
	}
}
)FBX";

        // The scene in every form must come out the same
        auto checkScene = [&](const std::wstring& path, std::wstring& note) -> bool {
            LoadedMesh3D mesh;
            if (!Model3DViewer::InspectMeshFile(path, mesh) || !mesh.loadedOk) {
                note = L"not read";
                return false;
            }
            if (mesh.vertices.size() != 11 || mesh.tris.size() != 5) {
                note = std::to_wstring(mesh.vertices.size()) + L" vertices, " + std::to_wstring(mesh.tris.size()) + L" triangles";
                return false;
            }
            const float lo[3] = { mesh.bboxMin.x, mesh.bboxMin.y, mesh.bboxMin.z };
            const float hi[3] = { mesh.bboxMax.x, mesh.bboxMax.y, mesh.bboxMax.z };
            const float wantLo[3] = { 0, 0, 0 };
            const float wantHi[3] = { 10, 3, 10 };
            for (int k = 0; k < 3; ++k) {
                if (std::fabs(lo[k] - wantLo[k]) > 1e-4f || std::fabs(hi[k] - wantHi[k]) > 1e-4f) {
                    note = L"box off";
                    return false;
                }
            }
            // The view keeps the vertices centred and scaled to [-1, 1]: centre (5, 1.5, 5), largest side 10
            for (size_t v = 0; v < 11; ++v) {
                const float want[3] = { (expected[v][0] - 5.0f) * 0.2f, (expected[v][1] - 1.5f) * 0.2f, (expected[v][2] - 5.0f) * 0.2f };
                const float got[3] = { mesh.vertices[v].x, mesh.vertices[v].y, mesh.vertices[v].z };
                for (int k = 0; k < 3; ++k) {
                    if (std::fabs(got[k] - want[k]) > 1e-4f) {
                        note = L"vertex " + std::to_wstring(v) + L" misplaced";
                        return false;
                    }
                }
            }
            for (size_t t = 0; t < 5; ++t) {
                if (mesh.tris[t].i0 != expectedTris[t][0] || mesh.tris[t].i1 != expectedTris[t][1] || mesh.tris[t].i2 != expectedTris[t][2]) {
                    note = L"triangle " + std::to_wstring(t) + L" wrong";
                    return false;
                }
            }
            note = mesh.formatName;
            return true;
        };

        const std::vector<uint8_t> bin7400 = buildBinary(7400, true, false);
        const std::vector<uint8_t> bin7500 = buildBinary(7500, false, true);
        const std::wstring pBin7400 = dir + L"\\scene_7400.fbx";
        const std::wstring pBin7500 = dir + L"\\scene_7500.fbx";
        const std::wstring pText7 = dir + L"\\scene_text7.fbx";
        const std::wstring pText6 = dir + L"\\scene_text6.fbx";
        const std::wstring pZUp = dir + L"\\z_up.fbx";
        const std::wstring pDamaged = dir + L"\\damaged.fbx";
        const std::wstring pJunk = dir + L"\\not_a_model.dae";
        PathUtils::WriteFileBytes(pBin7400, bin7400.data(), bin7400.size());
        PathUtils::WriteFileBytes(pBin7500, bin7500.data(), bin7500.size());
        PathUtils::WriteFileBytes(pText7, text7, std::strlen(text7));
        PathUtils::WriteFileBytes(pText6, text6, std::strlen(text6));
        PathUtils::WriteFileBytes(pZUp, zUp, std::strlen(zUp));
        PathUtils::WriteFileBytes(pDamaged, bin7400.data(), bin7400.size() * 6 / 10);
        PathUtils::WriteFileBytes(pJunk, "not a model", 11);

        std::wstring n1, n2, n3, n4;
        const bool ok7400 = checkScene(pBin7400, n1);
        const bool ok7500 = checkScene(pBin7500, n2);
        const bool okText7 = checkScene(pText7, n3);
        const bool okText6 = checkScene(pText6, n4);

        LoadedMesh3D upright;
        const bool okZUp = Model3DViewer::InspectMeshFile(pZUp, upright) && upright.loadedOk &&
                           std::fabs(upright.bboxMax.x - 1.0f) < 1e-4f && std::fabs(upright.bboxMax.y - 2.0f) < 1e-4f &&
                           std::fabs(upright.bboxMax.z) < 1e-4f && std::fabs(upright.bboxMin.y) < 1e-4f;
        LoadedMesh3D damaged, junk;
        const bool damagedRead = Model3DViewer::InspectMeshFile(pDamaged, damaged);
        const bool junkRead = Model3DViewer::InspectMeshFile(pJunk, junk);
        const bool turnedDown = !damagedRead && damaged.tris.empty() && damaged.vertices.empty() && !damaged.statusMessage.empty() &&
                                !junkRead && junk.tris.empty() && junk.vertices.empty();

        wchar_t detail[400] = {};
        swprintf_s(detail, L"binary 7.4: %d (%s), binary 7.5: %d (%s), FBX 7 text: %d (%s), FBX 6 text: %d (%s), Z-up stood upright: %d, damaged/other file turned down with nothing shown: %d",
            ok7400 ? 1 : 0, n1.c_str(), ok7500 ? 1 : 0, n2.c_str(), okText7 ? 1 : 0, n3.c_str(), okText6 ? 1 : 0, n4.c_str(),
            okZUp ? 1 : 0, turnedDown ? 1 : 0);
        tc.Record(ok7400 && ok7500 && okText7 && okText6 && okZUp && turnedDown, L"Stage13.Test39_Fbx_MeshesPlacedByTheirModels", detail);
    }

    // Test 13.40: the 3D view draws every triangle of a model, and where triangles overlap, the nearest one is
    // seen whatever their order. (It drew at most 5,500 triangles and skipped the rest, so a model of 18,000
    // showed one triangle in three, full of holes, and it ordered whole triangles by their middle's depth.)
    {
        // A flat grid of 100 x 100 squares, 20,000 triangles, facing the camera
        LoadedMesh3D grid;
        const int cells = 100;
        for (int y = 0; y <= cells; ++y) {
            for (int x = 0; x <= cells; ++x) {
                grid.vertices.push_back({ -0.8f + 1.6f * x / cells, -0.8f + 1.6f * y / cells, 0.0f });
            }
        }
        for (int y = 0; y < cells; ++y) {
            for (int x = 0; x < cells; ++x) {
                const uint32_t a = static_cast<uint32_t>(y * (cells + 1) + x);
                const uint32_t b = a + 1, c = a + (cells + 1), d = c + 1;
                grid.tris.push_back({ a, b, d, { 0.0f, 0.0f, 1.0f } });
                grid.tris.push_back({ a, d, c, { 0.0f, 0.0f, 1.0f } });
            }
        }
        grid.loadedOk = true;
        Model3DViewer::RasterView view;
        view.width = 400;
        view.height = 400;
        view.centerX = 200.0f;
        view.centerY = 200.0f;
        view.scale = 200.0f;
        Model3DViewer::RasterScratch scratch;
        Model3DViewer::RasterizeMesh(grid, view, scratch);
        // The grid lands on pixels 40 to 360 each way
        size_t inside = 0, covered = 0, strayOutside = 0;
        for (int y = 0; y < 400; ++y) {
            for (int x = 0; x < 400; ++x) {
                const bool drawn = (scratch.pixels[static_cast<size_t>(y) * 400 + x] >> 24) != 0;
                if (x >= 42 && x < 358 && y >= 42 && y < 358) {
                    ++inside;
                    if (drawn) ++covered;
                } else if ((x < 38 || x >= 362 || y < 38 || y >= 362) && drawn) {
                    ++strayOutside;
                }
            }
        }

        // Two squares, one 0.5 in front of the middle and one 0.5 behind it, given in both orders
        auto nearerSeen = [&](bool nearFirst) {
            LoadedMesh3D two;
            const float depths[2] = { nearFirst ? 0.5f : -0.5f, nearFirst ? -0.5f : 0.5f };
            for (float z : depths) {
                const uint32_t base = static_cast<uint32_t>(two.vertices.size());
                two.vertices.push_back({ -0.5f, -0.5f, z });
                two.vertices.push_back({ 0.5f, -0.5f, z });
                two.vertices.push_back({ 0.5f, 0.5f, z });
                two.vertices.push_back({ -0.5f, 0.5f, z });
                two.tris.push_back({ base, base + 1, base + 2, { 0.0f, 0.0f, 1.0f } });
                two.tris.push_back({ base, base + 2, base + 3, { 0.0f, 0.0f, 1.0f } });
            }
            two.loadedOk = true;
            Model3DViewer::RasterScratch s2;
            Model3DViewer::RasterizeMesh(two, view, s2);
            return std::fabs(s2.depth[200 * 400 + 200] - 1.0f / (3.6f - 0.5f)) < 1e-4f;
        };
        const bool nearer = nearerSeen(true) && nearerSeen(false);

        wchar_t detail[224] = {};
        swprintf_s(detail, L"20,000 triangles: %zu of %zu pixels inside the grid drawn, %zu drawn outside it; the nearer of two squares seen in either order: %d",
            covered, inside, strayOutside, nearer ? 1 : 0);
        tc.Record(covered == inside && strayOutside == 0 && nearer, L"Stage13.Test40_Model3D_EveryTriangleDrawn_NearestInFront", detail);
    }

    // Test 13.41 (needs EXPLORER2_TEST_FBX): a real FBX file is read whole. With EXPLORER2_TEST_FBX_COUNTS
    // ("vertices,triangles") the counts must match.
    {
        wchar_t fbxPath[MAX_PATH] = {};
        const DWORD len = GetEnvironmentVariableW(L"EXPLORER2_TEST_FBX", fbxPath, MAX_PATH);
        if (len == 0 || len >= MAX_PATH) {
            tc.Record(true, L"Stage13.Test41_RealFbx_ReadWhole", L"skipped: EXPLORER2_TEST_FBX is not set");
        } else {
            LoadedMesh3D mesh;
            const ULONGLONG t0 = GetTickCount64();
            const bool read = Model3DViewer::InspectMeshFile(fbxPath, mesh) && mesh.loadedOk;
            const ULONGLONG ms = GetTickCount64() - t0;
            bool countsOk = true;
            wchar_t counts[64] = {};
            unsigned long long wantV = 0, wantT = 0;
            if (GetEnvironmentVariableW(L"EXPLORER2_TEST_FBX_COUNTS", counts, 64) > 0 &&
                swscanf_s(counts, L"%llu,%llu", &wantV, &wantT) == 2) {
                countsOk = mesh.rawVertexCount == wantV && mesh.rawTriangleCount == wantT;
            }
            wchar_t detail[320] = {};
            swprintf_s(detail, L"%s: read=%d in %llu ms, %zu vertices, %zu triangles, box %.4f %.4f %.4f to %.4f %.4f %.4f",
                mesh.formatName.c_str(), read ? 1 : 0, ms, mesh.rawVertexCount, mesh.rawTriangleCount,
                mesh.bboxMin.x, mesh.bboxMin.y, mesh.bboxMin.z, mesh.bboxMax.x, mesh.bboxMax.y, mesh.bboxMax.z);
            tc.Record(read && countsOk, L"Stage13.Test41_RealFbx_ReadWhole", detail);
        }
    }

    // Test 13.42: Explorer2.exe declares DPI awareness (res\Explorer2.manifest). Without it Windows draws the window
    // at 96 DPI and stretches it on every display above 100% scaling, and all text is blurry.
    {
        const BOOL aware = IsProcessDPIAware();
        std::wstring detail = L"IsProcessDPIAware=" + std::to_wstring(aware);
        bool perMonitor = true;
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        using GetContextFn = HANDLE(WINAPI*)();       // GetThreadDpiAwarenessContext (Windows 10 1607+)
        using AwarenessFn = int(WINAPI*)(HANDLE);     // GetAwarenessFromDpiAwarenessContext
        auto getContext = user32 ? reinterpret_cast<GetContextFn>(GetProcAddress(user32, "GetThreadDpiAwarenessContext")) : nullptr;
        auto getAwareness = user32 ? reinterpret_cast<AwarenessFn>(GetProcAddress(user32, "GetAwarenessFromDpiAwarenessContext")) : nullptr;
        if (getContext && getAwareness) {
            const int awareness = getAwareness(getContext());   // 0 unaware, 1 system, 2 per monitor
            perMonitor = (awareness == 2);
            detail += L", awareness=" + std::to_wstring(awareness);
        }
        HWND probe = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        const UINT dpi = probe ? GetWindowDpiCompat(probe) : 0;
        if (probe) DestroyWindow(probe);
        detail += L", window DPI=" + std::to_wstring(dpi);
        tc.Record(aware && perMonitor && dpi >= 96, L"Stage13.Test42_DpiAware_ManifestAndWindowDpi", detail);
    }

    // Test 13.43: a drag out of the window hands Windows a shell data object whose file list (CF_HDROP) is exactly
    // the dragged files: files of one folder, and files from two folders (search results)
    {
        const std::wstring dirA = baseDir + L"\\t43_drag_a";
        const std::wstring dirB = baseDir + L"\\t43_drag_b";
        CreateDirectoryW(dirA.c_str(), nullptr);
        CreateDirectoryW(dirB.c_str(), nullptr);
        const std::wstring f1 = dirA + L"\\photo 1.png";
        const std::wstring f2 = dirA + L"\\notes.txt";
        const std::wstring f3 = dirB + L"\\other.bin";
        for (const std::wstring& f : { f1, f2, f3 }) PathUtils::WriteFileBytes(f, "x", 1);

        auto hdropPaths = [](IDataObject* data) {
            std::vector<std::wstring> out;
            if (!data) return out;
            FORMATETC fmt = { CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
            STGMEDIUM med = {};
            if (SUCCEEDED(data->GetData(&fmt, &med))) {
                HDROP drop = static_cast<HDROP>(GlobalLock(med.hGlobal));
                if (drop) {
                    const UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
                    for (UINT i = 0; i < n; ++i) {
                        wchar_t buf[MAX_PATH * 2] = {};
                        DragQueryFileW(drop, i, buf, MAX_PATH * 2);
                        out.push_back(buf);
                    }
                    GlobalUnlock(med.hGlobal);
                }
                ReleaseStgMedium(&med);
            }
            return out;
        };
        // Windows hands back long names, while %TEMP% may be written in 8.3 form (C:\Users\RUNNER~1\... on
        // GitHub's runners): both lists are compared by their long names
        auto longKey = [](const std::wstring& p) {
            wchar_t buf[MAX_PATH * 2] = {};
            const DWORD n = GetLongPathNameW(p.c_str(), buf, MAX_PATH * 2);
            return PathUtils::NormalizePathKey((n > 0 && n < MAX_PATH * 2) ? std::wstring(buf, n) : p);
        };
        auto sameSet = [&longKey](std::vector<std::wstring> a, std::vector<std::wstring> b) {
            for (auto& s : a) s = longKey(s);
            for (auto& s : b) s = longKey(s);
            std::sort(a.begin(), a.end());
            std::sort(b.begin(), b.end());
            return a == b;
        };

        IDataObject* oneFolder = FileEngine::CreateShellDataObject({ f1, f2 });
        const std::vector<std::wstring> oneGot = hdropPaths(oneFolder);
        if (oneFolder) oneFolder->Release();
        IDataObject* twoFolders = FileEngine::CreateShellDataObject({ f1, f3 });
        const std::vector<std::wstring> twoGot = hdropPaths(twoFolders);
        if (twoFolders) twoFolders->Release();
        IDataObject* missing = FileEngine::CreateShellDataObject({ baseDir + L"\\t43_missing\\nothing.txt" });
        const bool missingGaveNothing = (missing == nullptr);
        if (missing) missing->Release();

        const bool okOne = sameSet(oneGot, { f1, f2 });
        const bool okTwo = sameSet(twoGot, { f1, f3 });
        const std::wstring detail = L"one folder: " + std::to_wstring(oneGot.size()) + (okOne ? L" path(s) ok" : L" path(s) WRONG") +
                                    L"; two folders: " + std::to_wstring(twoGot.size()) + (okTwo ? L" path(s) ok" : L" path(s) WRONG") +
                                    L"; missing file: " + (missingGaveNothing ? L"no object" : L"object made");
        tc.Record(okOne && okTwo && missingGaveNothing, L"Stage13.Test43_DragOut_ShellDataObject_HDrop", detail);

#ifdef _WIN32
        // Test 13.43b: the same files with their folder written with forward slashes ("C:/...", typed or pasted that way
        // in the address bar). Windows' file functions take such a path, its shell does not, so nothing in that folder
        // could be dragged out (the user's report of 2026-11-27: every drag out of "W:/WaitingRoom\...\chosen" was
        // refused). The data object is made with backslashes now, and a typed "W:/folder" opens as "W:\folder".
        {
            std::wstring s1 = f1, s2 = f2;
            std::replace(s1.begin(), s1.end(), L'\\', L'/');
            std::replace(s2.begin(), s2.end(), L'\\', L'/');
            IDataObject* slashed = FileEngine::CreateShellDataObject({ s1, s2 });
            const std::vector<std::wstring> slashGot = hdropPaths(slashed);
            if (slashed) slashed->Release();
            const bool okSlashed = sameSet(slashGot, { f1, f2 }) &&
                std::none_of(slashGot.begin(), slashGot.end(), [](const std::wstring& p) { return p.find(L'/') != std::wstring::npos; });
            const bool okResolve =
                FileEngine::ResolveAddressInput(L"W:/WaitingRoom\\Funai_LH7-M32BB\\chosen") == L"W:\\WaitingRoom\\Funai_LH7-M32BB\\chosen" &&
                FileEngine::ResolveAddressInput(L"w:/") == L"w:\\" &&
                FileEngine::ResolveAddressInput(L"//nas/Main/") == L"\\\\nas\\Main" &&
                FileEngine::ResolveAddressInput(L"ftp://example.com/pub/") == L"ftp://example.com/pub";
            tc.Record(okSlashed && okResolve, L"Stage13.Test43b_DragOut_FolderWrittenWithForwardSlashes",
                      L"data object: " + std::to_wstring(slashGot.size()) + (okSlashed ? L" path(s) ok" : L" path(s) WRONG") +
                      L"; typed W:/ paths: " + (okResolve ? L"backslashes" : L"WRONG"));
        }
#endif
    }

    // Test 13.44: the "Programy" list is read on a worker thread and the read ends (a registry error used to be
    // skipped index by index, which never ends when the error repeats); a normal Windows has entries
    {
        const ULONGLONG t0 = GetTickCount64();
        std::vector<InstalledProgram> programs;
        std::thread reader([&programs]() { programs = ProgramInventory::ReadInstalled(); });
        reader.join();
        const ULONGLONG ms = GetTickCount64() - t0;
        tc.Record(ms < 30000 && !programs.empty(), L"Stage13.Test44_Programs_ReadInstalled_OnWorkerThread",
                  std::to_wstring(programs.size()) + L" entries in " + std::to_wstring(ms) + L" ms");
    }

    tm.Shutdown();
    RemoveTestTreeRecursive(baseDir);
}

// ============================================================================
// Stage 14: Next-100 File Formats Verification (#1–#100 across all 5 engines)
// ============================================================================
static std::vector<uint8_t> BuildStoreZipForTest(const std::vector<std::pair<std::string, std::vector<uint8_t>>>& files) {
    std::vector<uint8_t> z;
    auto p16 = [&](uint16_t v) { z.push_back(v & 0xFFu); z.push_back((v >> 8) & 0xFFu); };
    auto p32 = [&](uint32_t v) {
        z.push_back(v & 0xFFu); z.push_back((v >> 8) & 0xFFu);
        z.push_back((v >> 16) & 0xFFu); z.push_back((v >> 24) & 0xFFu);
    };
    std::vector<uint32_t> offs;
    for (const auto& kv : files) {
        offs.push_back(static_cast<uint32_t>(z.size()));
        uint16_t fnLen = static_cast<uint16_t>(kv.first.size());
        uint32_t dLen  = static_cast<uint32_t>(kv.second.size());
        p32(0x04034B50u); p16(20); p16(0); p16(0); p16(0); p16(0);
        p32(0); p32(dLen); p32(dLen); p16(fnLen); p16(0);
        z.insert(z.end(), kv.first.begin(), kv.first.end());
        z.insert(z.end(), kv.second.begin(), kv.second.end());
    }
    uint32_t cdOff = static_cast<uint32_t>(z.size());
    for (size_t i = 0; i < files.size(); ++i) {
        uint16_t fnLen = static_cast<uint16_t>(files[i].first.size());
        uint32_t dLen  = static_cast<uint32_t>(files[i].second.size());
        p32(0x02014B50u); p16(20); p16(20); p16(0); p16(0); p16(0); p16(0);
        p32(0); p32(dLen); p32(dLen); p16(fnLen); p16(0); p16(0);
        p16(0); p16(0); p32(0); p32(offs[i]);
        z.insert(z.end(), files[i].first.begin(), files[i].first.end());
    }
    uint32_t cdSz = static_cast<uint32_t>(z.size()) - cdOff;
    p32(0x06054B50u); p16(0); p16(0);
    p16(static_cast<uint16_t>(files.size())); p16(static_cast<uint16_t>(files.size()));
    p32(cdSz); p32(cdOff); p16(0);
    return z;
}

static std::vector<uint8_t> BuildPosixTarForTest(const std::vector<std::pair<std::string, std::string>>& files) {
    std::vector<uint8_t> tar;
    for (const auto& kv : files) {
        uint8_t hdr[512] = {};
        std::memcpy(hdr, kv.first.data(), std::min<size_t>(kv.first.size(), 99));
        snprintf(reinterpret_cast<char*>(hdr + 100), 8, "%07o", 0644);
        snprintf(reinterpret_cast<char*>(hdr + 124), 12, "%011llo", static_cast<unsigned long long>(kv.second.size()));
        hdr[156] = '0';
        std::memcpy(hdr + 257, "ustar", 5);
        std::memset(hdr + 148, ' ', 8);
        uint32_t sum = 0;
        for (int i = 0; i < 512; ++i) sum += hdr[i];
        snprintf(reinterpret_cast<char*>(hdr + 148), 8, "%06o", sum);
        tar.insert(tar.end(), hdr, hdr + 512);
        tar.insert(tar.end(), kv.second.begin(), kv.second.end());
        size_t rem = kv.second.size() % 512;
        if (rem != 0) tar.insert(tar.end(), 512 - rem, 0);
    }
    tar.insert(tar.end(), 1024, 0);
    return tar;
}

static std::vector<uint8_t> BuildMiniValidPng4x4() {
    auto crc32 = [](const uint8_t* p, size_t n) -> uint32_t {
        uint32_t c = 0xFFFFFFFFu;
        for (size_t i = 0; i < n; ++i) {
            c ^= p[i];
            for (int b = 0; b < 8; ++b) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
        }
        return ~c;
    };
    std::vector<uint8_t> png = { 0x89,'P','N','G',0x0D,0x0A,0x1A,0x0A };
    auto addChunk = [&](const char type[4], const std::vector<uint8_t>& d) {
        auto p32be = [&](uint32_t v) {
            png.push_back((v >> 24) & 0xFFu); png.push_back((v >> 16) & 0xFFu);
            png.push_back((v >> 8) & 0xFFu);  png.push_back(v & 0xFFu);
        };
        p32be(static_cast<uint32_t>(d.size()));
        size_t tStart = png.size();
        png.insert(png.end(), type, type + 4);
        png.insert(png.end(), d.begin(), d.end());
        p32be(crc32(png.data() + tStart, 4 + d.size()));
    };
    // IHDR: 4x4, 8-bit RGB (colorType=2)
    addChunk("IHDR", { 0,0,0,4, 0,0,0,4, 8, 2, 0, 0, 0 });
    // Raw scanlines: 4 rows * (1 filter byte 0 + 4*3 RGB bytes) = 52 bytes
    std::vector<uint8_t> raw(52, 0);
    for (int y = 0; y < 4; ++y) {
        raw[y * 13] = 0;
        for (int x = 0; x < 4; ++x) {
            raw[y * 13 + 1 + x * 3 + 0] = 220;
            raw[y * 13 + 1 + x * 3 + 1] = static_cast<uint8_t>(60 + x * 40);
            raw[y * 13 + 1 + x * 3 + 2] = static_cast<uint8_t>(80 + y * 40);
        }
    }
    // Wrap in stored zlib stream: 0x78 0x01 + [0x01 LEN NLEN] + raw + Adler32BE
    uint32_t s1 = 1, s2 = 0;
    for (uint8_t b : raw) { s1 = (s1 + b) % 65521u; s2 = (s2 + s1) % 65521u; }
    uint32_t adler = (s2 << 16) | s1;
    uint16_t ulen = static_cast<uint16_t>(raw.size()), nlen = ~ulen;
    std::vector<uint8_t> z = {
        0x78, 0x01, 0x01,
        static_cast<uint8_t>(ulen & 0xFFu), static_cast<uint8_t>(ulen >> 8),
        static_cast<uint8_t>(nlen & 0xFFu), static_cast<uint8_t>(nlen >> 8)
    };
    z.insert(z.end(), raw.begin(), raw.end());
    z.push_back((adler >> 24) & 0xFFu); z.push_back((adler >> 16) & 0xFFu);
    z.push_back((adler >> 8) & 0xFFu);  z.push_back(adler & 0xFFu);
    addChunk("IDAT", z);
    addChunk("IEND", {});
    return png;
}

static void RunStage14Tests(TestCounter& tc) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::wstring baseDir = GetScratchTestDir() + L"\\Stage14_ExtendedDomainFormats";
    RemoveTestTreeRecursive(baseDir);
    CreateDirectoryW(baseDir.c_str(), nullptr);

    auto p16le = [](std::vector<uint8_t>& b, uint16_t v) { TestBytes::AppendU16LE(b, v); };
    auto p32le = [](std::vector<uint8_t>& b, uint32_t v) { TestBytes::AppendU32LE(b, v); };
    auto p64le = [](std::vector<uint8_t>& b, uint64_t v) { TestBytes::AppendU64LE(b, v); };
    auto p16be = [](std::vector<uint8_t>& b, uint16_t v) { TestBytes::AppendU16BE(b, v); };
    auto p32be = [](std::vector<uint8_t>& b, uint32_t v) { TestBytes::AppendU32BE(b, v); };
    auto p64be = [](std::vector<uint8_t>& b, uint64_t v) { TestBytes::AppendU64BE(b, v); };
    auto pf32  = [](std::vector<uint8_t>& b, float f)    { TestBytes::AppendF32LE(b, f); };

    std::vector<uint8_t> miniPng = BuildMiniValidPng4x4();

    // ------------------------------------------------------------------------
    // Test 14.1: Formats #1–#20 — ExtendedVectorRawImages (20 Camera RAW, Vector, Design & Stitch formats)
    // ------------------------------------------------------------------------
    {
        auto buildTiffCfa = [&](const char magic[4], uint16_t photometric) -> std::vector<uint8_t> {
            // 8x8 uncompressed Bayer RGGB / Grayscale TIFF
            std::vector<uint8_t> t;
            t.insert(t.end(), magic, magic + 4);
            p32le(t, 8); // IFD0 @ 8
            p16le(t, 7); // 7 entries (8 + 2 + 7*12 + 4 = 98; pixel data @ 100)
            auto tag = [&](uint16_t id, uint16_t tp, uint32_t cnt, uint32_t val) {
                p16le(t, id); p16le(t, tp); p32le(t, cnt); p32le(t, val);
            };
            tag(0x0100, 4, 1, 8);           // Width = 8
            tag(0x0101, 4, 1, 8);           // Height = 8
            tag(0x0102, 3, 1, 8);           // BitsPerSample = 8
            tag(0x0103, 3, 1, 1);           // Compression = 1 (Uncompressed)
            tag(0x0106, 3, 1, photometric); // Photometric (32803 = CFA Bayer RGGB)
            tag(0x0111, 4, 1, 100);         // StripOffsets = 100
            tag(0x0117, 4, 1, 64);          // StripByteCounts = 64
            p32le(t, 0); // nextIFD = 0
            while (t.size() < 100) t.push_back(0);
            for (int i = 0; i < 64; ++i) t.push_back(static_cast<uint8_t>((i * 17 + 40) & 0xFFu));
            return t;
        };

        std::vector<uint8_t> tiffLeCfa = buildTiffCfa("II*\0", 32803);
        std::vector<uint8_t> orfBytes  = buildTiffCfa("IIRO", 32803);
        std::vector<uint8_t> rw2Bytes  = buildTiffCfa("IIU\0", 32803);

        // Spec-compliant 8x8 1-component Baseline JPEG (ITU-T T.81 SOI + DQT + SOF0 + DHT + SOS + EOI)
        std::vector<uint8_t> miniJpeg = { 0xFF, 0xD8, 0xFF, 0xDB, 0x00, 0x43, 0x00 };
        miniJpeg.insert(miniJpeg.end(), 64, 0x08);
        miniJpeg.insert(miniJpeg.end(), {
            0xFF, 0xC0, 0x00, 0x0B, 0x08, 0x00, 0x08, 0x00, 0x08, 0x01, 0x01, 0x11, 0x00,
            0xFF, 0xC4, 0x00, 0x14, 0x00, 1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, 0x06,
            0xFF, 0xC4, 0x00, 0x14, 0x10, 1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, 0x00,
            0xFF, 0xDA, 0x00, 0x08, 0x01, 0x01, 0x00, 0x00, 0x3F, 0x00,
            0x40, 0x7F, 0xFF, 0xD9
        });

        // #2 CR3: ftypcrx  + Canon PRVW fullbox (16B header + baseline JPEG preview)
        std::vector<uint8_t> cr3;
        p32be(cr3, 16); cr3.insert(cr3.end(), {'f','t','y','p','c','r','x',' '}); p32be(cr3, 1);
        p32be(cr3, static_cast<uint32_t>(8 + 16 + miniJpeg.size()));
        cr3.insert(cr3.end(), {'P','R','V','W'});
        p32be(cr3, 0); p16be(cr3, 0); p16be(cr3, 8); p16be(cr3, 8); p16be(cr3, 0);
        p32be(cr3, static_cast<uint32_t>(miniJpeg.size()));
        cr3.insert(cr3.end(), miniJpeg.begin(), miniJpeg.end());

        // #6 RAF: FUJIFILMCCD-RAW + JPEG preview @ 0x54/0x58
        std::vector<uint8_t> raf(0x80, 0);
        std::memcpy(raf.data(), "FUJIFILMCCD-RAW 0201", 20);
        uint32_t rafOff = 0x80, rafLen = static_cast<uint32_t>(miniJpeg.size());
        raf[0x54] = (rafOff >> 24) & 0xFF; raf[0x55] = (rafOff >> 16) & 0xFF; raf[0x56] = (rafOff >> 8) & 0xFF; raf[0x57] = rafOff & 0xFF;
        raf[0x58] = (rafLen >> 24) & 0xFF; raf[0x59] = (rafLen >> 16) & 0xFF; raf[0x5A] = (rafLen >> 8) & 0xFF; raf[0x5B] = rafLen & 0xFF;
        raf.insert(raf.end(), miniJpeg.begin(), miniJpeg.end());

        // #14 Real Win32 EMF created via CreateEnhMetaFileW
        std::vector<uint8_t> emfBytes;
        {
            HDC hEmfDc = CreateEnhMetaFileW(nullptr, nullptr, nullptr, L"Explorer2\0Test\0\0");
            if (hEmfDc) {
                Rectangle(hEmfDc, 10, 10, 120, 90);
                Ellipse(hEmfDc, 20, 20, 100, 80);
                HENHMETAFILE hEmf = CloseEnhMetaFile(hEmfDc);
                if (hEmf) {
                    UINT sz = GetEnhMetaFileBits(hEmf, 0, nullptr);
                    if (sz > 0) {
                        emfBytes.resize(sz);
                        GetEnhMetaFileBits(hEmf, sz, emfBytes.data());
                    }
                    DeleteEnhMetaFile(hEmf);
                }
            }
        }

        // #13 Affinity .afphoto: Serif Persona container (00 FF 4B 41 + #Fil Thmb piece + #FAT table + #Inf trailer)
        std::vector<uint8_t> afp(16, 0);
        afp[0] = 0x00; afp[1] = 0xFF; afp[2] = 0x4B; afp[3] = 0x41; afp[4] = 0x0B;
        const uint64_t afpPieceOff = afp.size();
        afp.insert(afp.end(), { '#', 'F', 'i', 'l', 0x00 });
        afp.insert(afp.end(), miniPng.begin(), miniPng.end());
        const uint64_t afpPieceLen = afp.size() - afpPieceOff;
        const uint64_t afpFatOff = afp.size();
        afp.insert(afp.end(), { '#', 'F', 'A', 'T' });
        p64le(afp, afpPieceOff); p64le(afp, afpPieceLen); p64le(afp, afpPieceLen); p64le(afp, 0);
        afp.insert(afp.end(), { 'T', 'h', 'm', 'b', 0x00, 0x00, 0x00, 0x00 });
        const uint64_t afpFatLen = afp.size() - afpFatOff;
        afp.insert(afp.end(), { '#', 'I', 'n', 'f' });
        p64le(afp, afpFatOff); p64le(afp, afpFatLen); p32le(afp, 0);

        // #16 Photoshop .abr v1 brush
        std::vector<uint8_t> abr;
        p16be(abr, 1); p16be(abr, 1); // v1, 1 brush
        p16be(abr, 2); p32be(abr, 6 + 9 + 19 + 16); // sampled brush, 4x4
        abr.insert(abr.end(), 6 + 9, 0);
        p32be(abr, 0); p32be(abr, 0); p32be(abr, 4); p32be(abr, 4); p16be(abr, 8); abr.push_back(0);
        abr.insert(abr.end(), 16, 220);

        // #17 GIMP .pat ("GPAT" @ 20, 4x4 RGB)
        std::vector<uint8_t> pat;
        p32be(pat, 28); p32be(pat, 1); p32be(pat, 4); p32be(pat, 4); p32be(pat, 3);
        pat.insert(pat.end(), {'G','P','A','T','T','e','s','t'});
        pat.insert(pat.end(), 4 * 4 * 3, 180);

        // #18 Tajima .dst (512B header + balanced-ternary stitches + 00 00 F3)
        std::vector<uint8_t> dst(512, ' ');
        std::memcpy(dst.data(), "LA:LOGO\r", 8);
        dst.insert(dst.end(), { 0x05, 0x01, 0x03, 0x24, 0x20, 0x03, 0x0A, 0x42, 0x03, 0x00, 0x00, 0xF3 });

        // #19 Brother .pes ("#PES0001" + pecOff @ 8 + 532B PEC header + stitch bytes + FF 00)
        std::vector<uint8_t> pes(64 + 532, 0);
        std::memcpy(pes.data(), "#PES0001", 8);
        pes[8] = 64; // pecOff = 64
        pes[64 + 48] = 1; pes[64 + 49] = 2; pes[64 + 50] = 5;
        pes.insert(pes.end(), { 20, 20, 20, 0x7F, 0x6C, 20, 0xFF, 0x00 });

        struct ImgCase { const wchar_t* ext; std::vector<uint8_t> bytes; };
        auto strVec = [](const char* s) { return std::vector<uint8_t>(s, s + std::strlen(s)); };

        std::vector<ImgCase> cases = {
            { L".cr2",     tiffLeCfa },
            { L".cr3",     cr3 },
            { L".nef",     tiffLeCfa },
            { L".arw",     tiffLeCfa },
            { L".dng",     tiffLeCfa },
            { L".raf",     raf },
            { L".orf",     orfBytes },
            { L".rw2",     rw2Bytes },
            { L".pef",     tiffLeCfa },
            { L".eps",     strVec("%!PS-Adobe-3.0 EPSF-3.0\n%%BoundingBox: 0 0 100 100\n1 0 0 setrgbcolor\n10 10 moveto 90 10 lineto 50 90 lineto closepath fill\n") },
            { L".ai",      strVec("%!PS-Adobe-3.0\n%%BoundingBox: 0 0 120 120\n20 20 m 100 20 l 60 100 l f\n") },
            { L".cdr",     BuildStoreZipForTest({ { "previews/thumbnail.png", miniPng } }) },
            { L".afphoto", afp },
            { L".emf",     emfBytes },
            { L".cgm",     strVec("BEGMF 'Test'; VDCEXT (0,0) (100,100); POLYGON (10,10, 90,10, 50,90); ENDMF;") },
            { L".abr",     abr },
            { L".pat",     pat },
            { L".dst",     dst },
            { L".pes",     pes },
            { L".sixel",   strVec("\x1BPq#1;2;100;20;20!12~-#2;2;20;90;40!12~\x1B\\") }
        };
        // Also test .ans alongside .sixel (#20)
        cases.push_back({ L".ans", strVec("\x1B[1;31m\xDB\xDB\xDB Explorer2 ANSI BBS \xDB\xDB\xDB\r\n\x1B[32m\xB2\xB2\xB2 CP437 OK \xB2\xB2\xB2\r\n") });

        int okCnt = 0;
        std::wstring firstFail;
        for (size_t i = 0; i < cases.size(); ++i) {
            std::wstring fp = baseDir + L"\\img_" + std::to_wstring(i) + cases[i].ext;
            PathUtils::WriteFileBytes(fp, cases[i].bytes.data(), cases[i].bytes.size());
            ExtendedImageInfo info;
            bool ok = IsImageExtension(cases[i].ext) &&
                      ImageFormatLoader::IsExtendedImageExtension(cases[i].ext) &&
                      ImageFormatLoader::DecodeImageFile(fp, 512, info) &&
                      info.valid && info.width > 0 && info.height > 0 &&
                      info.bgraPixels.size() == static_cast<size_t>(info.width) * info.height * 4;
            if (ok) ++okCnt;
            else if (firstFail.empty()) firstFail = cases[i].ext;
        }
        tc.Record(okCnt == static_cast<int>(cases.size()),
            L"Stage14.Test1_VectorRawDesignImages",
            firstFail.empty() ? (std::to_wstring(okCnt) + L"/" + std::to_wstring(cases.size()) + L" decoded")
                              : (L"FAILED at " + firstFail));
    }

    // ------------------------------------------------------------------------
    // Test 14.2: Formats #21–#40 — ExtendedUnixGameArchives (20 Game, Linux FS & Retro Archives)
    // ------------------------------------------------------------------------
    {
        // #21 .unitypackage (TAR with <guid>/pathname + <guid>/asset)
        std::vector<uint8_t> upkg = BuildPosixTarForTest({
            { "0123456789abcdef0123456789abcdef/pathname", "Assets/Scripts/Player.cs\n" },
            { "0123456789abcdef0123456789abcdef/asset",    "public class Player {}" }
        });

        // #22 .bundle (UnityFS v6 uncompressed blocksInfo)
        std::vector<uint8_t> ufs = { 'U','n','i','t','y','F','S',0 };
        p32be(ufs, 6);
        const char* pv = "5.x.x"; ufs.insert(ufs.end(), pv, pv + 6);
        const char* ev = "2022.3.10f1"; ufs.insert(ufs.end(), ev, ev + 12);
        std::vector<uint8_t> blkInfo(16, 0);
        p32be(blkInfo, 1); // 1 block
        p32be(blkInfo, 8); p32be(blkInfo, 8); p16be(blkInfo, 0);
        p32be(blkInfo, 1); // 1 directory node
        p64be(blkInfo, 0); p64be(blkInfo, 8); p32be(blkInfo, 4);
        const char* cab = "CAB-test123"; blkInfo.insert(blkInfo.end(), cab, cab + 12);
        uint64_t totalBundleSz = ufs.size() + 20 + blkInfo.size() + 8;
        p64be(ufs, totalBundleSz);
        p32be(ufs, static_cast<uint32_t>(blkInfo.size()));
        p32be(ufs, static_cast<uint32_t>(blkInfo.size()));
        p32be(ufs, 0); // compMode = 0
        ufs.insert(ufs.end(), blkInfo.begin(), blkInfo.end());
        ufs.insert(ufs.end(), 8, 0xAA);

        // #23 .pck (Godot GDPC v1)
        std::vector<uint8_t> pck = { 'G','D','P','C' };
        p32le(pck, 1); p32le(pck, 4); p32le(pck, 2); p32le(pck, 0);
        pck.insert(pck.end(), 64, 0); // 16 reserved u32s
        p32le(pck, 1); // 1 file
        std::string gpath("res://scenes/main.tscn\0\0", 24); // 24 bytes (4B aligned)
        p32le(pck, 24);
        pck.insert(pck.end(), gpath.data(), gpath.data() + 24);
        uint64_t pckDataOff = pck.size() + 8 + 8 + 16;
        p64le(pck, pckDataOff); p64le(pck, 6);
        pck.insert(pck.end(), 16, 0); // MD5
        const char* gdBody = "GODOT4";
        pck.insert(pck.end(), gdBody, gdBody + 6);

        // #24 .rgss3a (RPG Maker VX Ace XOR table)
        std::vector<uint8_t> rgss = { 'R','G','S','S','A','D',0, 3 };
        uint32_t seedKey = 0x12345678u;
        p32le(rgss, seedKey);
        uint32_t rKey = seedKey * 9u + 3u;
        std::string rName = "Data/Actors.rvdata2";
        uint32_t rOff = 12 + 16 + static_cast<uint32_t>(rName.size()) + 16;
        p32le(rgss, rOff ^ rKey);
        p32le(rgss, 8u ^ rKey);
        p32le(rgss, 0u ^ rKey);
        p32le(rgss, static_cast<uint32_t>(rName.size()) ^ rKey);
        for (size_t i = 0; i < rName.size(); ++i) {
            rgss.push_back(static_cast<uint8_t>(rName[i] ^ ((rKey >> (8 * (i & 3))) & 0xFFu)));
        }
        p32le(rgss, 0u ^ rKey); p32le(rgss, 0); p32le(rgss, 0); p32le(rgss, 0); // sentinel fOff==0
        rgss.insert(rgss.end(), 8, 0x55);

        // #25 .xp3 (KiriKiri raw index)
        std::vector<uint8_t> xp3 = { 'X','P','3','\r','\n',' ','\n',0x1A,0x8B,0x67,0x01 };
        p64le(xp3, 19); // idxOff = 19
        std::vector<uint8_t> xpIdx;
        // File chunk -> info (4+8+8+2 + 8*2 = 38B) + segm (28B) => File payload = 12+38 + 12+28 = 90B
        xpIdx.insert(xpIdx.end(), {'F','i','l','e'}); p64le(xpIdx, 90);
        xpIdx.insert(xpIdx.end(), {'i','n','f','o'}); p64le(xpIdx, 38);
        p32le(xpIdx, 0); p64le(xpIdx, 16); p64le(xpIdx, 16); p16le(xpIdx, 8);
        const wchar_t* xpFn = L"main.ks_";
        for (int i = 0; i < 8; ++i) p16le(xpIdx, static_cast<uint16_t>(xpFn[i]));
        xpIdx.insert(xpIdx.end(), {'s','e','g','m'}); p64le(xpIdx, 28);
        p32le(xpIdx, 0); p64le(xpIdx, 0); p64le(xpIdx, 16); p64le(xpIdx, 16);
        xp3.push_back(0); // uncompressed index flag
        p64le(xp3, xpIdx.size());
        xp3.insert(xp3.end(), xpIdx.begin(), xpIdx.end());

        // #26 .mpq (Blizzard MPQ with unencrypted block table + listfile)
        std::vector<uint8_t> mpq = { 'M','P','Q',0x1A };
        p32le(mpq, 32); p32le(mpq, 96); p16le(mpq, 0); p16le(mpq, 3);
        p32le(mpq, 32); // hashTblPos
        p32le(mpq, 48); // blockTblPos @ 48
        p32le(mpq, 1);  // hashTblCount
        p32le(mpq, 1);  // blockCount = 1
        mpq.insert(mpq.end(), 16, 0xFF); // dummy hash entry
        const char* lf = "Units\\footman.mdx\r\n";
        uint32_t lfLen = static_cast<uint32_t>(std::strlen(lf));
        p32le(mpq, 64); p32le(mpq, lfLen); p32le(mpq, lfLen); p32le(mpq, 0x80000000u);
        mpq.insert(mpq.end(), lf, lf + lfLen);

        // #27 .big (EA BIGF)
        std::vector<uint8_t> big = { 'B','I','G','F' };
        p32le(big, 64); p32be(big, 1); p32be(big, 40);
        p32be(big, 40); p32be(big, 5);
        const char* bfn = "data/ini.big";
        big.insert(big.end(), bfn, bfn + 13);
        while (big.size() < 40) big.push_back(0);
        big.insert(big.end(), {'H','E','L','L','O'});

        // #28 .grp (KenSilverman)
        std::vector<uint8_t> grp(12, 0);
        std::memcpy(grp.data(), "KenSilverman", 12);
        p32le(grp, 1);
        uint8_t gent[12] = { 'D','U','K','E','.','C','O','N',0,0,0,0 };
        grp.insert(grp.end(), gent, gent + 12);
        p32le(grp, 4);
        grp.insert(grp.end(), {'G','R','P','1'});

        // #29 .pbo (Bohemia PBO)
        std::vector<uint8_t> pbo = { 0 }; // empty name -> sreV header
        p32le(pbo, 0x56657273u); p32le(pbo, 0); p32le(pbo, 0); p32le(pbo, 0); p32le(pbo, 0);
        const char* pk = "prefix"; pbo.insert(pbo.end(), pk, pk + 7);
        const char* pv2 = "dayz_code"; pbo.insert(pbo.end(), pv2, pv2 + 10);
        pbo.push_back(0); // end properties
        const char* pbf = "config.cpp"; pbo.insert(pbo.end(), pbf, pbf + 11);
        p32le(pbo, 0); p32le(pbo, 4); p32le(pbo, 0); p32le(pbo, 0); p32le(pbo, 4);
        pbo.insert(pbo.end(), 21, 0); // end of header table
        pbo.insert(pbo.end(), {'A','R','M','A'});

        // #30 .scs (SCS# HashFS v1)
        std::vector<uint8_t> scs = { 'S','C','S','#' };
        p16le(scs, 1); p16le(scs, 0); p32le(scs, 0x43495459u);
        p32le(scs, 1); p32le(scs, 20); // 1 entry @ offset 20
        p64le(scs, 0x1122334455667788ULL); p64le(scs, 52);
        p32le(scs, 0); p32le(scs, 0); p32le(scs, 4); p32le(scs, 4);
        scs.insert(scs.end(), {'S','C','S','1'});

        // #31 .squashfs (SquashFS 4.0 superblock + uncompressed inode/dir metadata + 1 file)
        std::vector<uint8_t> sqfs(96, 0);
        {
            auto put16 = [](uint8_t* p, uint16_t v) { p[0] = v & 0xFFu; p[1] = (v >> 8) & 0xFFu; };
            auto put32 = [](uint8_t* p, uint32_t v) { std::memcpy(p, &v, 4); };
            auto put64 = [](uint8_t* p, uint64_t v) { std::memcpy(p, &v, 8); };
            const char* body = "HELLO\n";
            sqfs.insert(sqfs.end(), body, body + 6); // raw file block @ 96

            std::vector<uint8_t> dirRaw;
            p32le(dirRaw, 0); p32le(dirRaw, 0); p32le(dirRaw, 2); // count-1=0, start=0, baseIno=2
            p16le(dirRaw, 32); p16le(dirRaw, 0); p16le(dirRaw, 2); p16le(dirRaw, 5);
            dirRaw.insert(dirRaw.end(), { 'h','i','.','t','x','t' });

            std::vector<uint8_t> inoRaw(68, 0);
            put16(inoRaw.data() + 0, 1); put16(inoRaw.data() + 2, 0755); put32(inoRaw.data() + 12, 1);
            put32(inoRaw.data() + 20, 2); put16(inoRaw.data() + 24, static_cast<uint16_t>(dirRaw.size() + 3));
            put32(inoRaw.data() + 28, 1);
            put16(inoRaw.data() + 32, 2); put16(inoRaw.data() + 34, 0644); put32(inoRaw.data() + 44, 2);
            put32(inoRaw.data() + 48, 96); put32(inoRaw.data() + 52, 0xFFFFFFFFu);
            put32(inoRaw.data() + 60, 6); put32(inoRaw.data() + 64, 6u | (1u << 24)); // uncompressed block

            uint64_t inoTbl = sqfs.size();
            p16le(sqfs, static_cast<uint16_t>(0x8000u | inoRaw.size()));
            sqfs.insert(sqfs.end(), inoRaw.begin(), inoRaw.end());
            uint64_t dirTbl = sqfs.size();
            p16le(sqfs, static_cast<uint16_t>(0x8000u | dirRaw.size()));
            sqfs.insert(sqfs.end(), dirRaw.begin(), dirRaw.end());

            std::memcpy(sqfs.data(), "hsqs", 4);
            put32(sqfs.data() + 4, 2); put32(sqfs.data() + 12, 4096);
            put16(sqfs.data() + 20, 1); put16(sqfs.data() + 22, 12); put16(sqfs.data() + 28, 4);
            put64(sqfs.data() + 32, 0); put64(sqfs.data() + 40, sqfs.size());
            put64(sqfs.data() + 64, inoTbl); put64(sqfs.data() + 72, dirTbl);
            put64(sqfs.data() + 80, UINT64_MAX); put64(sqfs.data() + 88, UINT64_MAX);
        }

        // #32 .erofs (0xE0F5E1E2 @ 1024 + compact root dir + child file inode)
        std::vector<uint8_t> erofs(3 * 4096, 0);
        {
            auto put16 = [](uint8_t* p, uint16_t v) { p[0] = v & 0xFFu; p[1] = (v >> 8) & 0xFFu; };
            auto put32 = [](uint8_t* p, uint32_t v) { std::memcpy(p, &v, 4); };
            auto put64 = [](uint8_t* p, uint64_t v) { std::memcpy(p, &v, 8); };
            uint8_t* sb = erofs.data() + 1024;
            put32(sb + 0, 0xE0F5E1E2u); sb[12] = 12; put16(sb + 14, 0);
            put64(sb + 16, 2); put32(sb + 36, 3); put32(sb + 40, 1); // meta_blkaddr = 1
            std::memcpy(sb + 64, "system_a", 8);

            uint8_t* n0 = erofs.data() + 4096; // NID 0: compact FLAT_INLINE root dir
            put16(n0 + 0, 2u << 1); put16(n0 + 4, 0040755u); put32(n0 + 8, 19);
            put64(n0 + 32, 2ULL); put16(n0 + 40, 12); n0[42] = 1;
            std::memcpy(n0 + 44, "init.rc", 7);

            uint8_t* n2 = erofs.data() + 4096 + 2 * 32; // NID 2: compact FLAT_PLAIN reg file @ blk 2
            put16(n2 + 0, 0); put16(n2 + 4, 0100644u); put32(n2 + 8, 7); put32(n2 + 16, 2);
            std::memcpy(erofs.data() + 2 * 4096, "on boot", 7);
        }

        // #33 .cpio ("070701" newc)
        auto buildCpioEntry = [](const char* name, const char* body) {
            char hdr[111] = {};
            size_t nlen = std::strlen(name) + 1;
            size_t blen = std::strlen(body);
            snprintf(hdr, sizeof(hdr),
                "070701%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X",
                1u, 0100644u, 0u, 0u, 1u, 0u, static_cast<unsigned>(blen), 0u, 0u, 0u, 0u, static_cast<unsigned>(nlen), 0u);
            std::vector<uint8_t> v(hdr, hdr + 110);
            v.insert(v.end(), name, name + nlen);
            while (v.size() & 3u) v.push_back(0);
            v.insert(v.end(), body, body + blen);
            while (v.size() & 3u) v.push_back(0);
            return v;
        };
        std::vector<uint8_t> cpio = buildCpioEntry("init", "#!/bin/sh\n");
        std::vector<uint8_t> cpioEnd = buildCpioEntry("TRAILER!!!", "");
        cpio.insert(cpio.end(), cpioEnd.begin(), cpioEnd.end());

        // #34 .ar ("!<arch>\n")
        std::vector<uint8_t> ar = { '!','<','a','r','c','h','>','\n' };
        char arHdr[61] = {};
        snprintf(arHdr, sizeof(arHdr), "%-16s%-12s%-6s%-6s%-8s%-10s`\n", "math.o/", "0", "0", "0", "100644", "4");
        ar.insert(ar.end(), arHdr, arHdr + 60);
        ar.insert(ar.end(), {'C','O','F','F'});

        // #35 .xar ("xar!" + uncompressed XML TOC)
        std::string xarXml = "<xar><toc><file id=\"1\"><name>Payload</name><type>file</type><data><size>4</size><length>4</length><offset>0</offset><encoding style=\"application/octet-stream\"/></data></file></toc></xar>";
        std::vector<uint8_t> xar = { 'x','a','r','!' };
        p16be(xar, 28); p16be(xar, 1);
        p64be(xar, xarXml.size()); p64be(xar, xarXml.size()); p32be(xar, 0);
        xar.insert(xar.end(), xarXml.begin(), xarXml.end());
        xar.insert(xar.end(), {'X','A','R','0'});

        // #36 .lzh (Level-0 "-lh0-")
        std::vector<uint8_t> lzh(2 + 29, 0);
        lzh[0] = 29; lzh[1] = 0;
        std::memcpy(lzh.data() + 2, "-lh0-", 5);
        lzh[7] = 4; lzh[11] = 4; lzh[20] = 0; lzh[21] = 8;
        std::memcpy(lzh.data() + 22, "GAME.DAT", 8);
        lzh.insert(lzh.end(), {'L','Z','H','0'});
        lzh.push_back(0); // end marker

        // #37 .arj (0x60 0xEA main header + file header)
        auto makeArjHdr = [&](uint8_t fType, const char* fn, uint32_t sz) {
            std::vector<uint8_t> h = { 0x60, 0xEA };
            size_t fnLen = std::strlen(fn) + 1;
            uint16_t basicSz = static_cast<uint16_t>(30 + fnLen + 1);
            p16le(h, basicSz);
            std::vector<uint8_t> body(basicSz, 0);
            body[0] = 30; body[1] = 6; body[2] = 1; body[6] = fType; // 3 is the system, 4 the flags, 5 the method (0 = stored)
            std::memcpy(body.data() + 12, &sz, 4);
            std::memcpy(body.data() + 16, &sz, 4);
            const uint32_t dataCrc = sz == 4 ? Checksum::Crc32(reinterpret_cast<const uint8_t*>("ARJ!"), 4) : 0u;
            std::memcpy(body.data() + 20, &dataCrc, 4);
            std::memcpy(body.data() + 30, fn, fnLen);
            h.insert(h.end(), body.begin(), body.end());
            p32le(h, Checksum::Crc32(body.data(), body.size())); // a header with a wrong CRC is not read
            p16le(h, 0); // no ext header
            return h;
        };
        std::vector<uint8_t> arj = makeArjHdr(2, "TEST.ARJ", 0);
        auto arjFile = makeArjHdr(0, "README.TXT", 4);
        arj.insert(arj.end(), arjFile.begin(), arjFile.end());
        arj.insert(arj.end(), {'A','R','J','!'});
        arj.insert(arj.end(), { 0x60, 0xEA, 0x00, 0x00 });

        // #38 .ace ("**ACE**" @ +7 + file block)
        std::vector<uint8_t> ace(4 + 24, 0);
        ace[2] = 24; ace[4] = 0; // archive header type 0
        std::memcpy(ace.data() + 7, "**ACE**", 7);
        // File header: hdrType=1, hdrFlags=1 (ADDSIZE), fn="DOC.TXT" (7B) => hdrSz = 31 + 7 = 38
        std::vector<uint8_t> aceFh(4 + 38, 0);
        aceFh[2] = 38; aceFh[4] = 1; aceFh[5] = 1; // hdrType=1, flag ADDSIZE
        aceFh[7] = 4; aceFh[11] = 4; // packSz=4, origSz=4
        aceFh[4 + 29] = 7;
        std::memcpy(aceFh.data() + 4 + 31, "DOC.TXT", 7);
        ace.insert(ace.end(), aceFh.begin(), aceFh.end());
        ace.insert(ace.end(), {'A','C','E','1'});

        struct ArcCase { const wchar_t* ext; std::vector<uint8_t> bytes; };
        std::vector<ArcCase> acases = {
            { L".unitypackage", upkg },
            { L".bundle",       ufs },
            { L".pck",          pck },
            { L".rgss3a",       rgss },
            { L".xp3",          xp3 },
            { L".mpq",          mpq },
            { L".big",          big },
            { L".grp",          grp },
            { L".pbo",          pbo },
            { L".scs",          scs },
            { L".squashfs",     sqfs },
            { L".erofs",        erofs },
            { L".cpio",         cpio },
            { L".ar",           ar },
            { L".xar",          xar },
            { L".lzh",          lzh },
            { L".arj",          arj },
            { L".ace",          ace },
            { L".ipa",          BuildStoreZipForTest({ { "Payload/Demo.app/Info.plist", {'P','L','S','T'} } }) },
            { L".ova",          BuildPosixTarForTest({ { "appliance.ovf", "<Envelope/>" } }) }
        };

        int okCnt = 0;
        std::wstring firstFail;
        for (size_t i = 0; i < acases.size(); ++i) {
            std::wstring fp = baseDir + L"\\arc_" + std::to_wstring(i) + acases[i].ext;
            PathUtils::WriteFileBytes(fp, acases[i].bytes.data(), acases[i].bytes.size());
            ArchiveSummaryInfo info;
            bool ok = ArchiveExplorer::IsArchiveExtension(acases[i].ext) &&
                      ArchiveExplorer::InspectArchiveFile(fp, info) &&
                      info.valid && !info.entries.empty();
            if (ok && i == 0) { // Verify .unitypackage GUID->pathname virtual extraction!
                std::vector<uint8_t> extOut;
                ok = ArchiveExplorer::ExtractSingleEntryToMemory(fp, L"Assets/Scripts/Player.cs", extOut) &&
                     extOut.size() == 22;
            }
            if (ok) ++okCnt;
            else if (firstFail.empty()) firstFail = acases[i].ext;
        }
        tc.Record(okCnt == static_cast<int>(acases.size()),
            L"Stage14.Test2_UnixFsAndGameArchives",
            firstFail.empty() ? (std::to_wstring(okCnt) + L"/20 archives inspected + extracted")
                              : (L"FAILED at " + firstFail));
    }

    // ------------------------------------------------------------------------
    // Test 14.3: Formats #41–#60 — ExtendedCadSciMeshes (20 Game, CAD, LiDAR, Robotics & Chemistry 3D formats)
    // ------------------------------------------------------------------------
    {
        auto strVec = [](const char* s) { return std::vector<uint8_t>(s, s + std::strlen(s)); };

        // #42 .ms3d ("MS3D000000" + v4 + 3 verts + 1 tri)
        std::vector<uint8_t> ms3d = { 'M','S','3','D','0','0','0','0','0','0' };
        p32le(ms3d, 4);
        p16le(ms3d, 3);
        auto addMsVert = [&](float x, float y, float z) {
            ms3d.push_back(0); pf32(ms3d, x); pf32(ms3d, y); pf32(ms3d, z);
            ms3d.push_back(0xFF); ms3d.push_back(0);
        };
        addMsVert(0,0,0); addMsVert(1,0,0); addMsVert(0,1,0);
        p16le(ms3d, 1);
        p16le(ms3d, 0); p16le(ms3d, 0); p16le(ms3d, 1); p16le(ms3d, 2);
        ms3d.insert(ms3d.end(), 36 + 24 + 2, 0); // normals(36)+s(12)+t(12)+smooth/group(2)

        // #43 .iqm ("INTERQUAKEMODEL\0" 124B header + 1 vertexarray + 1 tri + 3 float3s)
        std::vector<uint8_t> iqm(124, 0);
        std::memcpy(iqm.data(), "INTERQUAKEMODEL\0", 16);
        auto wr32 = [](std::vector<uint8_t>& b, size_t off, uint32_t v) { std::memcpy(b.data() + off, &v, 4); };
        wr32(iqm, 16, 2);   // version 2
        wr32(iqm, 36, 1);   // num_vertexarrays = 1
        wr32(iqm, 40, 3);   // num_vertexes = 3
        wr32(iqm, 44, 124); // ofs_vertexarrays = 124
        wr32(iqm, 48, 1);   // num_triangles = 1
        wr32(iqm, 52, 144); // ofs_triangles = 144
        // vertexarray @ 124 (20 bytes): type=0(POS), flags=0, format=7(FLOAT), size=3, offset=156
        p32le(iqm, 0); p32le(iqm, 0); p32le(iqm, 7); p32le(iqm, 3); p32le(iqm, 156);
        // triangle @ 144 (12 bytes)
        p32le(iqm, 0); p32le(iqm, 1); p32le(iqm, 2);
        // 3 vertices @ 156 (36 bytes)
        pf32(iqm, 0); pf32(iqm, 0); pf32(iqm, 0);
        pf32(iqm, 2); pf32(iqm, 0); pf32(iqm, 0);
        pf32(iqm, 0); pf32(iqm, 2); pf32(iqm, 1);

        // #44 .mdl (Quake "IDPO" v6)
        std::vector<uint8_t> mdl(84, 0);
        std::memcpy(mdl.data(), "IDPO", 4);
        wr32(mdl, 4, 6);
        float one = 1.0f; std::memcpy(mdl.data() + 8, &one, 4); std::memcpy(mdl.data() + 12, &one, 4); std::memcpy(mdl.data() + 16, &one, 4);
        wr32(mdl, 60, 3); wr32(mdl, 64, 1); wr32(mdl, 68, 1); // 0 skins, 3 verts, 1 tri, 1 frame
        mdl.insert(mdl.end(), 3 * 12, 0); // stverts
        p32le(mdl, 1); p32le(mdl, 0); p32le(mdl, 1); p32le(mdl, 2); // 1 tri (16B)
        p32le(mdl, 0); // simple frame
        mdl.insert(mdl.end(), 24, 0); // bbox + name
        mdl.insert(mdl.end(), { 10,10,10,0,  50,10,10,0,  10,50,30,0 }); // 3 trivertx_t

        // #45 .nif ("Gamebryo File Format, Version 20.2.0.7\n" + NiTriShapeData block)
        std::vector<uint8_t> nifBlk;
        p32le(nifBlk, 0);  // groupId
        p16le(nifBlk, 3);  // numVertices = 3
        nifBlk.push_back(0); nifBlk.push_back(0); nifBlk.push_back(1); // keep, compress, hasVertices
        pf32(nifBlk, 0.0f); pf32(nifBlk, 0.0f); pf32(nifBlk, 0.0f);
        pf32(nifBlk, 2.0f); pf32(nifBlk, 0.0f); pf32(nifBlk, 0.0f);
        pf32(nifBlk, 0.0f); pf32(nifBlk, 2.0f); pf32(nifBlk, 1.0f);
        p16le(nifBlk, 0); nifBlk.push_back(0); // dataFlags, hasNormals
        pf32(nifBlk, 0.0f); pf32(nifBlk, 0.0f); pf32(nifBlk, 0.0f); pf32(nifBlk, 2.0f); // center + radius
        nifBlk.push_back(0); p16le(nifBlk, 0x4000u); p32le(nifBlk, 0xFFFFFFFFu); // hasColors, consistency, addData
        p16le(nifBlk, 1); p32le(nifBlk, 3); nifBlk.push_back(1); // 1 triangle, 3 pts, hasTriangles
        p16le(nifBlk, 0); p16le(nifBlk, 1); p16le(nifBlk, 2);
        p16le(nifBlk, 0); // numMatchGroups

        std::vector<uint8_t> nif = strVec("Gamebryo File Format, Version 20.2.0.7\n");
        p32le(nif, 0x14020007u); nif.push_back(1); p32le(nif, 0); p32le(nif, 1); // ver, LE, userVer=0, numBlocks=1
        p16le(nif, 1); p32le(nif, 14);
        nif.insert(nif.end(), { 'N','i','T','r','i','S','h','a','p','e','D','a','t','a' });
        p16le(nif, 0); p32le(nif, static_cast<uint32_t>(nifBlk.size()));
        p32le(nif, 0); p32le(nif, 0); p32le(nif, 0); // strings/groups
        nif.insert(nif.end(), nifBlk.begin(), nifBlk.end());
        p32le(nif, 1); p32le(nif, 0);

        // #46 .b3d ("BB3D" + MESH -> VRTS + TRIS)
        std::vector<uint8_t> b3dVerts;
        p32le(b3dVerts, 0); p32le(b3dVerts, 0); p32le(b3dVerts, 0);
        pf32(b3dVerts, 0); pf32(b3dVerts, 0); pf32(b3dVerts, 0);
        pf32(b3dVerts, 1); pf32(b3dVerts, 0); pf32(b3dVerts, 0);
        pf32(b3dVerts, 0); pf32(b3dVerts, 1); pf32(b3dVerts, 0);
        std::vector<uint8_t> b3dTris;
        p32le(b3dTris, 0xFFFFFFFFu); p32le(b3dTris, 0); p32le(b3dTris, 1); p32le(b3dTris, 2);
        std::vector<uint8_t> b3d = { 'B','B','3','D' };
        uint32_t mLen = static_cast<uint32_t>(4 + 8 + b3dVerts.size() + 8 + b3dTris.size());
        p32le(b3d, 4 + 8 + mLen); p32le(b3d, 1);
        b3d.insert(b3d.end(), {'M','E','S','H'}); p32le(b3d, mLen); p32le(b3d, 0xFFFFFFFFu);
        b3d.insert(b3d.end(), {'V','R','T','S'}); p32le(b3d, static_cast<uint32_t>(b3dVerts.size()));
        b3d.insert(b3d.end(), b3dVerts.begin(), b3dVerts.end());
        b3d.insert(b3d.end(), {'T','R','I','S'}); p32le(b3d, static_cast<uint32_t>(b3dTris.size()));
        b3d.insert(b3d.end(), b3dTris.begin(), b3dTris.end());

        // #48 .ctm ("OCTM" v5 "RAW\0" 3 verts 1 tri)
        std::vector<uint8_t> ctm = { 'O','C','T','M' };
        p32le(ctm, 5); ctm.insert(ctm.end(), {'R','A','W',0});
        p32le(ctm, 3); p32le(ctm, 1); p32le(ctm, 0); p32le(ctm, 0); p32le(ctm, 0); p32le(ctm, 0);
        ctm.insert(ctm.end(), {'I','N','D','X'}); p32le(ctm, 0); p32le(ctm, 1); p32le(ctm, 2);
        ctm.insert(ctm.end(), {'V','E','R','T'});
        pf32(ctm, 0); pf32(ctm, 0); pf32(ctm, 0);
        pf32(ctm, 1); pf32(ctm, 0); pf32(ctm, 0);
        pf32(ctm, 0); pf32(ctm, 1); pf32(ctm, 0);

        // #49 .drc ("DRACO" 2.2 Sequential uncompressed 3-vert 1-tri mesh)
        std::vector<uint8_t> drc = {
            'D','R','A','C','O', 2, 2, 1, 0, 0, 0, // v2.2, TRIANGULAR_MESH, SEQUENTIAL
            1, 3, 1, 0, 1, 2,                       // 1 face, 3 pts, uncompressed indices 0,1,2
            1, 1, 0, 9, 3, 0, 0, 0                  // 1 decoder, 1 attr POSITION DT_FLOAT32x3 generic
        };
        pf32(drc, 0.0f); pf32(drc, 0.0f); pf32(drc, 0.0f);
        pf32(drc, 1.5f); pf32(drc, 0.0f); pf32(drc, 0.0f);
        pf32(drc, 0.0f); pf32(drc, 1.5f); pf32(drc, 0.5f);

        // #51 .jt (80-byte "Version 9.5 JT " header + TOC + uncompressed Tri-Strip Set LOD segment)
        std::string jtHdr = "Version 9.5 JT                                                                  ";
        std::vector<uint8_t> jt(jtHdr.begin(), jtHdr.end());
        jt.push_back(0);   // byteOrder = 0 (LE)
        p32le(jt, 0);      // emptyField
        p32le(jt, 89);     // tocOffset = 89
        // TOC @ 89: 1 entry (28 bytes for JT v9): GUID(16) + segOff(4)=121 + segLen(4)=24+48=72 + segAttr(4)=(6<<24)
        uint8_t jtGuid[16] = { 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16 };
        p32le(jt, 1);
        jt.insert(jt.end(), jtGuid, jtGuid + 16);
        p32le(jt, 121);    // segOff = 89 + 4 + 28 = 121
        p32le(jt, 24 + 48);// segLen = 72
        p32le(jt, 6u << 24);
        // Segment @ 121: 24-byte header (GUID(16) + segType(4) + segLen(4)) + TriStripSet payload (48B)
        jt.insert(jt.end(), jtGuid, jtGuid + 16);
        p32le(jt, 6); p32le(jt, 72);
        p32le(jt, 1); p32le(jt, 0); p32le(jt, 3); // numStrips=1, stripOffsets=[0, 3]
        pf32(jt, 0.0f); pf32(jt, 0.0f); pf32(jt, 0.0f);
        pf32(jt, 2.0f); pf32(jt, 0.0f); pf32(jt, 0.0f);
        pf32(jt, 0.0f); pf32(jt, 2.0f); pf32(jt, 1.0f);

        // #55 .e57 (Authentic ASTM E2807 1024B CRC32C-paged scan with CompressedVectorSection + DataPacket + XML)
        std::vector<uint8_t> e57;
        {
            std::string e57Xml =
                "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                "<e57Root type=\"Structure\" xmlns=\"http://www.astm.org/COMMIT/E57/2010-e57-v1.0\">"
                "<data3D type=\"Vector\" allowHeterogeneousChildren=\"1\"><vectorChild type=\"Structure\">"
                "<points type=\"CompressedVector\" fileOffset=\"48\" recordCount=\"3\">"
                "<prototype type=\"Structure\">"
                "<cartesianX type=\"Float\" precision=\"single\"/>"
                "<cartesianY type=\"Float\" precision=\"single\"/>"
                "<cartesianZ type=\"Float\" precision=\"single\"/>"
                "</prototype></points></vectorChild></data3D></e57Root>";
            // DataPacket (12B header+lengths + 36B planar floats = 48B -> lenMinus1 = 47)
            std::vector<uint8_t> pkt;
            pkt.push_back(1); pkt.push_back(0); p16le(pkt, 47); p16le(pkt, 3);
            p16le(pkt, 12); p16le(pkt, 12); p16le(pkt, 12);
            pf32(pkt, 1.0f); pf32(pkt, -1.0f); pf32(pkt, 2.0f); // X[0..2]
            pf32(pkt, 2.0f); pf32(pkt,  1.5f); pf32(pkt, 0.0f); // Y[0..2]
            pf32(pkt, 0.5f); pf32(pkt,  2.0f); pf32(pkt, 1.2f); // Z[0..2]

            std::vector<uint8_t> logPg;
            logPg.insert(logPg.end(), { 'A','S','T','M','-','E','5','7' });
            p32le(logPg, 1); p32le(logPg, 0);
            p64le(logPg, 1024ULL); // filePhysicalLength = 1 page (1024B)
            uint64_t xmlOff = 48ULL + 32ULL + pkt.size();
            p64le(logPg, xmlOff);
            p64le(logPg, static_cast<uint64_t>(e57Xml.size()));
            p64le(logPg, 1024ULL);
            // CompressedVectorSection @ 48 (32B)
            logPg.push_back(1); logPg.insert(logPg.end(), 7, 0);
            p64le(logPg, 32ULL + pkt.size());
            p64le(logPg, 80ULL);
            p64le(logPg, 0ULL);
            logPg.insert(logPg.end(), pkt.begin(), pkt.end());
            logPg.insert(logPg.end(), e57Xml.begin(), e57Xml.end());
            logPg.resize(1020, 0);
            uint32_t crc = 0xFFFFFFFFu;
            for (uint8_t b : logPg) {
                crc ^= b;
                for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0x82F63B78u & (0u - (crc & 1u)));
            }
            crc = ~crc;
            e57 = std::move(logPg);
            e57.push_back(static_cast<uint8_t>((crc >> 24) & 0xFFu));
            e57.push_back(static_cast<uint8_t>((crc >> 16) & 0xFFu));
            e57.push_back(static_cast<uint8_t>((crc >>  8) & 0xFFu));
            e57.push_back(static_cast<uint8_t>(crc & 0xFFu));
        }

        // #56 .laz ("LASF" 227B LAS 1.2 header + 4 uncompressed Format-0 point records)
        std::vector<uint8_t> laz(227, 0);
        std::memcpy(laz.data(), "LASF", 4);
        laz[24] = 1; laz[25] = 2;
        uint16_t lazHdrSz = 227, lazRecLen = 20;
        uint32_t lazPtOff = 227, lazNPts = 4;
        std::memcpy(laz.data() + 94, &lazHdrSz, 2);
        std::memcpy(laz.data() + 96, &lazPtOff, 4);
        laz[104] = 0; // Format 0 uncompressed
        std::memcpy(laz.data() + 105, &lazRecLen, 2);
        std::memcpy(laz.data() + 107, &lazNPts, 4);
        double lazSc = 0.01, mx = 50.0, mn = 0.0;
        std::memcpy(laz.data() + 131, &lazSc, 8); std::memcpy(laz.data() + 139, &lazSc, 8); std::memcpy(laz.data() + 147, &lazSc, 8);
        std::memcpy(laz.data() + 179, &mx, 8); std::memcpy(laz.data() + 187, &mn, 8);
        std::memcpy(laz.data() + 195, &mx, 8); std::memcpy(laz.data() + 203, &mn, 8);
        std::memcpy(laz.data() + 211, &mx, 8); std::memcpy(laz.data() + 219, &mn, 8);
        for (int p = 0; p < 4; ++p) {
            p32le(laz, p * 500); p32le(laz, (p & 1) * 500); p32le(laz, p * 200);
            p64le(laz, 0);
        }

        // #58 .vrm (GLB 2.0 header + JSON + BIN)
        std::string vrmJson = "{\"asset\":{\"version\":\"2.0\"},\"extensionsUsed\":[\"VRM\"],\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},{\"buffer\":0,\"byteOffset\":36,\"byteLength\":6}],\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},{\"bufferView\":1,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}],\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":1}]}]}";
        while (vrmJson.size() & 3u) vrmJson.push_back(' ');
        std::vector<uint8_t> vrmBin;
        pf32(vrmBin, 0); pf32(vrmBin, 0); pf32(vrmBin, 0);
        pf32(vrmBin, 1); pf32(vrmBin, 0); pf32(vrmBin, 0);
        pf32(vrmBin, 0); pf32(vrmBin, 1); pf32(vrmBin, 0);
        p16le(vrmBin, 0); p16le(vrmBin, 1); p16le(vrmBin, 2);
        while (vrmBin.size() & 3u) vrmBin.push_back(0);
        std::vector<uint8_t> vrm = { 'g','l','T','F' };
        p32le(vrm, 2);
        p32le(vrm, static_cast<uint32_t>(12 + 8 + vrmJson.size() + 8 + vrmBin.size()));
        p32le(vrm, static_cast<uint32_t>(vrmJson.size()));
        vrm.insert(vrm.end(), {'J','S','O','N'});
        vrm.insert(vrm.end(), vrmJson.begin(), vrmJson.end());
        p32le(vrm, static_cast<uint32_t>(vrmBin.size()));
        vrm.insert(vrm.end(), {'B','I','N',0});
        vrm.insert(vrm.end(), vrmBin.begin(), vrmBin.end());

        struct M3dCase { const wchar_t* ext; std::vector<uint8_t> bytes; };
        std::vector<M3dCase> mcases = {
            { L".x",     strVec("xof 0303txt 0032\nMesh {\n 3;\n 0.0;0.0;0.0;,\n 1.0;0.0;0.0;,\n 0.0;1.0;0.0;;\n 1;\n 3;0,1,2;;\n}\n") },
            { L".ms3d",  ms3d },
            { L".iqm",   iqm },
            { L".mdl",   mdl },
            { L".nif",   nif },
            { L".b3d",   b3d },
            { L".ac",    strVec("AC3Db\nOBJECT poly\nnumvert 3\n0 0 0\n1 0 0\n0 1 0\nnumsurf 1\nSURF 0\nrefs 3\n0 0 0\n1 0 0\n2 0 0\nkids 0\n") },
            { L".ctm",   ctm },
            { L".drc",   drc },
            { L".3dxml", strVec("<Model_3dxml><Positions>0 0 0 1 0 0 0 1 0</Positions><Faces><Face triangles=\"0 1 2\"/></Faces></Model_3dxml>") },
            { L".jt",    jt },
            { L".brep",  strVec("DBRep_DrawableShape\nTriangulations 1\n3 1 0 0.01\n0 0 0 1 0 0 0 1 0\n1 2 3\n") },
            { L".sat",   strVec(
                "700 0 1 0\n@13 Explorer2Test @8 ACIS 7.0 @4 2026\n1 1e-06 1e-10\n"
                "-0 body $-1 $1 $-1 $-1 #\n"
                "-1 lump $-1 $-1 $2 $0 #\n"
                "-2 shell $-1 $-1 $-1 $3 $-1 $1 #\n"
                "-3 face $-1 $-1 $4 $2 $-1 $5 forward single #\n"
                "-4 loop $-1 $-1 $7 $3 #\n"
                "-5 plane-surface $-1 0 0 0 0 0 1 1 0 0 forward_v I I I I #\n"
                "-6 straight-curve $-1 0 0 0 1 0 0 I I #\n"
                "-7 coedge $-1 $8 $9 $-1 $10 forward $4 #\n"
                "-8 coedge $-1 $9 $7 $-1 $11 forward $4 #\n"
                "-9 coedge $-1 $7 $8 $-1 $12 forward $4 #\n"
                "-10 edge $-1 $13 $14 $-1 $6 forward #\n"
                "-11 edge $-1 $14 $15 $-1 $6 forward #\n"
                "-12 edge $-1 $15 $13 $-1 $6 forward #\n"
                "-13 vertex $-1 $-1 $16 #\n"
                "-14 vertex $-1 $-1 $17 #\n"
                "-15 vertex $-1 $-1 $18 #\n"
                "-16 point $-1 0 0 0 #\n"
                "-17 point $-1 10 0 0 #\n"
                "-18 point $-1 0 10 5 #\n"
                "End-of-ACIS-data\n") },
            { L".x_t",   strVec(
                "**PART1;MC=WIN64;\nSCH_3300002_33000;\n**END_OF_HEADER**\n"
                "body 1 $2 ?;\nshell 2 $10;\n"
                "point 30 0.0 0.0 0.0;\npoint 31 6.0 0.0 0.0;\npoint 32 0.0 8.0 2.0;\n"
                "vertex 40 $30;\nvertex 41 $31;\nvertex 42 $32;\n"
                "line 50 0.0 0.0 0.0 1.0 0.0 0.0;\nplane 60 0.0 0.0 0.0 0.0 0.0 1.0;\n"
                "edge 70 $40 $41 $50 +;\nedge 71 $41 $42 $50 +;\nedge 72 $42 $40 $50 +;\n"
                "fin 80 $81 $70 +;\nfin 81 $82 $71 +;\nfin 82 $80 $72 +;\n"
                "loop 20 $10 $80;\nface 10 ? $20 $60 +;\n**END_OF_PART**\n") },
            { L".e57",   e57 },
            { L".laz",   laz },
            { L".urdf",  strVec("<robot name=\"arm\"><link name=\"base\"><visual><geometry><box size=\"0.5 0.5 0.2\"/></geometry></visual></link></robot>") },
            { L".vrm",   vrm },
            { L".cif",   strVec("data_Si\n_cell_length_a 5.43\n_cell_length_b 5.43\n_cell_length_c 5.43\nloop_\n_atom_site_fract_x\n_atom_site_fract_y\n_atom_site_fract_z\n0.0 0.0 0.0\n0.25 0.25 0.25\n") },
            { L".mol2",  strVec("@<TRIPOS>MOLECULE\nH2O\n@<TRIPOS>ATOM\n1 O 0.0 0.0 0.0 O.3\n2 H 0.96 0.0 0.0 H\n3 H -0.24 0.93 0.0 H\n@<TRIPOS>BOND\n1 1 2 1\n2 1 3 1\n") }
        };
        // Also test .gro (#60)
        mcases.push_back({ L".gro", strVec("Water\n3\n    1SOL     OW    1   0.100   0.200   0.300\n    1SOL    HW1    2   0.190   0.200   0.300\n    1SOL    HW2    3   0.080   0.290   0.300\n   1.0 1.0 1.0\n") });

        int okCnt = 0;
        std::wstring firstFail;
        for (size_t i = 0; i < mcases.size(); ++i) {
            std::wstring fp = baseDir + L"\\m3d_" + std::to_wstring(i) + mcases[i].ext;
            PathUtils::WriteFileBytes(fp, mcases[i].bytes.data(), mcases[i].bytes.size());
            LoadedMesh3D mesh;
            bool ok = Model3DViewer::Is3DModelExtension(mcases[i].ext) &&
                      Model3DViewer::InspectMeshFile(fp, mesh) &&
                      mesh.loadedOk && !mesh.vertices.empty() && !mesh.tris.empty();
            if (ok) ++okCnt;
            else if (firstFail.empty()) firstFail = mcases[i].ext;
        }
        tc.Record(okCnt == static_cast<int>(mcases.size()),
            L"Stage14.Test3_CadLidarChemAndGameMeshes",
            firstFail.empty() ? (std::to_wstring(okCnt) + L"/" + std::to_wstring(mcases.size()) + L" 3D models parsed")
                              : (L"FAILED at " + firstFail));
    }

    // ------------------------------------------------------------------------
    // Test 14.4: Formats #61–#80 — ExtendedIndustrialWaveEda (20 Schematics, OASIS, FPGA, Scope, Auto & PLC formats)
    // ------------------------------------------------------------------------
    {
        auto strVec = [](const char* s) { return std::vector<uint8_t>(s, s + std::strlen(s)); };

        // #66 .oas ("%SEMI-OASIS\r\n" + START + CELL + RECTANGLE + END)
        std::vector<uint8_t> oas = strVec("%SEMI-OASIS\r\n");
        oas.insert(oas.end(), { 1, 3, '1','.','0', 0, 0xE8, 0x07, 1 }); // START: ver="1.0", unit=1000, offset-flag=1
        oas.insert(oas.end(), { 14, 3, 'T','O','P' });                  // CELL "TOP"
        oas.insert(oas.end(), { 20, 0x7B, 1, 0, 40, 20, 0, 0 });        // RECTANGLE L|D|W|H|X|Y: layer=1 w=40 h=20 x=0 y=0
        oas.push_back(2);                                               // END + 12 zero table offsets + pad + scheme
        oas.insert(oas.end(), 14, 0);

        // #71 .sr (Sigrok ZIP with metadata + logic-1-1)
        std::string srMeta = "[device 1]\ncapturefile=logic-1\ntotal probes=4\nsamplerate=1 MHz\nprobe1=CLK\nprobe2=MOSI\n";
        std::vector<uint8_t> srSamples = { 0x01, 0x03, 0x02, 0x00, 0x05, 0x07, 0x01, 0x00 };
        std::vector<uint8_t> srZip = BuildStoreZipForTest({
            { "metadata", std::vector<uint8_t>(srMeta.begin(), srMeta.end()) },
            { "logic-1-1", srSamples }
        });

        // #72 .sal (Saleae Logic 2 ZIP with meta.json + authentic <SALEAE> v0 digital-0.bin)
        std::string salMeta = "{\"name\":\"SPI\",\"channels\":[{\"type\":\"Digital\",\"index\":0,\"name\":\"SCLK\"}]}";
        std::vector<uint8_t> salDig0(44 + 4 * 8, 0);
        {
            std::memcpy(salDig0.data(), "<SALEAE>", 8);
            double tBeg = 0.0, tEnd = 0.001;
            uint64_t nTr = 4;
            std::memcpy(salDig0.data() + 20, &tBeg, 8);
            std::memcpy(salDig0.data() + 28, &tEnd, 8);
            std::memcpy(salDig0.data() + 36, &nTr, 8);
            const double edges[4] = { 0.0001, 0.0003, 0.0006, 0.0008 };
            std::memcpy(salDig0.data() + 44, edges, sizeof(edges));
        }
        std::vector<uint8_t> salZip = BuildStoreZipForTest({
            { "meta.json", std::vector<uint8_t>(salMeta.begin(), salMeta.end()) },
            { "digital-0.bin", salDig0 }
        });

        // #73 .wfm (Tektronix WFM#003 binary with LE marker + INT16 curve buffer)
        std::vector<uint8_t> wfm(838 + 64 * 2, 0);
        {
            wfm[0] = 0x0F; wfm[1] = 0x0F;
            std::memcpy(wfm.data() + 2, ":WFM#003", 8);
            wfm[10] = 4;
            uint32_t rem = static_cast<uint32_t>(wfm.size() - 15), cOff = 838, postOff = 128;
            std::memcpy(wfm.data() + 11, &rem, 4);
            wfm[15] = 2; // INT16
            std::memcpy(wfm.data() + 16, &cOff, 4);
            double dScale = 0.001;
            std::memcpy(wfm.data() + 168, &dScale, 8);
            std::memcpy(wfm.data() + (838 - 30) + 18, &postOff, 4);
            for (int i = 0; i < 64; ++i) {
                int16_t sv = static_cast<int16_t>((i % 16) * 200 - 1500);
                std::memcpy(wfm.data() + 838 + i * 2, &sv, 2);
            }
        }

        // #74 .mf4 (ASAM MDF 4.x "MDF     " 64B ID + ##HD -> ##DG -> ##CG -> ##CN + ##DT records)
        std::vector<uint8_t> mf4(64, 0);
        {
            std::memcpy(mf4.data(), "MDF     4.10    Explorer", 24);
            uint16_t mdfVer = 410u;
            std::memcpy(mf4.data() + 28, &mdfVer, 2);
            auto addBlk = [&](const char id4[5], std::initializer_list<uint64_t> links, const std::vector<uint8_t>& pay) -> uint64_t {
                while ((mf4.size() & 7u) != 0u) mf4.push_back(0);
                uint64_t off = mf4.size();
                uint64_t blkLen = 24ULL + links.size() * 8ULL + pay.size();
                uint64_t lnkCnt = links.size();
                mf4.insert(mf4.end(), id4, id4 + 4);
                mf4.insert(mf4.end(), 4, 0);
                p64le(mf4, blkLen);
                p64le(mf4, lnkCnt);
                for (uint64_t lk : links) p64le(mf4, lk);
                mf4.insert(mf4.end(), pay.begin(), pay.end());
                return off;
            };
            addBlk("##HD", { 0, 0, 0, 0, 0, 0 }, std::vector<uint8_t>(32, 0));
            std::string sigNm = "EngineSpeed_RPM";
            std::vector<uint8_t> txPay(sigNm.begin(), sigNm.end()); txPay.push_back(0);
            uint64_t txOff = addBlk("##TX", {}, txPay);
            auto mkCn = [](uint8_t cnType, uint8_t dType, uint32_t bOff, uint32_t bCnt) {
                std::vector<uint8_t> p(72, 0);
                p[0] = cnType; p[2] = dType;
                std::memcpy(p.data() + 4, &bOff, 4);
                std::memcpy(p.data() + 8, &bCnt, 4);
                return p;
            };
            uint64_t cnSig  = addBlk("##CN", { 0,     0, txOff, 0, 0, 0, 0, 0 }, mkCn(0u, 4u, 8u, 32u));
            uint64_t cnTime = addBlk("##CN", { cnSig, 0, 0,     0, 0, 0, 0, 0 }, mkCn(2u, 4u, 0u, 64u));
            std::vector<uint8_t> dtPay(16 * 12, 0);
            for (int r = 0; r < 16; ++r) {
                double tSec = r * 0.01;
                float rpm = 850.0f + r * 120.0f;
                std::memcpy(dtPay.data() + r * 12 + 0, &tSec, 8);
                std::memcpy(dtPay.data() + r * 12 + 8, &rpm,  4);
            }
            uint64_t dtOff = addBlk("##DT", {}, dtPay);
            std::vector<uint8_t> cgPay(32, 0);
            uint64_t cyc = 16; uint32_t recSz = 12;
            std::memcpy(cgPay.data() + 8,  &cyc,   8);
            std::memcpy(cgPay.data() + 24, &recSz, 4);
            uint64_t cgOff = addBlk("##CG", { 0ULL, cnTime, 0ULL, 0ULL }, cgPay);
            uint64_t dgOff = addBlk("##DG", { 0ULL, cgOff,  dtOff, 0ULL }, std::vector<uint8_t>(8, 0));
            std::memcpy(mf4.data() + 88, &dgOff, 8); // ##HD.hd_dg_first
        }

        // #80 .sof (Intel/Altera 12-byte SRAM Object File header + TLV packet directory + bitstream)
        std::vector<uint8_t> sof = { 'S','O','F',0 };
        p32le(sof, 0); // reserved/version word @ 4..7
        p32le(sof, 2); // 2 packets @ 8..11
        p16le(sof, 2); p32le(sof, 13);
        const char sofPart[] = "EP4CE22F17C6";
        sof.insert(sof.end(), sofPart, sofPart + 13);
        p16le(sof, 6); p32le(sof, 64);
        for (int i = 0; i < 64; ++i) sof.push_back(static_cast<uint8_t>((i * 37 + 0x5A) & 0xFFu));

        struct EdaCase { const wchar_t* ext; std::vector<uint8_t> bytes; };
        std::vector<EdaCase> ecases = {
            { L".kicad_sym", strVec("(kicad_symbol_lib (symbol \"MCU\" (rectangle (start -5 5) (end 5 -5)) (pin input line (at -7.62 2.54 0) (length 2.54) (name \"CLK\") (number \"1\"))))") },
            { L".ses",       strVec("(session \"board.ses\" (routes (network_out (net VCC (wire (path F.Cu 250 0 0 10000 5000))))))") },
            { L".pos",       strVec("# Ref Val Package PosX PosY Rot Side\nU1 STM32 LQFP-48 25.0 30.0 90.0 top\nR1 10k 0603 12.5 18.0 0.0 top\n") },
            { L".ibs",       strVec("[IBIS Ver] 5.0\n[Component] DDR4_DRAM\n[Pulldown]\n-1.0 -0.05 -0.04 -0.06\n0.0 0.0 0.0 0.0\n1.2 0.04 0.03 0.05\n") },
            { L".s4p",       strVec("# GHZ S MA R 50\n1.0  0.1 0  0.9 -20  0.02 0  0.01 0   0.9 -20 0.1 0 0.01 0 0.02 0   0.02 0 0.01 0 0.1 0 0.88 -22   0.01 0 0.02 0 0.88 -22 0.1 0\n5.0  0.2 0  0.8 -80  0.04 0  0.02 0   0.8 -80 0.2 0 0.02 0 0.04 0   0.04 0 0.02 0 0.2 0 0.79 -85   0.02 0 0.04 0 0.79 -85 0.2 0\n") },
            { L".oas",       oas },
            { L".xdc",       strVec("set_property PACKAGE_PIN A1 [get_ports clk_100m]\nset_property PACKAGE_PIN B4 [get_ports rst_n]\ncreate_clock -period 10.0 [get_ports clk_100m]\n") },
            { L".qsf",       strVec("set_global_assignment -name DEVICE 5CSEMA5F31C6\nset_location_assignment PIN_C3 -to led[0]\nset_location_assignment PIN_D5 -to sw[0]\n") },
            { L".jed",       strVec("\x02GAL16V8*\nQP20*QF2194*\nL0000 1010110011110000*\n\x03") },
            { L".svf",       strVec("! JTAG Test\nSIR 6 TDI (09);\nSDR 32 TDI (12345678) TDO (87654321);\nRUNTEST 100 TCK;\n") },
            { L".sr",        srZip },
            { L".sal",       salZip },
            { L".wfm",       wfm },
            { L".mf4",       mf4 },
            { L".ldf",       strVec("LIN_description_file;\nLIN_speed = 19.2 kbps;\nNodes { Master: BCM_Master, 5 ms, 0.1 ms ; Slaves: Wiper_Slave, Rain_Sensor ; }\nSignals { WiperCmd: 4, 0, BCM_Master, Wiper_Slave ; }\nFrames { Frm_Wiper: 0x12, BCM_Master, 4 { WiperCmd, 0 ; } }\n") },
            { L".arxml",     strVec("<AUTOSAR><AR-PACKAGES><AR-PACKAGE><SHORT-NAME>Pkg</SHORT-NAME><ELEMENTS><ECU-INSTANCE><SHORT-NAME>ChassisGateway</SHORT-NAME></ECU-INSTANCE><ECU-INSTANCE><SHORT-NAME>RadarECU</SHORT-NAME></ECU-INSTANCE></ELEMENTS></AR-PACKAGE></AR-PACKAGES></AUTOSAR>") },
            { L".eds",       strVec("[DeviceInfo]\nVendorName=Beckhoff\nProductName=EL2008\n[1000]\nParameterName=DeviceType\nDefaultValue=0x00020191\n[1018]\nParameterName=IdentityObject\n[1400]\nParameterName=RPDO1\n[1400sub1]\nParameterName=COB-ID\nDefaultValue=0x201\n") },
            { L".gsdml",     strVec("<ISO15745Profile><ProfileBody><DeviceIdentity VendorID=\"0x002A\" DeviceID=\"0x0105\"><VendorName Value=\"Siemens\"/></DeviceIdentity><ApplicationProcess><ModuleList><ModuleItem ID=\"DI_16x24VDC\"/><ModuleItem ID=\"DQ_16x24VDC\"/></ModuleList></ApplicationProcess></ProfileBody></ISO15745Profile>") },
            { L".l5x",       strVec("<RSLogix5000Content><Controller Name=\"LinePLC\"><Programs><Program Name=\"Main\"><Routines><Routine Name=\"MainRoutine\" Type=\"RLL\"><RLLContent><Rung Number=\"0\"><Text>XIC(Start_Btn)XIO(Fault_Bit)OTE(Pump_Run);</Text></Rung></RLLContent></Routine></Routines></Program></Programs></Controller></RSLogix5000Content>") },
            { L".sof",       sof }
        };

        int okCnt = 0;
        std::wstring firstFail;
        for (size_t i = 0; i < ecases.size(); ++i) {
            std::wstring fp = baseDir + L"\\eda_" + std::to_wstring(i) + ecases[i].ext;
            PathUtils::WriteFileBytes(fp, ecases[i].bytes.data(), ecases[i].bytes.size());
            ParsedEdaBoard brd;
            bool ok = EdaViewer::IsEdaExtension(ecases[i].ext) &&
                      EdaViewer::InspectEdaFile(fp, brd) &&
                      brd.valid &&
                      (!brd.traces.empty() || !brd.pads.empty() || !brd.components.empty() || !brd.circles.empty());
            if (ok) ++okCnt;
            else if (firstFail.empty()) firstFail = ecases[i].ext;
        }
        tc.Record(okCnt == static_cast<int>(ecases.size()),
            L"Stage14.Test4_IndustrialFpgaAndWaveEda",
            firstFail.empty() ? (std::to_wstring(okCnt) + L"/20 EDA/Silicon/FPGA/Auto/PLC boards rendered")
                              : (L"FAILED at " + firstFail));
    }

    // ------------------------------------------------------------------------
    // Test 14.5: Formats #81–#100 — ExtendedDatabaseSystemDocs (20 DB, Protobuf, SecOps, Forensics, Audio & Doc formats)
    // ------------------------------------------------------------------------
    {
        auto strVec = [](const char* s) { return std::vector<uint8_t>(s, s + std::strlen(s)); };

        // #81 .accdb (Microsoft Access ACE 4KB multi-page DB: MSysObjects + user TDEF + DATA rows)
        std::vector<uint8_t> accdb(6 * 4096, 0);
        accdb[0] = 0x00; accdb[1] = 0x01;
        std::memcpy(accdb.data() + 4, "Standard ACE DB", 15);
        accdb[0x14] = 2; // ACE 12+
        {
            auto put16 = [](uint8_t* p, uint16_t v) { p[0] = v & 0xFFu; p[1] = (v >> 8) & 0xFFu; };
            auto put32 = [](uint8_t* p, uint32_t v) { std::memcpy(p, &v, 4); };
            // Page 4: User table TDEF (2 cols: Id LONG fixed, Label TEXT var)
            uint8_t* ut = accdb.data() + 4 * 4096;
            ut[0] = 0x02; ut[1] = 0x01; put32(ut + 16, 2);
            ut[40] = 0x53; // 'S' user table
            put16(ut + 41, 2); put16(ut + 43, 1); put16(ut + 45, 2);
            uint8_t* c0 = ut + 63;
            c0[0] = 0x04; put16(c0 + 5, 0); put16(c0 + 9, 0); c0[15] = 0x01; put16(c0 + 21, 0); put16(c0 + 23, 4);
            uint8_t* c1 = ut + 63 + 25;
            c1[0] = 0x0A; put16(c1 + 5, 1); put16(c1 + 7, 0); put16(c1 + 9, 1); c1[15] = 0x02; put16(c1 + 23, 64);
            size_t np = 63 + 50;
            auto wrName = [&](const char* nm) {
                size_t len = std::strlen(nm);
                put16(ut + np, static_cast<uint16_t>(len * 2)); np += 2;
                for (size_t i = 0; i < len; ++i) { put16(ut + np, static_cast<uint8_t>(nm[i])); np += 2; }
            };
            wrName("Id"); wrName("Label");
            put32(ut + 8, static_cast<uint32_t>(np));

            // Page 5: User table DATA (2 rows owned by TDEF page 4)
            uint8_t* ud = accdb.data() + 5 * 4096;
            ud[0] = 0x01; ud[1] = 0x01; put32(ud + 4, 4); put16(ud + 12, 2);
            size_t curEnd = 4096;
            const char* labels[2] = { "Node_Alpha", "Node_Beta" };
            for (int rIdx = 0; rIdx < 2; ++rIdx) {
                std::vector<uint8_t> r;
                p16le(r, 2);
                p32le(r, 100 + rIdx);
                uint16_t v0 = static_cast<uint16_t>(r.size());
                r.push_back(0xFF); r.push_back(0xFE);
                r.insert(r.end(), labels[rIdx], labels[rIdx] + std::strlen(labels[rIdx]));
                uint16_t eod = static_cast<uint16_t>(r.size());
                p16le(r, eod); p16le(r, v0); p16le(r, 1);
                r.push_back(0x03); // null bitmap: both columns non-null
                curEnd -= r.size();
                std::memcpy(ud + curEnd, r.data(), r.size());
                put16(ud + 14 + rIdx * 2, static_cast<uint16_t>(curEnd));
            }
        }

        // #82 .rdb (Redis v0009 snapshot with AUX + DB 0 + key "user:1" = "Alice")
        std::vector<uint8_t> rdb = { 'R','E','D','I','S','0','0','0','9',
            0xFA, 9, 'r','e','d','i','s','-','v','e','r', 5, '7','.','2','.','0',
            0xFE, 0,
            0x00, 6, 'u','s','e','r',':','1', 5, 'A','l','i','c','e',
            0xFF };

        // #83 .sst (LevelDB SSTable with 1 KV + 48-byte footer 0xDB4775248B80FB57ULL)
        std::vector<uint8_t> sst;
        // shared=0, nonShared=4 ("key1"), valLen=4 ("val1")
        sst.insert(sst.end(), { 0, 4, 'k','e','y','1', 4, 'v','a','l','1' });
        p32le(sst, 0); p32le(sst, 1); // restart[0]=0, numRestarts=1
        sst.insert(sst.end(), { 0, 0,0,0,0 }); // trailer
        uint8_t metaOffByte = static_cast<uint8_t>(sst.size());
        size_t footerStart = sst.size();
        sst.insert(sst.end(), { metaOffByte, 5, metaOffByte, 5 });
        while (sst.size() < footerStart + 40) sst.push_back(0);
        p64le(sst, 0xDB4775248B80FB57ULL);

        // #84 .pmtiles ("PMTiles\x03" 127-byte v3 header with Warsaw bounding box)
        std::vector<uint8_t> pmt(160, 0);
        std::memcpy(pmt.data(), "PMTiles\x03", 8);
        pmt[98] = 2; pmt[99] = 1; pmt[100] = 0; pmt[101] = 14;
        auto wrI32 = [&](size_t off, int32_t v) { std::memcpy(pmt.data() + off, &v, 4); };
        wrI32(102, 208000000); wrI32(106, 521000000); // minLon=20.8, minLat=52.1
        wrI32(110, 212000000); wrI32(114, 524000000); // maxLon=21.2, maxLat=52.4
        pmt[118] = 11;
        wrI32(119, 210122000); wrI32(123, 522297000); // center Warsaw

        // #85 .pb (Protobuf: field 1 varint=42, field 2 string="Explorer2")
        std::vector<uint8_t> pb = { 0x08, 42, 0x12, 9, 'E','x','p','l','o','r','e','r','2' };

        // #89 .gpg (OpenPGP old-format Tag 13 User ID packet: ctb = 0x80 | (13<<2) = 0xB4)
        std::vector<uint8_t> gpg = { 0xB4, 19 };
        const char* uid = "Alice <a@test.local>";
        gpg.insert(gpg.end(), uid, uid + 19);

        // #90 .jks (Java KeyStore 0xFEEDFEED v2 with 1 TrustedCert entry)
        std::vector<uint8_t> jks;
        p32be(jks, 0xFEEDFEEDu); p32be(jks, 2); p32be(jks, 1);
        p32be(jks, 2); // tag=2 TrustedCert
        p16be(jks, 4); jks.insert(jks.end(), {'r','o','o','t'});
        p64be(jks, 1700000000000ULL);
        p16be(jks, 5); jks.insert(jks.end(), {'X','.','5','0','9'});
        p32be(jks, 4); jks.insert(jks.end(), {0x30, 0x02, 0x05, 0x00});

        // #91 .cat (ASN.1 DER SPC_CATALOG_LIST OID + ReferenceTag + SHA-1 OCTET STRING)
        std::vector<uint8_t> cat = {
            0x30, 0x30,
            0x06, 0x0A, 0x2B,0x06,0x01,0x04,0x01,0x82,0x37,0x0C,0x01,0x01,
            0x13, 0x0C, 'M','S','_','W','i','n','_','D','r','v','6','4',
            0x04, 0x14, 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20
        };

        // #92 .hiv + NTUSER.DAT ("regf" 4096B header + "hbin" + "nk" cell)
        std::vector<uint8_t> hiv(4096 + 512, 0);
        std::memcpy(hiv.data(), "regf", 4);
        hiv[4] = 1; hiv[8] = 1; hiv[20] = 1; hiv[24] = 5; hiv[36] = 0x20;
        std::memcpy(hiv.data() + 4096, "hbin", 4);
        uint32_t hbSz = 512; std::memcpy(hiv.data() + 4096 + 8, &hbSz, 4);
        int32_t nkCellSz = -96; std::memcpy(hiv.data() + 4096 + 32, &nkCellSz, 4);
        uint8_t* nk = hiv.data() + 4096 + 36;
        nk[0] = 'n'; nk[1] = 'k'; nk[2] = 0x20; nk[20] = 3; nk[36] = 2; nk[72] = 8;
        std::memcpy(nk + 76, "Software", 8);

        // #93 .etl (Valid 4096B WMI_BUFFER_HEADER + 0xC0 EVENT_TRACE_HEADER + 64-bit EVENT_HEADER)
        std::vector<uint8_t> etl(4096, 0);
        {
            uint32_t etlBufSz = 4096;
            std::memcpy(etl.data() + 0, &etlBufSz, 4);
            // Record 0 @ 72: EVENT_TRACE_HEADER (48B) + 64-bit TRACE_LOGFILE_HEADER (280B + UTF-16 strings = 368B -> total 416B)
            uint16_t rec0Sz = 416;
            std::memcpy(etl.data() + 72, &rec0Sz, 2);
            etl[72 + 2] = 0x00u;
            etl[72 + 3] = 0xC0u; // TRACE_HEADER_FLAG | TRACE_HEADER_EVENT_TRACE
            etl[72 + 4] = 0x00u; // EVENT_TRACE_TYPE_INFO
            etl[72 + 5] = 4u;
            uint32_t tid0 = 100, pid0 = 4;
            std::memcpy(etl.data() + 72 + 8,  &tid0, 4);
            std::memcpy(etl.data() + 72 + 12, &pid0, 4);
            uint64_t ts0 = 133801632000000000ULL;
            std::memcpy(etl.data() + 72 + 16, &ts0, 8);
            uint8_t* lh = etl.data() + 72 + 48;
            std::memcpy(lh + 0, &etlBufSz, 4);
            lh[4] = 10; lh[5] = 0;
            uint32_t bld = 22631, procs = 16, bufsWr = 1, ptrSz = 8, mhz = 3600;
            std::memcpy(lh + 8,  &bld,    4);
            std::memcpy(lh + 12, &procs,  4);
            std::memcpy(lh + 36, &bufsWr, 4);
            std::memcpy(lh + 44, &ptrSz,  4);
            std::memcpy(lh + 52, &mhz,    4);
            const wchar_t* etlStr = L"NT Kernel Logger";
            std::memcpy(lh + 280, etlStr, 17 * sizeof(wchar_t));
            // Record 1 @ 72 + 416 = 488: 64-bit Vista+ EVENT_HEADER (96B)
            uint8_t* r1 = etl.data() + 488;
            uint16_t rec1Sz = 96;
            std::memcpy(r1 + 0, &rec1Sz, 2);
            r1[2] = 0x13u; r1[3] = 0xC0u;
            uint32_t tid1 = 4200, pid1 = 1840;
            std::memcpy(r1 + 8,  &tid1, 4);
            std::memcpy(r1 + 12, &pid1, 4);
            uint64_t ts1 = 133801632050000000ULL;
            std::memcpy(r1 + 16, &ts1, 8);
            uint16_t evId = 42;
            std::memcpy(r1 + 40, &evId, 2);
            r1[44] = 4; r1[45] = 1;
            uint32_t validEnd = 488 + 96;
            std::memcpy(etl.data() + 4,  &validEnd, 4); // SavedOffset
            std::memcpy(etl.data() + 48, &validEnd, 4); // Offset
        }

        // #94 .pol ("PReg\x01\0\0\0" + UTF-16 [Software\Policies;NoAutorun;4;4;1])
        std::vector<uint8_t> pol = { 'P','R','e','g', 1,0,0,0 };
        auto pushW = [&](const wchar_t* s, bool nul) {
            while (*s) p16le(pol, static_cast<uint16_t>(*s++));
            if (nul) p16le(pol, 0);
        };
        p16le(pol, L'['); pushW(L"Software\\Policies", true);
        p16le(pol, L';'); pushW(L"NoAutorun", true);
        p16le(pol, L';'); p32le(pol, 4);
        p16le(pol, L';'); p32le(pol, 4);
        p16le(pol, L';'); p32le(pol, 1);
        p16le(pol, L']');

        // #95 .sid ("PSID" 124B header)
        std::vector<uint8_t> sid(128, 0);
        std::memcpy(sid.data(), "PSID", 4);
        sid[5] = 2; sid[7] = 0x7C; sid[15] = 3; sid[17] = 1;
        std::memcpy(sid.data() + 0x16, "Commando", 8);
        std::memcpy(sid.data() + 0x36, "Rob Hubbard", 11);

        // #98 .uasset (0x9E2A83C1 UE4 package summary + NameMap)
        std::vector<uint8_t> uas;
        p32le(uas, 0x9E2A83C1u);
        p32le(uas, static_cast<uint32_t>(-7)); // LegacyFileVersion -7 (UE4)
        p32le(uas, 0); p32le(uas, 522); p32le(uas, 0);
        p32le(uas, 0); // 0 custom versions
        p32le(uas, 128); // TotalHeaderSize
        p32le(uas, 5); uas.insert(uas.end(), {'N','o','n','e',0}); // FolderName FString
        p32le(uas, 0); // PackageFlags
        p32le(uas, 1); // NameCount = 1
        uint32_t nmOff = static_cast<uint32_t>(uas.size() + 4 + 28);
        p32le(uas, nmOff);
        uas.insert(uas.end(), 28, 0); // LocalizationId(4) + GatherableTextData(8) + Export/Import counts & offsets(16)
        p32le(uas, 11); uas.insert(uas.end(), {'B','P','_','P','l','a','y','e','r','1',0});
        p32le(uas, 0);

        // #100 .vsdx (ZIP with visio/pages/page1.xml)
        std::string vxml = "<PageContents><Shapes><Shape ID='1'><Text>Load Balancer</Text></Shape></Shapes></PageContents>";
        std::vector<uint8_t> vsdx = BuildStoreZipForTest({
            { "visio/pages/page1.xml", std::vector<uint8_t>(vxml.begin(), vxml.end()) }
        });

        struct DocCase { const wchar_t* ext; std::vector<uint8_t> bytes; bool expectGeo = false; };
        std::vector<DocCase> dcases = {
            { L".accdb",    accdb },
            { L".rdb",      rdb },
            { L".sst",      sst },
            { L".pmtiles",  pmt, true },
            { L".pb",       pb },
            { L".tfstate",  strVec("{\"version\":4,\"terraform_version\":\"1.7.0\",\"resources\":[{\"mode\":\"managed\",\"type\":\"aws_s3_bucket\",\"name\":\"logs\",\"provider\":\"aws\"}]}") },
            { L".sarif",    strVec("{\"version\":\"2.1.0\",\"runs\":[{\"tool\":{\"driver\":{\"name\":\"ClangTidy\"}},\"results\":[{\"ruleId\":\"bugprone-use-after-move\",\"level\":\"error\",\"message\":{\"text\":\"Moved\"}}]}]}") },
            { L".spdx",     strVec("SPDXVersion: SPDX-2.3\nPackageName: zlib\nPackageVersion: 1.3.1\nPackageLicenseConcluded: Zlib\n") },
            { L".gpg",      gpg },
            { L".jks",      jks },
            { L".cat",      cat },
            { L".hiv",      hiv },
            { L".etl",      etl },
            { L".pol",      pol },
            { L".sid",      sid },
            { L".musicxml", strVec("<score-partwise><work><work-title>Prelude</work-title></work><part id='P1'><measure number='1'><note><pitch><step>C</step><octave>4</octave></pitch><type>quarter</type></note></measure></part></score-partwise>") },
            { L".xmp",      strVec("<x:xmpmeta><rdf:RDF><rdf:Description crs:Temperature=\"5400\" crs:Exposure2012=\"+0.65\" xmp:Rating=\"5\"/></rdf:RDF></x:xmpmeta>") },
            { L".uasset",   uas },
            { L".prefab",   strVec("%YAML 1.1\n--- !u!1 &1001\nGameObject:\n  m_Name: HeroCharacter\n--- !u!4 &1002\nTransform:\n  m_LocalPosition: {x: 0, y: 1.8, z: 0}\n") },
            { L".vsdx",     vsdx }
        };

        int okCnt = 0;
        std::wstring firstFail;
        for (size_t i = 0; i < dcases.size(); ++i) {
            std::wstring fp = baseDir + L"\\doc_" + std::to_wstring(i) + dcases[i].ext;
            PathUtils::WriteFileBytes(fp, dcases[i].bytes.data(), dcases[i].bytes.size());
            ParsedOfficeDocument doc;
            bool ok = SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(dcases[i].ext) &&
                      SpreadsheetDocViewer::InspectOfficeFile(fp, doc) &&
                      doc.valid && !doc.sheets.empty() && doc.sheets[0].rows.size() >= 2 &&
                      (!dcases[i].expectGeo || (doc.hasGeoTrack && doc.geoPoints.size() >= 4));
            if (ok) ++okCnt;
            else if (firstFail.empty()) firstFail = dcases[i].ext;
        }

        // Also verify NTUSER.DAT ("regf" magic with .dat extension)
        std::wstring ntuserPath = baseDir + L"\\NTUSER.DAT";
        PathUtils::WriteFileBytes(ntuserPath, hiv.data(), hiv.size());
        ParsedOfficeDocument ntDoc;
        bool ntOk = SpreadsheetDocViewer::InspectOfficeFile(ntuserPath, ntDoc) && ntDoc.valid && !ntDoc.sheets.empty();

        tc.Record(okCnt == static_cast<int>(dcases.size()) && ntOk,
            L"Stage14.Test5_DatabaseSecOpsDocs_And_NTUSER_DAT",
            firstFail.empty() ? (std::to_wstring(okCnt) + L"/20 doc/db/secops formats + NTUSER.DAT + PMTiles GeoMap")
                              : (L"FAILED at " + firstFail));
    }

    RemoveTestTreeRecursive(baseDir);
}

// Stage 16: the logic behind the forum reports of 2026-11-19 that needs no window: the details columns of a list
// that is too narrow for them, the version comparison of the update note, and the Win+E registry override (on a
// scratch key, never the real one).
static void RunStage16Tests(TestCounter& tc) {
    const float stored[5] = { 320.0f, 145.0f, 155.0f, 115.0f, 128.0f };     // the default widths: 863 in all
    auto sum = [](const float w[5]) { return w[0] + w[1] + w[2] + w[3] + w[4]; };

    {
        float w[5] = {};
        FitDetailsColumns(stored, true, 1200.0f, w);
        bool same = true;
        for (int c = 0; c < 5; ++c) same = same && (w[c] == stored[c]);
        tc.Record(same, L"Stage16.Test1_DetailsColumns_WideListKeepsStoredWidths");
    }
    {
        // A 1024 px wide window with the 265 px tree: the list has 737 for its columns. Only the name gives way.
        float w[5] = {};
        FitDetailsColumns(stored, true, 737.0f, w);
        const bool ok = sum(w) <= 737.01f && w[0] >= 150.0f && w[0] < 320.0f &&
                        w[1] == 145.0f && w[2] == 155.0f && w[3] == 115.0f && w[4] == 128.0f;
        tc.Record(ok, L"Stage16.Test2_DetailsColumns_1024Screen_RowButtonsStayInView",
                  L"name " + std::to_wstring(static_cast<int>(w[0])) + L", total " + std::to_wstring(static_cast<int>(sum(w))));
    }
    {
        // A split pane on that screen (357 for the columns): type and date are left out, the row buttons stay
        float w[5] = {};
        FitDetailsColumns(stored, true, 357.0f, w);
        const bool ok = sum(w) <= 357.01f && w[2] == 0.0f && w[1] == 0.0f && w[4] == 128.0f && w[3] >= 76.0f && w[0] >= 60.0f;
        tc.Record(ok, L"Stage16.Test3_DetailsColumns_NarrowSplitPane_HidesTypeAndDateFirst",
                  L"name " + std::to_wstring(static_cast<int>(w[0])) + L", size " + std::to_wstring(static_cast<int>(w[3])));
    }
    {
        // No row buttons (Ten komputer, a repository): the last column is gone whatever the width; and however
        // narrow the list, no width is negative and the name keeps a usable minimum
        float wide[5] = {}, tiny[5] = {};
        FitDetailsColumns(stored, false, 2000.0f, wide);
        FitDetailsColumns(stored, true, 40.0f, tiny);
        bool noneNegative = true;
        for (int c = 0; c < 5; ++c) noneNegative = noneNegative && tiny[c] >= 0.0f;
        const bool ok = wide[4] == 0.0f && wide[0] == 320.0f && noneNegative && tiny[0] >= 60.0f &&
                        tiny[1] == 0.0f && tiny[2] == 0.0f && tiny[3] == 0.0f && tiny[4] == 0.0f;
        tc.Record(ok, L"Stage16.Test4_DetailsColumns_NoRowButtons_And_VeryNarrowList");
    }
    {
        // A hidden column's room goes back to the name, but never beyond the width the user gave it
        const float narrowName[5] = { 100.0f, 145.0f, 155.0f, 115.0f, 128.0f };
        float w[5] = {};
        FitDetailsColumns(narrowName, true, 400.0f, w);
        tc.Record(sum(w) <= 400.01f && w[0] <= 100.01f && w[4] == 128.0f, L"Stage16.Test5_DetailsColumns_NameNeverWiderThanStored",
                  L"name " + std::to_wstring(static_cast<int>(w[0])));
    }
    {
        using UpdateCheck::CompareVersions;
        const bool ok = CompareVersions(L"v1.0.25", L"1.0.24") > 0 &&
                        CompareVersions(L"1.0.9", L"1.0.10") < 0 &&            // numbers, not text
                        CompareVersions(L"v1.0.24", L"1.0.24 (3f51126)") == 0 &&
                        CompareVersions(L"2.0", L"1.9.99") > 0 &&
                        CompareVersions(L"1.0.24", L"1.0.24.41") < 0 &&
                        CompareVersions(L"latest", L"1.0.0") == 0 &&           // unreadable: never "newer"
                        CompareVersions(L"", L"1.0.0") == 0;
        tc.Record(ok, L"Stage16.Test6_UpdateCheck_CompareVersions");
    }
    {
        using UpdateCheck::TagFromReleaseJson;
        // The tag of the document itself, not the text "tag_name" quoted inside the release notes
        const std::string good =
            "{\"url\":\"https://api.github.com/x\",\"author\":{\"login\":\"someone\"},\"tag_name\":\"v1.0.25\","
            "\"name\":\"Explorer2 v1.0.25\",\"body\":\"notes with \\\"tag_name\\\": \\\"v9.9.9\\\" inside\"}";
        const bool ok = TagFromReleaseJson(good) == L"v1.0.25" &&
                        TagFromReleaseJson("{\"tag_name\":\"<b>v2</b>\"}").empty() &&     // not a plain version name
                        TagFromReleaseJson("{\"tag_name\":\"nightly\"}").empty() &&       // no number to compare
                        TagFromReleaseJson("{\"tag_name\":125}").empty() &&
                        TagFromReleaseJson("{\"message\":\"Not Found\"}").empty() &&
                        TagFromReleaseJson("<html>proxy login</html>").empty() &&
                        TagFromReleaseJson("").empty();
        tc.Record(ok, L"Stage16.Test7_UpdateCheck_TagFromReleaseJson");
    }
    {
        using WinEOverride::ExeOfCommand;
        const bool ok = ExeOfCommand(L"\"C:\\Program Files\\Explorer2\\Explorer2.exe\" /x") == L"C:\\Program Files\\Explorer2\\Explorer2.exe" &&
                        ExeOfCommand(L"C:\\Tools\\Explorer2.exe /x") == L"C:\\Tools\\Explorer2.exe" &&
                        ExeOfCommand(L"  \"D:\\e2.exe\"") == L"D:\\e2.exe" &&
                        ExeOfCommand(L"").empty();
        tc.Record(ok, L"Stage16.Test8_WinEOverride_ExeOfCommand");
    }
    {
        // The ribbon's twelve tabs: designed widths and (roughly) the widths of the Polish captions
        const std::vector<float> natural = { 56, 112, 96, 66, 92, 74, 74, 80, 84, 52, 98, 48 };
        const std::vector<float> textW   = { 22, 97, 80, 36, 76, 54, 38, 56, 62, 24, 84, 20 };
        auto total = [](const std::vector<float>& v) { float t = 0.0f; for (float x : v) t += x; return t; };

        // Room for all: the designed widths
        const std::vector<float> roomy = FitRibbonTabWidths(natural, textW, 1100.0f);
        bool ok1 = (roomy == natural);

        // A little too narrow: every caption still whole, the strip filled exactly
        const std::vector<float> snug = FitRibbonTabWidths(natural, textW, 860.0f);
        bool ok2 = std::fabs(total(snug) - 860.0f) < 0.5f;
        for (size_t i = 0; i < snug.size(); ++i) ok2 = ok2 && snug[i] >= textW[i] + kRibbonTabPadTight - 0.01f && snug[i] <= natural[i] + 0.01f;

        // Much too narrow (150% UI scale in a 1224 px window leaves 670): short captions whole, the long ones cut
        // to one common width, and nothing wider than the room
        const std::vector<float> tight = FitRibbonTabWidths(natural, textW, 670.0f);
        bool ok3 = total(tight) <= 670.5f;
        float cutWidth = 0.0f;
        int cutCount = 0;
        for (size_t i = 0; i < tight.size(); ++i) {
            const float need = textW[i] + kRibbonTabPadTight;
            if (tight[i] < need - 0.01f) {
                ++cutCount;
                if (cutWidth == 0.0f) cutWidth = tight[i];
                ok3 = ok3 && std::fabs(tight[i] - cutWidth) < 0.01f;
            } else {
                ok3 = ok3 && std::fabs(tight[i] - need) < 0.01f;
            }
        }
        ok3 = ok3 && cutCount >= 2 && cutCount <= 5 && cutWidth >= 60.0f &&
              std::fabs(tight[9] - (24.0f + kRibbonTabPadTight)) < 0.01f;       // "LAN" is never cut

        // Absurdly narrow: no tab below the minimum (the strip is then wider than the room, which the caller clips)
        const std::vector<float> tiny = FitRibbonTabWidths(natural, textW, 100.0f);
        bool ok4 = true;
        for (float w : tiny) ok4 = ok4 && w >= kRibbonTabMinWidth - 0.01f;

        // A caption longer than its tab's design gets the room it needs while there is room
        const std::vector<float> longCap = FitRibbonTabWidths({ 50.0f, 50.0f }, { 80.0f, 20.0f }, 400.0f);
        const bool ok5 = longCap.size() == 2 && std::fabs(longCap[0] - (80.0f + kRibbonTabPadRoomy)) < 0.01f && longCap[1] == 50.0f;

        tc.Record(ok1 && ok2 && ok3 && ok4 && ok5 && FitRibbonTabWidths({}, {}, 500.0f).empty(),
                  L"Stage16.Test10_RibbonTabs_FitWithoutOverlap",
                  std::wstring(L"roomy=") + (ok1 ? L"ok" : L"FAIL") + L" snug=" + (ok2 ? L"ok" : L"FAIL") +
                  L" tight=" + (ok3 ? L"ok" : L"FAIL") + L" (cut " + std::to_wstring(cutCount) + L" to " + std::to_wstring(static_cast<int>(cutWidth)) +
                  L") tiny=" + (ok4 ? L"ok" : L"FAIL") + L" longCaption=" + (ok5 ? L"ok" : L"FAIL"));
    }
    {
        // Sections of the navigation tree can be switched off; the drives stay
        FileEngine fe;
        const std::vector<std::pair<std::wstring, std::wstring>> noPins;
        auto has = [](const std::vector<TreeNode>& nodes, const wchar_t* normKey) {
            for (const auto& n : nodes) { if (n.normKey == normKey) return true; }
            return false;
        };
        const auto all = fe.BuildNavigationTree(Lang::PL, noPins);
        const auto none = fe.BuildNavigationTree(Lang::PL, noPins, 0u);
        const auto onlyBin = fe.BuildNavigationTree(Lang::PL, noPins, FileEngine::kNavRecycleBin);
        const bool ok = !all.empty() && all[0].normKey == L"__HEADER_QA__" &&
                        has(all, L"__RECYCLE_BIN__") && has(all, L"__HEADER_FTP__") && has(all, L"__HEADER_PC__") &&
                        !none.empty() && none[0].normKey == L"__HEADER_PC__" &&
                        !has(none, L"__HEADER_QA__") && !has(none, L"__RECYCLE_BIN__") && !has(none, L"__HEADER_FTP__") &&
                        has(onlyBin, L"__RECYCLE_BIN__") && !has(onlyBin, L"__HEADER_QA__") && !has(onlyBin, L"__HEADER_FTP__") &&
                        has(onlyBin, L"__HEADER_PC__");
        tc.Record(ok, L"Stage16.Test11_NavTree_SectionsCanBeHidden",
                  L"all=" + std::to_wstring(all.size()) + L" none=" + std::to_wstring(none.size()) + L" onlyBin=" + std::to_wstring(onlyBin.size()));
    }
    {
        // A pin read back from the settings file has only its path: one of the user's own folders (Desktop,
        // Downloads...) is still shown under the program's name for it, in the program's language
        FileEngine fe;
        bool ok = true;
        size_t checked = 0;
        for (Lang lang : { Lang::PL, Lang::EN }) {
            const auto own = FileEngine::GetDefaultQuickAccessFolders(lang);
            std::vector<std::pair<std::wstring, std::wstring>> pins;
            for (const auto& [label, path] : own) {
                std::wstring raw = PathUtils::GetFileName(path);
                pins.push_back({ raw.empty() ? path : raw, path });         // as LoadUiSettings makes them
            }
            pins.push_back({ L"zwykly_folder", L"C:\\e2_selftest_no_such_folder\\zwykly_folder" });
            const auto tree = fe.BuildNavigationTree(lang, pins, FileEngine::kNavQuickAccess);
            ok = ok && tree.size() >= pins.size() + 1;
            for (size_t i = 0; ok && i < own.size(); ++i) {
                ok = tree[i + 1].isQuickAccess && tree[i + 1].label == own[i].first && tree[i + 1].path == own[i].second;
                ++checked;
            }
            ok = ok && tree[own.size() + 1].label == L"zwykly_folder";     // any other pin keeps its own label
        }
        tc.Record(ok, L"Stage16.Test12_NavTree_PinnedOwnFoldersKeepLocalizedNames", L"folders checked: " + std::to_wstring(checked));
    }

    // ---- Linux storage readers: text of udisks2, smartctl and the udev database (LinuxStorage.h) --------------
    const std::string udisksDump =
        "/org/freedesktop/UDisks2/Manager:\n"
        "  org.freedesktop.UDisks2.Manager:\n"
        "    Version:                    2.10.1\n"
        "/org/freedesktop/UDisks2/block_devices/sda:\n"
        "  org.freedesktop.UDisks2.Block:\n"
        "    Device:                     /dev/sda\n"
        "    Drive:                      '/org/freedesktop/UDisks2/drives/Samsung_SSD_860_EVO_500GB_S3Z2NB0K123456'\n"
        "    Symlinks:                   /dev/disk/by-id/ata-Samsung_SSD_860_EVO_500GB_S3Z2NB0K123456\n"
        "                                /dev/disk/by-path/pci-0000:00:17.0-ata-1\n"
        "    Size:                       500107862016\n"
        "/org/freedesktop/UDisks2/block_devices/sdb:\n"
        "  org.freedesktop.UDisks2.Block:\n"
        "    Device:                     /dev/sdb\n"
        "    Drive:                      '/org/freedesktop/UDisks2/drives/Kingston_DataTraveler_3_2e0_408D5C1654F8E3C0'\n"
        "/org/freedesktop/UDisks2/block_devices/nvme0n1:\n"
        "  org.freedesktop.UDisks2.Block:\n"
        "    Device:                     /dev/nvme0n1\n"
        "    Drive:                      '/org/freedesktop/UDisks2/drives/Samsung_SSD_960_PRO_2TB_S3EXNX0J900123'\n"
        "/org/freedesktop/UDisks2/drives/Samsung_SSD_860_EVO_500GB_S3Z2NB0K123456:\n"
        "  org.freedesktop.UDisks2.Drive:\n"
        "    Model:                      Samsung SSD 860 EVO 500GB\n"
        "    Serial:                     S3Z2NB0K123456\n"
        "  org.freedesktop.UDisks2.Drive.Ata:\n"
        "    SmartEnabled:               true\n"
        "    SmartFailing:               false\n"
        "    SmartNumAttributesFailing:  0\n"
        "    SmartNumBadSectors:         0\n"
        "    SmartPowerOnSeconds:        44388000\n"
        "    SmartSupported:             true\n"
        "    SmartTemperature:           306.15\n"
        "    SmartUpdated:               1795000000\n"
        "/org/freedesktop/UDisks2/drives/Kingston_DataTraveler_3_2e0_408D5C1654F8E3C0:\n"
        "  org.freedesktop.UDisks2.Drive:\n"
        "    ConnectionBus:              usb\n"
        "    Model:                      DataTraveler 3.0\n"
        "/org/freedesktop/UDisks2/drives/Samsung_SSD_960_PRO_2TB_S3EXNX0J900123:\n"
        "  org.freedesktop.UDisks2.Drive:\n"
        "    Model:                      Samsung SSD 960 PRO 2TB\n"
        "  org.freedesktop.UDisks2.NVMe.Controller:\n"
        "    SmartCriticalWarning:\n"
        "    SmartPowerOnHours:          8123\n"
        "    SmartTemperature:           310\n"
        "    SmartUpdated:               1795000100\n"
        "    State:                      live\n";
    const std::vector<LinuxStorage::UdisksObject> udisksObjects = LinuxStorage::ParseUdisksDump(udisksDump);
    const LinuxStorage::UdisksDriveSmart sataDrive = LinuxStorage::FindUdisksDriveSmart(udisksObjects, "/dev/sda");
    const LinuxStorage::UdisksDriveSmart nvmeDrive = LinuxStorage::FindUdisksDriveSmart(udisksObjects, "/dev/nvme0n1");
    {
        const LinuxStorage::UdisksDriveSmart usb = LinuxStorage::FindUdisksDriveSmart(udisksObjects, "/dev/sdb");
        const LinuxStorage::UdisksDriveSmart none = LinuxStorage::FindUdisksDriveSmart(udisksObjects, "/dev/sdz");
        bool symlinksJoined = false;
        for (const auto& o : udisksObjects) {
            if (o.path == "/org/freedesktop/UDisks2/block_devices/sda") {
                symlinksJoined = o.Get("org.freedesktop.UDisks2.Block", "Symlinks") ==
                    "/dev/disk/by-id/ata-Samsung_SSD_860_EVO_500GB_S3Z2NB0K123456 /dev/disk/by-path/pci-0000:00:17.0-ata-1" &&
                    o.Get("org.freedesktop.UDisks2.Block", "Size") == "500107862016";
            }
        }
        const bool ok = udisksObjects.size() == 7 && symlinksJoined &&
            sataDrive.driveFound && sataDrive.isAta && !sataDrive.isNvme && sataDrive.smartSupported && sataDrive.smartEnabled &&
            !sataDrive.failing && sataDrive.updated == 1795000000ull && sataDrive.powerOnSeconds == 44388000ull &&
            std::fabs(sataDrive.temperatureK - 306.15) < 0.001 && sataDrive.badSectors == 0 && sataDrive.attrsFailing == 0 &&
            sataDrive.drivePath == "/org/freedesktop/UDisks2/drives/Samsung_SSD_860_EVO_500GB_S3Z2NB0K123456" &&
            usb.driveFound && !usb.isAta && !usb.isNvme && !usb.smartSupported &&
            nvmeDrive.driveFound && nvmeDrive.isNvme && !nvmeDrive.isAta && nvmeDrive.powerOnHours == 8123 &&
            nvmeDrive.updated == 1795000100ull && std::fabs(nvmeDrive.temperatureK - 310.0) < 0.001 && nvmeDrive.criticalWarning.empty() &&
            !none.driveFound;
        tc.Record(ok, L"Stage16.Test13_LinuxStorage_UdisksDump_DrivesAndSmartProperties", L"objects: " + std::to_wstring(udisksObjects.size()));
    }
    {
        // The same three attributes as gdbus prints them, as busctl prints them, and as busctl --json prints them
        const std::string gdbusText =
            "([(byte 0x05, 'reallocated-sector-count', uint16 51, 100, 100, 10, int64 0, 3, @a{sv} {}), "
            "(0x09, 'power-on-hours', 50, 99, 99, 0, 44388000000, 2, {}), "
            "(0xc2, 'temperature-celsius-2', 34, 67, 55, 0, 306150, 4, {})],)\n";
        const std::string busctlText =
            "a(ysqiiixia{sv}) 3 5 \"reallocated-sector-count\" 51 100 100 10 0 3 0 9 \"power-on-hours\" 50 99 99 0 44388000000 2 0 "
            "194 \"temperature-celsius-2\" 34 67 55 0 306150 4 0\n";
        const std::string jsonText =
            "{\"type\":\"a(ysqiiixia{sv})\",\"data\":[[[5,\"reallocated-sector-count\",51,100,100,10,0,3,{}],"
            "[9,\"power-on-hours\",50,99,99,0,44388000000,2,{}],[194,\"temperature-celsius-2\",34,67,55,0,306150,4,{}]]]}";
        bool ok = true;
        for (const std::string* text : { &gdbusText, &busctlText, &jsonText }) {
            const std::vector<LinuxStorage::UdisksAtaAttr> a = LinuxStorage::ParseUdisksAtaAttributes(*text);
            ok = ok && a.size() == 3 &&
                 a[0].id == 5 && a[0].name == "reallocated-sector-count" && a[0].flags == 51 && a[0].value == 100 && a[0].worst == 100 &&
                 a[0].threshold == 10 && a[0].pretty == 0 && a[0].prettyUnit == 3 &&
                 a[1].id == 9 && a[1].pretty == 44388000000ll && a[1].prettyUnit == 2 && a[1].value == 99 &&
                 a[2].id == 194 && a[2].name == "temperature-celsius-2" && a[2].pretty == 306150 && a[2].prettyUnit == 4 && a[2].worst == 55;
        }
        // ... and what the disk panel makes of them
        HwPhysicalDisk pd;
        LinuxSmart::ApplyUdisksAta(pd, sataDrive, LinuxStorage::ParseUdisksAtaAttributes(gdbusText));
        ok = ok && pd.smartState == HwSmartState::Ok && pd.smartAttrs.size() == 3 && pd.healthLevel == 0 &&
             pd.powerOnHours == 12330 && pd.tempC == 33 &&
             pd.smartAttrs[0].name == L"Reallocated Sectors Count" && pd.smartAttrs[0].hasNormalized && pd.smartAttrs[0].prefail &&
             pd.smartAttrs[0].current == 100 && pd.smartAttrs[0].threshold == 10 && pd.smartAttrs[0].rawText == L"0" &&
             pd.smartAttrs[1].rawText == L"12330 h" && pd.smartAttrs[1].raw == 12330 &&
             pd.smartAttrs[2].rawText == L"33\x00B0" L"C";

        // A disk with reallocated sectors is a warning; a value at its threshold on a pre-failure attribute is a failure
        HwPhysicalDisk worn, failing;
        LinuxSmart::ApplyUdisksAta(worn, sataDrive, LinuxStorage::ParseUdisksAtaAttributes(
            "([(byte 0x05, 'reallocated-sector-count', uint16 51, 100, 100, 10, int64 8, 3, @a{sv} {})],)"));
        LinuxSmart::ApplyUdisksAta(failing, sataDrive, LinuxStorage::ParseUdisksAtaAttributes(
            "([(byte 0x01, 'raw-read-error-rate', uint16 47, 40, 40, 51, int64 0, 1, @a{sv} {}), (0xaa, 'attribute-170', 50, -1, -1, -1, 0, 0, {})],)"));
        ok = ok && worn.healthLevel == 1 && worn.smartAttrs.size() == 1 && worn.smartAttrs[0].status == 1 && worn.smartAttrs[0].rawText == L"8" &&
             failing.healthLevel == 2 && failing.smartAttrs.size() == 2 && failing.smartAttrs[0].status == 2 &&
             failing.smartAttrs[1].current == 0 && failing.smartAttrs[1].rawText == L"\x2014" && failing.smartAttrs[1].status == 0;
        tc.Record(ok, L"Stage16.Test14_LinuxStorage_AtaAttributes_GdbusBusctlJson_ToDiskPanel");
    }
    {
        const std::string gdbusText =
            "({'avail_spare': <byte 0x64>, 'spare_thresh': <byte 0x0a>, 'percent_used': <byte 0x03>, 'future_metric': <uint64 99>, "
            "'total_data_read': <uint64 21474836480000>, 'total_data_written': <uint64 10737418240000>, 'ctrl_busy_time': <uint64 1234>, "
            "'power_cycles': <uint64 456>, 'unsafe_shutdowns': <uint64 12>, 'media_errors': <uint64 0>, 'num_err_log_entries': <uint64 7>, "
            "'temp_sensors': <[uint16 310, 318]>, 'wctemp': <uint16 358>, 'cctemp': <uint16 363>, 'warning_temp_time': <uint32 0>, "
            "'critical_temp_time': <uint32 0>},)\n";
        const std::string busctlText =
            "a{sv} 15 \"avail_spare\" y 100 \"spare_thresh\" y 10 \"percent_used\" y 3 \"total_data_read\" t 21474836480000 "
            "\"total_data_written\" t 10737418240000 \"ctrl_busy_time\" t 1234 \"power_cycles\" t 456 \"unsafe_shutdowns\" t 12 "
            "\"media_errors\" t 0 \"num_err_log_entries\" t 7 \"temp_sensors\" aq 2 310 318 \"wctemp\" q 358 \"cctemp\" q 363 "
            "\"warning_temp_time\" u 0 \"critical_temp_time\" u 0\n";
        const std::string jsonText =
            "{\"type\":\"a{sv}\",\"data\":[{\"avail_spare\":{\"type\":\"y\",\"data\":100},\"spare_thresh\":{\"type\":\"y\",\"data\":10},"
            "\"percent_used\":{\"type\":\"y\",\"data\":3},\"total_data_read\":{\"type\":\"t\",\"data\":21474836480000},"
            "\"total_data_written\":{\"type\":\"t\",\"data\":10737418240000},\"ctrl_busy_time\":{\"type\":\"t\",\"data\":1234},"
            "\"power_cycles\":{\"type\":\"t\",\"data\":456},\"unsafe_shutdowns\":{\"type\":\"t\",\"data\":12},"
            "\"media_errors\":{\"type\":\"t\",\"data\":0},\"num_err_log_entries\":{\"type\":\"t\",\"data\":7},"
            "\"temp_sensors\":{\"type\":\"aq\",\"data\":[310,318]},\"wctemp\":{\"type\":\"q\",\"data\":358},\"cctemp\":{\"type\":\"q\",\"data\":363},"
            "\"warning_temp_time\":{\"type\":\"u\",\"data\":0},\"critical_temp_time\":{\"type\":\"u\",\"data\":0}}]}";
        bool ok = true;
        for (const std::string* text : { &gdbusText, &busctlText, &jsonText }) {
            const LinuxStorage::NvmeHealth h = LinuxStorage::NvmeHealthFromUdisks(nvmeDrive, LinuxStorage::ParseUdisksNvmeAttributes(*text));
            ok = ok && h.availSpare == 100 && h.spareThresh == 10 && h.percentUsed == 3 && h.bytesRead == 21474836480000ll &&
                 h.bytesWritten == 10737418240000ll && h.ctrlBusyMinutes == 1234 && h.powerCycles == 456 && h.unsafeShutdowns == 12 &&
                 h.mediaErrors == 0 && h.errLogEntries == 7 && h.warnTempMinutes == 0 && h.critTempMinutes == 0 &&
                 h.powerOnHours == 8123 && h.temperatureC == 37 && h.sensorsC.size() == 2 && h.sensorsC[0] == 37 && h.sensorsC[1] == 45 &&
                 h.criticalWarning == -1 && h.criticalWarningText.empty();
        }
        HwPhysicalDisk pd;
        LinuxSmart::ApplyNvmeHealth(pd, LinuxStorage::NvmeHealthFromUdisks(nvmeDrive, LinuxStorage::ParseUdisksNvmeAttributes(gdbusText)));
        ok = ok && pd.smartState == HwSmartState::Ok && pd.healthLevel == 0 && pd.lifeRemainingPct == 97 && pd.powerOnHours == 8123 &&
             pd.powerCycles == 456 && pd.bytesWritten == 10737418240000ll && pd.bytesRead == 21474836480000ll && pd.tempC == 37 &&
             pd.smartAttrs.size() == 17 && pd.smartAttrs[0].name == L"Critical Warning" && pd.smartAttrs[0].status == 0 &&
             !pd.smartAttrs[0].hasNormalized;

        // A controller that warns, and a worn-out drive
        LinuxStorage::UdisksDriveSmart warning = nvmeDrive;
        warning.criticalWarning = "spare temperature";
        LinuxStorage::NvmeHealth worn = LinuxStorage::NvmeHealthFromUdisks(warning, LinuxStorage::ParseUdisksNvmeAttributes(gdbusText));
        worn.percentUsed = 104;
        HwPhysicalDisk bad;
        LinuxSmart::ApplyNvmeHealth(bad, worn);
        ok = ok && bad.healthLevel == 2 && bad.lifeRemainingPct == 0 && bad.smartAttrs[0].status == 2 && bad.smartAttrs[0].rawText == L"spare temperature";
        tc.Record(ok, L"Stage16.Test15_LinuxStorage_NvmeHealth_GdbusBusctlJson_ToDiskPanel", L"rows: " + std::to_wstring(pd.smartAttrs.size()));
    }
    {
        const std::string ataJson =
            "{\"json_format_version\":[1,0],\"smartctl\":{\"version\":[7,3],\"exit_status\":0},"
            "\"device\":{\"name\":\"/dev/sda\",\"type\":\"sat\",\"protocol\":\"ATA\"},\"smart_status\":{\"passed\":true},"
            "\"ata_smart_attributes\":{\"revision\":1,\"table\":["
            "{\"id\":5,\"name\":\"Reallocated_Sector_Ct\",\"value\":100,\"worst\":100,\"thresh\":10,\"when_failed\":\"\","
            "\"flags\":{\"value\":51,\"string\":\"PO--CK \",\"prefailure\":true},\"raw\":{\"value\":0,\"string\":\"0\"}},"
            "{\"id\":9,\"name\":\"Power_On_Hours\",\"value\":97,\"worst\":97,\"thresh\":0,\"when_failed\":\"\","
            "\"flags\":{\"value\":50,\"prefailure\":false},\"raw\":{\"value\":12330,\"string\":\"12330\"}},"
            "{\"id\":194,\"name\":\"Temperature_Celsius\",\"value\":67,\"worst\":55,\"thresh\":0,\"when_failed\":\"\","
            "\"flags\":{\"value\":34,\"prefailure\":false},\"raw\":{\"value\":184684970017,\"string\":\"33 (Min/Max 21/43)\"}},"
            "{\"id\":225,\"name\":\"Host_Writes_32MiB\",\"value\":100,\"worst\":100,\"thresh\":10,\"when_failed\":\"\","
            "\"flags\":{\"value\":51,\"prefailure\":true},\"raw\":{\"value\":0,\"string\":\"0\"}},"
            "{\"id\":241,\"name\":\"Total_LBAs_Written\",\"value\":99,\"worst\":99,\"thresh\":0,\"when_failed\":\"\","
            "\"flags\":{\"value\":50,\"prefailure\":false},\"raw\":{\"value\":20971520000,\"string\":\"20971520000\"}}]},"
            "\"power_on_time\":{\"hours\":12330},\"power_cycle_count\":842,\"temperature\":{\"current\":33}}";
        const std::string nvmeJson =
            "{\"smartctl\":{\"exit_status\":0},\"smart_status\":{\"passed\":true},\"nvme_smart_health_information_log\":{"
            "\"critical_warning\":0,\"temperature\":37,\"available_spare\":100,\"available_spare_threshold\":10,\"percentage_used\":3,"
            "\"data_units_read\":41943040,\"data_units_written\":20971520,\"host_reads\":1000,\"host_writes\":2000,"
            "\"controller_busy_time\":1234,\"power_cycles\":456,\"power_on_hours\":8123,\"unsafe_shutdowns\":12,\"media_errors\":0,"
            "\"num_err_log_entries\":7,\"warning_temp_time\":0,\"critical_comp_time\":0,\"temperature_sensors\":[37,45]},"
            "\"temperature\":{\"current\":37},\"power_cycle_count\":456,\"power_on_time\":{\"hours\":8123}}";
        const std::string deniedJson =
            "{\"json_format_version\":[1,0],\"smartctl\":{\"version\":[7,3],\"messages\":[{\"string\":"
            "\"Smartctl open device: /dev/sda failed: Permission denied\",\"severity\":\"error\"}],\"exit_status\":2}}";

        const LinuxStorage::SmartctlReport ata = LinuxStorage::ParseSmartctlJson(ataJson);
        HwPhysicalDisk pdAta;
        LinuxSmart::ApplySmartctl(pdAta, ata);
        bool ok = ata.parsed && ata.hasData && !ata.hasNvme && !ata.permissionDenied && ata.hasPassed && ata.passed && ata.ata.size() == 5 &&
            ata.ata[0].prefail && !ata.ata[1].prefail && ata.ata[2].raw == 184684970017ull &&
            pdAta.smartState == HwSmartState::Ok && pdAta.healthLevel == 0 && pdAta.smartAttrs.size() == 5 &&
            pdAta.powerOnHours == 12330 && pdAta.powerCycles == 842 && pdAta.tempC == 33 && pdAta.bytesWritten == 10737418240000ll &&
            pdAta.smartAttrs[1].rawText == L"12330 h" && pdAta.smartAttrs[2].rawText == L"33\x00B0" L"C" &&
            pdAta.smartAttrs[3].name == L"Host Writes 32MiB";      // a number the built-in table lacks: smartctl's own name

        const LinuxStorage::SmartctlReport nv = LinuxStorage::ParseSmartctlJson(nvmeJson);
        HwPhysicalDisk pdNv;
        LinuxSmart::ApplySmartctl(pdNv, nv);
        ok = ok && nv.parsed && nv.hasData && nv.hasNvme && nv.nvme.criticalWarning == 0 && nv.nvme.bytesRead == 21474836480000ll &&
             nv.nvme.bytesWritten == 10737418240000ll && nv.nvme.hostWrites == 2000 && nv.nvme.sensorsC.size() == 2 &&
             pdNv.smartState == HwSmartState::Ok && pdNv.healthLevel == 0 && pdNv.lifeRemainingPct == 97 && pdNv.powerOnHours == 8123 &&
             pdNv.powerCycles == 456 && pdNv.tempC == 37 && pdNv.smartAttrs.size() == 19 && pdNv.smartAttrs[0].rawText == L"0x00  (OK)";

        const LinuxStorage::SmartctlReport denied = LinuxStorage::ParseSmartctlJson(deniedJson);
        const LinuxStorage::SmartctlReport garbage = LinuxStorage::ParseSmartctlJson("smartctl: command not found");
        ok = ok && denied.parsed && !denied.hasData && denied.permissionDenied && !denied.message.empty() &&
             !garbage.parsed && !garbage.hasData && !LinuxStorage::ParseSmartctlJson("").parsed;
        tc.Record(ok, L"Stage16.Test16_LinuxStorage_SmartctlJson_AtaNvmeDenied");
    }
    {
        // A FAT partition of a USB stick as the udev database describes it: listed when it is not mounted
        const std::string udevText =
            "S:disk/by-id/usb-Kingston_DataTraveler_3.0-0:0-part1\n"
            "W:12\n"
            "I:1234567\n"
            "E:ID_BUS=usb\n"
            "E:ID_MODEL=DataTraveler_3.0\n"
            "E:ID_FS_TYPE=vfat\n"
            "E:ID_FS_USAGE=filesystem\n"
            "E:ID_FS_LABEL=MOJE_DANE\n"
            "E:ID_FS_LABEL_ENC=MOJE\\x20DANE\n"
            "E:ID_PART_ENTRY_TYPE=0xc\n"
            "G:systemd\n";
        LinuxStorage::BlockVolumeFacts stick;
        stick.name = "sdb1";
        stick.sizeBytes = 16000000000ull;
        stick.diskOnUsb = true;
        stick.udevKnown = true;
        stick.udev = LinuxStorage::ParseUdevDb(udevText);
        auto with = [&](const char* key, const char* value) { LinuxStorage::BlockVolumeFacts v = stick; v.udev[key] = value; return v; };
        LinuxStorage::BlockVolumeFacts mounted = stick, fixedDisk = stick, noCard = stick, unknown = stick, sdCard = stick, removable = stick;
        mounted.mounted = true;
        fixedDisk.diskOnUsb = false;
        noCard.sizeBytes = 0;
        unknown.udevKnown = false;
        unknown.udev.clear();
        sdCard.diskOnUsb = false;
        sdCard.diskIsSdCard = true;
        removable.diskOnUsb = false;
        removable.diskRemovable = true;
        const bool ok = stick.udev.size() == 7 && stick.Udev("ID_BUS") == "usb" && stick.Udev("ID_FS_LABEL_ENC") == "MOJE\\x20DANE" &&
            LinuxStorage::VolumeLabelOf(stick) == "MOJE DANE" && LinuxStorage::VolumeLabelOf(unknown).empty() &&
            LinuxStorage::IsMountableUnmountedVolume(stick) && LinuxStorage::IsMountableUnmountedVolume(sdCard) &&
            LinuxStorage::IsMountableUnmountedVolume(removable) &&
            !LinuxStorage::IsMountableUnmountedVolume(mounted) && !LinuxStorage::IsMountableUnmountedVolume(fixedDisk) &&
            !LinuxStorage::IsMountableUnmountedVolume(noCard) && !LinuxStorage::IsMountableUnmountedVolume(unknown) &&
            !LinuxStorage::IsMountableUnmountedVolume(with("ID_FS_USAGE", "crypto")) &&
            !LinuxStorage::IsMountableUnmountedVolume(with("ID_FS_USAGE", "other")) &&
            !LinuxStorage::IsMountableUnmountedVolume(with("ID_FS_TYPE", "swap")) &&
            !LinuxStorage::IsMountableUnmountedVolume(with("UDISKS_IGNORE", "1")) &&
            !LinuxStorage::IsMountableUnmountedVolume(with("ID_PART_ENTRY_TYPE", "c12a7328-f81f-11d2-ba4b-00a0c93ec93b")) &&
            LinuxStorage::ParseMountedAt("Mounted /dev/sdb1 at /run/media/janusz/MOJE DANE\n") == "/run/media/janusz/MOJE DANE" &&
            LinuxStorage::ParseMountedAt("Mounted /dev/sdb1 at /media/janusz/KINGSTON.\n") == "/media/janusz/KINGSTON" &&
            LinuxStorage::ParseMountedAt("Error mounting /dev/sdb1: GDBus.Error:org.freedesktop.UDisks2.Error.NotAuthorized: Not authorized").empty() &&
            IsUnmountedVolumePath(L"MOUNT_VOLUME:/dev/sdb1") && UnmountedVolumeDevice(L"MOUNT_VOLUME:/dev/sdb1") == L"/dev/sdb1" &&
            IsVirtualFolder(L"MOUNT_VOLUME:/dev/sdb1") && !IsUnmountedVolumePath(L"/dev/sdb1") && UnmountedVolumeDevice(L"/dev/sdb1").empty();
        tc.Record(ok, L"Stage16.Test17_LinuxStorage_UnmountedVolumes_UdevFacts", L"udev keys: " + std::to_wstring(stick.udev.size()));
    }
    {
        // swprintf_s with text outside ASCII. On Linux swprintf_s is this program's own (PlatformCompat.h on top of
        // WidePrintf.h): the C library of the static build (musl, no locale set) fails on such text, which left
        // every formatted "33°C", Polish message and non-English file name empty there - and made Test14 and
        // Test16 above fail on Linux only. On Windows the same calls go to Microsoft's swprintf_s, so the two agree.
        wchar_t b[128] = {};
        auto made = [&b](int n, const wchar_t* want) { return n == static_cast<int>(std::wcslen(want)) && std::wcscmp(b, want) == 0; };
        bool ok = made(swprintf_s(b, L"%d\x00B0" L"C", 33), L"33\x00B0" L"C");
        ok = ok && made(swprintf_s(b, L"OK: usuni\x0119to trwale %llu el. (%s) w %.2f s", 12ull, L"za\x017C\x00F3\x0142\x0107.txt", 1.5),
                        L"OK: usuni\x0119to trwale 12 el. (za\x017C\x00F3\x0142\x0107.txt) w 1.50 s");
        ok = ok && made(swprintf_s(b, L"\xD83D\xDDBC %s \x2022 %u \xD7 %u px", L"obraz", 640u, 480u), L"\xD83D\xDDBC obraz \x2022 640 \xD7 480 px");
        ok = ok && made(swprintf_s(b, L"%5s|%-5s|%.2s|%c|%S|%C", L"\x0142\x00F3", L"\x0142\x00F3", L"\x017C\x00F3\x0142w", L'\x0119', "abc", 'x'),
                        L"   \x0142\x00F3|\x0142\x00F3   |\x017C\x00F3|\x0119|abc|x");
        ok = ok && made(swprintf_s(b, L"%I64d %05d %#x %*d|%-*d|%.1f%%", -5000000000ll, 42, 255u, 4, 7, 4, 7, 99.5),
                        L"-5000000000 00042 0xff    7|7   |99.5%");

        // A narrow argument is widened byte by byte: Microsoft's library does that as long as no locale is set, and
        // the formatter does the same, so that a reader prints the same text on both systems
        ok = ok && made(swprintf_s(b, L"%S|%4hs|%C", "a\xB0", "\xFFz", '\xE9'), L"a\x00B0|  \x00FFz|\x00E9");

        // The formatter itself, in the C dialect it works in (%ls wide, %s narrow); a result that does not fit is
        // refused as a whole
        using Explorer2::Compat::FormatWideC;
        ok = ok && made(FormatWideC(b, 128, L"%s|%4s|%ls|%lc", "a\xB0", "\xFFz", L"\x2022", L'\x0119'), L"a\x00B0|  \x00FFz|\x2022|\x0119");
        wchar_t tiny[5] = L"####";
        ok = ok && FormatWideC(tiny, 5, L"%ls", L"\x017C\x00F3\x0142w") == 4 && std::wcscmp(tiny, L"\x017C\x00F3\x0142w") == 0 &&
             FormatWideC(tiny, 5, L"%ls", L"za\x017C\x00F3\x0142\x0107") == -1 && tiny[0] == L'\0' &&
             FormatWideC(tiny, 5, L"%999999999d", 1) == -1 && tiny[0] == L'\0';
        tc.Record(ok, L"Stage16.Test18_WidePrintf_TextOutsideAsciiIsKept");
    }
    {
        // "Ustawienia" tab. What a double-click opens where: pictures, video and audio go to the built-in viewer
        // unless the user asked for the system's programs; nothing else ever went there.
        FileEntry pic, film, song, doc, dir;
        pic.isImage = true;
        film.isVideo = true;
        song.isAudio = true;
        dir.isDirectory = true;
        dir.isImage = true;         // a folder named like a picture is still a folder
        bool ok = OpensInBuiltInViewer(pic, false, false) && OpensInBuiltInViewer(film, false, false) && OpensInBuiltInViewer(song, false, false) &&
                  !OpensInBuiltInViewer(doc, false, false) && !OpensInBuiltInViewer(dir, false, false) &&
                  !OpensInBuiltInViewer(pic, true, false) && OpensInBuiltInViewer(film, true, false) && OpensInBuiltInViewer(song, true, false) &&
                  OpensInBuiltInViewer(pic, false, true) && !OpensInBuiltInViewer(film, false, true) && !OpensInBuiltInViewer(song, false, true) &&
                  !OpensInBuiltInViewer(pic, true, true) && !OpensInBuiltInViewer(film, true, true) && !OpensInBuiltInViewer(doc, true, true);

        // Tabs of the ribbon: a hidden tab is left out of the strip unless it is in use or busy; File, Home and
        // Settings cannot be hidden, whatever the settings file says
        const int fileTab = static_cast<int>(RibbonTab::File), homeTab = static_cast<int>(RibbonTab::Home);
        const int settingsTab = static_cast<int>(RibbonTab::Settings), lanTab = static_cast<int>(RibbonTab::Lan);
        const int xferTab = static_cast<int>(RibbonTab::Transfers), logTab = static_cast<int>(RibbonTab::Log);
        const unsigned hidden = (1u << lanTab) | (1u << xferTab) | (1u << fileTab) | (1u << settingsTab);
        ok = ok && kRibbonTabsAlwaysShown == ((1u << fileTab) | (1u << homeTab) | (1u << settingsTab)) &&
             RibbonTabShown(0, kRibbonTabsAlwaysShown, lanTab, homeTab) &&
             !RibbonTabShown(hidden, kRibbonTabsAlwaysShown, lanTab, homeTab) &&
             RibbonTabShown(hidden, kRibbonTabsAlwaysShown, lanTab, lanTab) &&               // the tab in use
             !RibbonTabShown(hidden, kRibbonTabsAlwaysShown, xferTab, homeTab) &&
             RibbonTabShown(hidden, kRibbonTabsAlwaysShown, xferTab, homeTab, true) &&       // a copy is running
             RibbonTabShown(hidden, kRibbonTabsAlwaysShown, logTab, homeTab) &&
             RibbonTabShown(hidden, kRibbonTabsAlwaysShown, fileTab, homeTab) &&
             RibbonTabShown(hidden, kRibbonTabsAlwaysShown, settingsTab, homeTab) &&
             RibbonTabShown(~0u, kRibbonTabsAlwaysShown, homeTab, lanTab) && RibbonTabShown(~0u, 0, 40, 0);

        // The language of a first start follows the system's
        ok = ok && IsPolishLocaleName("pl") && IsPolishLocaleName("pl_PL") && IsPolishLocaleName("pl_PL.UTF-8") && IsPolishLocaleName("pl-PL") &&
             IsPolishLocaleName("PL_pl@euro") && !IsPolishLocaleName("plt_MG") && !IsPolishLocaleName("en_US.UTF-8") && !IsPolishLocaleName("C") &&
             !IsPolishLocaleName("p") && !IsPolishLocaleName("") && !IsPolishLocaleName(nullptr);
        tc.Record(ok, L"Stage16.Test19_Settings_OpenInOwnProgram_HiddenTabs_FirstLanguage");
    }
    {
        // The eight turns of a picture (ImageOrientation.h): a 3 x 2 picture whose pixels are numbered 1 to 6, row
        // by row, shows where each one lands
        using namespace ImageTurn;
        auto numbered = [](uint32_t w, uint32_t h) {
            std::vector<uint8_t> px(static_cast<size_t>(w) * h * 4);
            for (uint32_t i = 0; i < w * h; ++i) px[static_cast<size_t>(i) * 4] = static_cast<uint8_t>(i + 1);
            return px;
        };
        auto digits = [](const std::vector<uint8_t>& px) {
            std::string s;
            for (size_t i = 0; i < px.size(); i += 4) s.push_back(static_cast<char>('0' + px[i]));
            return s;
        };
        auto turned = [&](int code) {
            uint32_t w = 3, h = 2;
            std::vector<uint8_t> px = numbered(3, 2);
            TurnPixels(code, w, h, px);
            return digits(px) + ((w == 3 && h == 2) ? "w" : (w == 2 && h == 3) ? "h" : "?");
        };
        bool ok = turned(kNone) == "123456w" && turned(kFlipHorizontal) == "321654w" && turned(kRotate180) == "654321w" &&
                  turned(kFlipVertical) == "456123w" && turned(kTranspose) == "142536h" && turned(kRotateRight) == "415263h" &&
                  turned(kTransverse) == "635241h" && turned(kRotateLeft) == "362514h";
        // One turn after another is the turn Compose names, for all 64 pairs
        int pairsRight = 0;
        for (int a = 1; a <= 8; ++a) {
            for (int b = 1; b <= 8; ++b) {
                uint32_t w = 3, h = 2;
                std::vector<uint8_t> px = numbered(3, 2);
                TurnPixels(a, w, h, px);
                TurnPixels(b, w, h, px);
                if (digits(px) + ((w == 3) ? "w" : "h") == turned(Compose(a, b))) ++pairsRight;
            }
        }
        ok = ok && pairsRight == 64 && Compose(kRotateRight, kRotateLeft) == kNone && Compose(kRotateRight, kRotateRight) == kRotate180 &&
             Compose(kRotateRight, kRotate180) == kRotateLeft && Compose(kFlipHorizontal, kRotateRight) == kTransverse &&
             Compose(kRotateRight, kFlipHorizontal) == kTranspose && Compose(0, 99) == kNone &&
             SwapsSides(kRotateRight) && SwapsSides(kTranspose) && !SwapsSides(kRotate180) && !SwapsSides(kFlipVertical);

        // Cutting a part out
        uint32_t cw = 3, ch = 2;
        std::vector<uint8_t> cut = numbered(3, 2);
        ok = ok && CropPixels(cw, ch, cut, 1, 0, 2, 2) && cw == 2 && ch == 2 && digits(cut) == "2356" &&
             !CropPixels(cw, ch, cut, 1, 1, 2, 1) && !CropPixels(cw, ch, cut, 0, 0, 0, 1) && !CropPixels(cw, ch, cut, 2, 0, 1, 1) &&
             cw == 2 && ch == 2 && digits(cut) == "2356" && CropPixels(cw, ch, cut, 0, 0, 2, 2) && digits(cut) == "2356";

        // The crop frame of the viewer (ViewerCrop.h): what a press takes hold of, and what a drag makes of the frame
        const CropRectF drawn{ 100.0f, 100.0f, 300.0f, 200.0f };
        ok = ok && HitCropGrip(100, 100, drawn, 9) == kCropGripTopLeft && HitCropGrip(200, 104, drawn, 9) == kCropGripTop &&
             HitCropGrip(296, 100, drawn, 9) == kCropGripTopRight && HitCropGrip(300, 150, drawn, 9) == kCropGripRight &&
             HitCropGrip(300, 200, drawn, 9) == kCropGripBottomRight && HitCropGrip(200, 200, drawn, 9) == kCropGripBottom &&
             HitCropGrip(100, 200, drawn, 9) == kCropGripBottomLeft && HitCropGrip(100, 150, drawn, 9) == kCropGripLeft &&
             HitCropGrip(200, 150, drawn, 9) == kCropGripMove && HitCropGrip(50, 50, drawn, 9) == kCropGripNew &&
             HitCropGrip(200, 80, drawn, 9) == kCropGripNew;
        const CropRectF frame{ 100.0f, 100.0f, 900.0f, 700.0f };       // in a picture 1000 x 800
        auto dragged = [&](int grip, float fromX, float fromY, float toX, float toY) {
            const CropRectF r = DragCropRect(grip, frame, fromX, fromY, toX, toY, 1000.0f, 800.0f, 50.0f);
            wchar_t b[96] = {};
            swprintf_s(b, L"%.0f,%.0f,%.0f,%.0f", r.left, r.top, r.right, r.bottom);
            return std::wstring(b);
        };
        ok = ok && dragged(kCropGripBottomRight, 900, 700, 1400, 1200) == L"100,100,1000,800" &&     // stops at the picture's edge
             dragged(kCropGripTopLeft, 100, 100, 2100, 2100) == L"850,650,900,700" &&                  // and at the least size
             dragged(kCropGripTop, 500, 100, 500, 200) == L"100,200,900,700" &&
             dragged(kCropGripLeft, 100, 400, 60, 999) == L"60,100,900,700" &&
             dragged(kCropGripMove, 500, 400, 0, -100) == L"0,0,800,600" &&
             dragged(kCropGripMove, 500, 400, 1000, 900) == L"200,200,1000,800" &&
             dragged(kCropGripNew, 300, 300, 100, 500) == L"100,300,300,500" &&
             dragged(kCropGripNew, 995, 795, 996, 796) == L"950,750,1000,800";
        uint32_t rx = 0, ry = 0, rw = 0, rh = 0;
        RoundCropRect(CropRectF{ 100.4f, 99.6f, 899.7f, 700.2f }, 1000, 800, rx, ry, rw, rh);
        ok = ok && rx == 100 && ry == 100 && rw == 800 && rh == 600;
        RoundCropRect(CropRectF{ 5.0f, 5.0f, 5.0f, 5.0f }, 1000, 800, rx, ry, rw, rh);
        ok = ok && rx == 5 && ry == 5 && rw == 1 && rh == 1;
        RoundCropRect(CropRectF{ 5000.0f, 5000.0f, -50.0f, -50.0f }, 1000, 800, rx, ry, rw, rh);
        ok = ok && rx == 0 && ry == 0 && rw == 1000 && rh == 800;
        tc.Record(ok, L"Stage16.Test20_ImageTurns_Crop_And_TheViewersCropFrame", L"pairs composed right: " + std::to_wstring(pairsRight) + L" of 64");
    }
    {
        // Turning and cropping saved into the file (ShellMenuEmulator::TransformImageFile): a picture written by
        // hand as a 24-bit BMP, 6 x 4, in which pixel (x, y) is blue 20 + 30x, green 20 + 40y, red 200
        const std::wstring dir = GetScratchTestDir() + L"\\Stage16_Images";
        CreateDirectoryW(dir.c_str(), nullptr);
        const uint32_t W = 6, H = 4;
        const std::wstring src = dir + L"\\picture.bmp";
        {
            const uint32_t rowBytes = (W * 3 + 3) & ~3u;
            std::vector<uint8_t> bmp(54 + static_cast<size_t>(rowBytes) * H, 0);
            auto put32 = [&](size_t at, uint32_t v) { for (int i = 0; i < 4; ++i) bmp[at + i] = static_cast<uint8_t>(v >> (8 * i)); };
            bmp[0] = 'B'; bmp[1] = 'M';
            put32(2, static_cast<uint32_t>(bmp.size()));
            put32(10, 54);
            put32(14, 40);
            put32(18, W);
            put32(22, H);                   // positive: the rows are stored from the bottom
            bmp[26] = 1; bmp[28] = 24;
            put32(34, rowBytes * H);
            for (uint32_t y = 0; y < H; ++y) {
                uint8_t* row = &bmp[54 + static_cast<size_t>(H - 1 - y) * rowBytes];
                for (uint32_t x = 0; x < W; ++x) {
                    row[x * 3 + 0] = static_cast<uint8_t>(20 + 30 * x);
                    row[x * 3 + 1] = static_cast<uint8_t>(20 + 40 * y);
                    row[x * 3 + 2] = 200;
                }
            }
            PathUtils::WriteFileBytes(src, bmp.data(), bmp.size());
        }
        Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
        // A file's pixels as they are stored (not made upright), and what it says about its orientation
        struct Decoded { uint32_t w = 0, h = 0; std::vector<uint8_t> bgra; int orientation = 0; };
        auto decode = [&](const std::wstring& path, Decoded& out) {
            out = {};
            Microsoft::WRL::ComPtr<IWICBitmapDecoder> dec;
            Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
            Microsoft::WRL::ComPtr<IWICFormatConverter> conv;
            UINT w = 0, h = 0;
            if (!wic || FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) || !dec ||
                FAILED(dec->GetFrame(0, &frame)) || !frame || FAILED(wic->CreateFormatConverter(&conv)) || !conv ||
                FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)) ||
                FAILED(conv->GetSize(&w, &h)) || w == 0 || h == 0) {
                return false;
            }
            out.bgra.resize(static_cast<size_t>(w) * h * 4);
            if (FAILED(conv->CopyPixels(nullptr, w * 4, static_cast<UINT>(out.bgra.size()), out.bgra.data()))) return false;
            out.w = w;
            out.h = h;
            out.orientation = ShellMenuEmulator::ReadExifOrientation(frame.Get());
            return true;
        };
        auto isPixel = [](const Decoded& d, uint32_t x, uint32_t y, int blue, int green, int red, int tolerance) {
            if (x >= d.w || y >= d.h) return false;
            const uint8_t* p = &d.bgra[(static_cast<size_t>(y) * d.w + x) * 4];
            return std::abs(p[0] - blue) <= tolerance && std::abs(p[1] - green) <= tolerance && std::abs(p[2] - red) <= tolerance;
        };

        // A crop into a copy: the rectangle (2, 1) 3 x 2 holds the source's pixels (2..4, 1..2)
        ImageTransformParams crop;
        crop.kind = ImageTransformKind::Crop;
        crop.cropX = 2; crop.cropY = 1; crop.cropW = 3; crop.cropH = 2;
        crop.suffix = L"_crop";
        ImageTransformResult res;
        Decoded got;
        auto samePath = [](const std::wstring& a, const std::wstring& b) { return PathUtils::NormalizePathKey(a) == PathUtils::NormalizePathKey(b); };
        bool ok = ShellMenuEmulator::TransformImageFile(src, crop, res) && res.ok && res.origW == 6 && res.origH == 4 &&
                  res.newW == 3 && res.newH == 2 && samePath(res.outPath, dir + L"\\picture_crop.bmp") &&
                  decode(res.outPath, got) && got.w == 3 && got.h == 2 &&
                  isPixel(got, 0, 0, 80, 60, 200, 0) && isPixel(got, 2, 1, 140, 100, 200, 0);
        // A rectangle that reaches past the picture is cut at its edge; an empty one is refused
        ImageTransformParams wide = crop;
        wide.cropX = 4; wide.cropY = 3; wide.cropW = 50; wide.cropH = 50;
        wide.overwriteOriginal = true;
        const std::wstring corner = dir + L"\\corner.bmp";
        CopyFileW(src.c_str(), corner.c_str(), FALSE);
        ImageTransformParams none = crop;
        none.cropW = 0;
        ok = ok && ShellMenuEmulator::TransformImageFile(corner, wide, res) && res.newW == 2 && res.newH == 1 && samePath(res.outPath, corner) &&
             decode(corner, got) && got.w == 2 && got.h == 1 && isPixel(got, 0, 0, 140, 140, 200, 0) &&
             !ShellMenuEmulator::TransformImageFile(src, none, res) && !res.ok;

        // A quarter turn to the right, saved into the file itself: the left column becomes the top row
        ok = ok && ShellMenuEmulator::RotateImageFile(src, true) && decode(src, got) && got.w == 4 && got.h == 6 &&
             isPixel(got, 0, 0, 20, 140, 200, 0) && isPixel(got, 3, 0, 20, 20, 200, 0) && isPixel(got, 0, 5, 170, 140, 200, 0) &&
             ShellMenuEmulator::RotateImageFile(src, false) && decode(src, got) && got.w == 6 && got.h == 4 &&
             isPixel(got, 0, 0, 20, 20, 200, 0) && isPixel(got, 5, 3, 170, 140, 200, 0);

        // The quality a JPEG was saved at, read from its brightness table (the standard table times a factor): a
        // photo that has to be compressed again is written at about that quality
        auto jpegWithTable = [](uint8_t value, bool twoByteValues) {
            std::vector<uint8_t> b = { 0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x04, 0x00, 0x00, 0xFF, 0xDB };
            const size_t length = 2 + 1 + (twoByteValues ? 128 : 64);
            b.push_back(static_cast<uint8_t>(length >> 8));
            b.push_back(static_cast<uint8_t>(length));
            b.push_back(twoByteValues ? 0x10 : 0x00);
            for (int k = 0; k < 64; ++k) {
                if (twoByteValues) b.push_back(0);
                b.push_back(value);
            }
            b.push_back(0xFF);
            b.push_back(0xDA);
            return b;
        };
        auto qualityOf = [](const std::vector<uint8_t>& b) { return ShellMenuEmulator::EstimateJpegQuality(b.data(), b.size()); };
        std::vector<uint8_t> cutShort = jpegWithTable(16, false);
        cutShort.resize(40);
        ok = ok && qualityOf(jpegWithTable(16, false)) == 86 && qualityOf(jpegWithTable(16, true)) == 86 &&
             qualityOf(jpegWithTable(1, false)) == 99 && qualityOf(jpegWithTable(58, false)) == 50 && qualityOf(jpegWithTable(255, false)) == 11 &&
             qualityOf(cutShort) == 0 && qualityOf({ 0xFF, 0xD8, 0xFF, 0xDA, 0x00, 0x02 }) == 0 && qualityOf({ 'B', 'M', 0, 0, 0, 0 }) == 0 &&
             ShellMenuEmulator::EstimateJpegQuality(nullptr, 0) == 0;

        std::wstring photoNote = L"-";
#ifdef _WIN32
        // A photo as a phone stores it: turned (EXIF orientation 6: it is shown a quarter turn to the right), with
        // a date and a small preview picture inside. 96 x 64 stored, so 64 x 96 as shown; a white block in the
        // stored top left corner and a black bar in the stored bottom right one tell which way round it is.
        auto writePhoto = [&](const std::wstring& path, uint32_t w, uint32_t h, int orientation) {
            std::vector<uint8_t> bgr(static_cast<size_t>(w) * h * 3);
            for (uint32_t y = 0; y < h; ++y) {
                for (uint32_t x = 0; x < w; ++x) {
                    uint8_t* p = &bgr[(static_cast<size_t>(y) * w + x) * 3];
                    p[0] = static_cast<uint8_t>(60 + x * 120 / w);
                    p[1] = static_cast<uint8_t>(60 + y * 120 / h);
                    p[2] = 120;
                    if (x < 16 && y < 16) p[0] = p[1] = p[2] = 255;
                    if (x >= w - 16 && y >= h - 16) p[0] = p[1] = p[2] = 0;
                }
            }
            Microsoft::WRL::ComPtr<IWICStream> stream;
            Microsoft::WRL::ComPtr<IWICBitmapEncoder> enc;
            Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
            Microsoft::WRL::ComPtr<IPropertyBag2> bag;
            WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
            if (!wic || FAILED(wic->CreateStream(&stream)) || FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) ||
                FAILED(wic->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &enc)) || FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
                FAILED(enc->CreateNewFrame(&frame, &bag)) || FAILED(frame->Initialize(bag.Get())) || FAILED(frame->SetSize(w, h)) ||
                FAILED(frame->SetPixelFormat(&format))) {
                return false;
            }
            Microsoft::WRL::ComPtr<IWICMetadataQueryWriter> query;
            if (FAILED(frame->GetMetadataQueryWriter(&query)) || !query) return false;
            PROPVARIANT value;
            PropVariantInit(&value);
            value.vt = VT_UI2;
            value.uiVal = static_cast<USHORT>(orientation);
            if (FAILED(query->SetMetadataByName(L"/app1/ifd/{ushort=274}", &value))) return false;
            PropVariantInit(&value);
            value.vt = VT_LPSTR;
            value.pszVal = const_cast<char*>("2026:11:19 15:55:30");
            if (FAILED(query->SetMetadataByName(L"/app1/ifd/{ushort=306}", &value))) return false;
            Microsoft::WRL::ComPtr<IWICBitmap> whole;
            Microsoft::WRL::ComPtr<IWICBitmapScaler> small_;
            if (SUCCEEDED(wic->CreateBitmapFromMemory(w, h, GUID_WICPixelFormat24bppBGR, w * 3, static_cast<UINT>(bgr.size()), bgr.data(), &whole)) &&
                SUCCEEDED(wic->CreateBitmapScaler(&small_)) && SUCCEEDED(small_->Initialize(whole.Get(), 32, 32 * h / w, WICBitmapInterpolationModeFant))) {
                frame->SetThumbnail(small_.Get());
            }
            return SUCCEEDED(frame->WritePixels(h, w * 3, static_cast<UINT>(bgr.size()), bgr.data())) &&
                   SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit());
        };
        // What a saved photo still says about itself
        auto photoFacts = [&](const std::wstring& path, std::string& date, bool& preview) {
            date.clear();
            preview = false;
            Microsoft::WRL::ComPtr<IWICBitmapDecoder> dec;
            Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
            Microsoft::WRL::ComPtr<IWICMetadataQueryReader> query;
            if (!wic || FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) || !dec ||
                FAILED(dec->GetFrame(0, &frame)) || !frame) {
                return false;
            }
            if (SUCCEEDED(frame->GetMetadataQueryReader(&query)) && query) {
                PROPVARIANT value;
                PropVariantInit(&value);
                if (SUCCEEDED(query->GetMetadataByName(L"/app1/ifd/{ushort=306}", &value)) && value.vt == VT_LPSTR && value.pszVal) date = value.pszVal;
                PropVariantClear(&value);
            }
            Microsoft::WRL::ComPtr<IWICBitmapSource> thumb;
            preview = SUCCEEDED(frame->GetThumbnail(&thumb)) && thumb;
            return true;
        };

        const std::wstring photo = dir + L"\\photo.jpg";
        uint32_t shownW = 0, shownH = 0;
        std::string date;
        bool preview = false;
        Decoded stored;
        bool photoOk = writePhoto(photo, 96, 64, 6) && decode(photo, stored) && stored.w == 96 && stored.orientation == 6 &&
                       photoFacts(photo, date, preview) && date == "2026:11:19 15:55:30" && preview &&
                       ShellMenuEmulator::ProbeImageDimensions(photo, shownW, shownH) && shownW == 64 && shownH == 96;
        // Rotated right once more it is upside down compared with what is stored. Both sides are multiples of 16:
        // the compressed data is moved, nothing is compressed again. The date stays, the orientation becomes
        // "as stored", and the preview picture - it would show the old picture - is gone.
        ImageTransformParams turn;
        turn.kind = ImageTransformKind::RotateCW;
        turn.overwriteOriginal = true;
        turn.sameFormatOnly = true;
        auto fileBytes = [](const std::wstring& path) {
            WIN32_FILE_ATTRIBUTE_DATA data = {};
            return GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)
                ? ((static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow) : 0ull;
        };
        auto fileQuality = [&](const std::wstring& path) {
            std::vector<uint8_t> bytes;
            return PathUtils::ReadFileBytes(path, 16ull * 1024 * 1024, bytes) ? ShellMenuEmulator::EstimateJpegQuality(bytes.data(), bytes.size()) : -1;
        };
        const uint64_t bytesBefore = fileBytes(photo);
        photoOk = photoOk && fileQuality(photo) == 90 &&
                  ShellMenuEmulator::TransformImageFile(photo, turn, res) && res.ok && res.lossless && fileQuality(photo) == 90 &&
                  res.origW == 64 && res.origH == 96 && res.newW == 96 && res.newH == 64 &&
                  decode(photo, got) && got.w == 96 && got.h == 64 && got.orientation == 1 &&
                  isPixel(got, 88, 56, 255, 255, 255, 40) && isPixel(got, 6, 6, 0, 0, 0, 40) &&
                  photoFacts(photo, date, preview) && date == "2026:11:19 15:55:30" && !preview;
        const uint64_t bytesAfter = fileBytes(photo);

        // A photo whose sides are no multiples of 16 (100 x 70, orientation 8: shown a quarter turn to the left,
        // 70 x 100). Turned to the right it is the stored picture as it is: only the orientation note is
        // corrected, which loses nothing at any size.
        const std::wstring odd = dir + L"\\photo_odd.jpg";
        photoOk = photoOk && writePhoto(odd, 100, 70, 8) && ShellMenuEmulator::ProbeImageDimensions(odd, shownW, shownH) && shownW == 70 && shownH == 100 &&
                  ShellMenuEmulator::TransformImageFile(odd, turn, res) && res.ok && res.lossless && res.newW == 100 && res.newH == 70 &&
                  decode(odd, got) && got.w == 100 && got.h == 70 && got.orientation == 1 &&
                  isPixel(got, 6, 6, 255, 255, 255, 40) && isPixel(got, 94, 64, 0, 0, 0, 40) &&
                  photoFacts(odd, date, preview) && date == "2026:11:19 15:55:30" && !preview;
        // Turned once more, its compressed blocks cannot simply be moved (no multiples of 16): it is compressed
        // again, at a quality at which that does not show. And a crop always is. Both keep the date.
        ImageTransformParams cropPhoto;
        cropPhoto.kind = ImageTransformKind::Crop;
        cropPhoto.cropX = 0; cropPhoto.cropY = 0; cropPhoto.cropW = 30; cropPhoto.cropH = 40;      // the top left corner
        cropPhoto.overwriteOriginal = true;
        photoOk = photoOk && ShellMenuEmulator::TransformImageFile(odd, turn, res) && res.ok && !res.lossless && res.newW == 70 && res.newH == 100 &&
                  decode(odd, got) && got.w == 70 && got.h == 100 && got.orientation == 1 &&
                  // the stored top left corner is the top right one after a quarter turn to the right
                  isPixel(got, 63, 6, 255, 255, 255, 40) && isPixel(got, 6, 94, 0, 0, 0, 40) &&
                  photoFacts(odd, date, preview) && date == "2026:11:19 15:55:30" &&
                  // it was written at 90 (the codec's own setting) and is written again a little above that
                  fileQuality(odd) == 92 &&
                  ShellMenuEmulator::TransformImageFile(odd, cropPhoto, res) && res.ok && !res.lossless && res.newW == 30 && res.newH == 40 &&
                  // (15, 20) of the crop is the stored pixel (20, 54): blue 60 + 20 * 120 / 100, green 60 + 54 * 120 / 70
                  decode(odd, got) && got.w == 30 && got.h == 40 && got.orientation == 1 && isPixel(got, 15, 20, 84, 152, 120, 40) &&
                  photoFacts(odd, date, preview) && date == "2026:11:19 15:55:30";
        ok = ok && photoOk;

        // A palette PNG (4 x 2: red, green, blue, white over a white row) is turned as a palette PNG, not made a
        // 32-bit one four times the size
        const std::wstring pal = dir + L"\\palette.png";
        bool paletteOk = false;
        {
            bool written = false;
            {
                // (in a scope of its own: the encoder holds the file open until it is released)
                Microsoft::WRL::ComPtr<IWICPalette> palette;
                Microsoft::WRL::ComPtr<IWICStream> stream;
                Microsoft::WRL::ComPtr<IWICBitmapEncoder> enc;
                Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
                Microsoft::WRL::ComPtr<IPropertyBag2> bag;
                WICColor colors[4] = { 0xFFFF0000, 0xFF00FF00, 0xFF0000FF, 0xFFFFFFFF };
                std::vector<uint8_t> indexes = { 0, 1, 2, 3, 3, 3, 3, 3 };
                WICPixelFormatGUID format = GUID_WICPixelFormat8bppIndexed;
                written = wic && SUCCEEDED(wic->CreatePalette(&palette)) && SUCCEEDED(palette->InitializeCustom(colors, 4)) &&
                    SUCCEEDED(wic->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(pal.c_str(), GENERIC_WRITE)) &&
                    SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) && SUCCEEDED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
                    SUCCEEDED(enc->CreateNewFrame(&frame, &bag)) && SUCCEEDED(frame->Initialize(bag.Get())) && SUCCEEDED(frame->SetSize(4, 2)) &&
                    SUCCEEDED(frame->SetPixelFormat(&format)) && format == GUID_WICPixelFormat8bppIndexed && SUCCEEDED(frame->SetPalette(palette.Get())) &&
                    SUCCEEDED(frame->WritePixels(2, 4, static_cast<UINT>(indexes.size()), indexes.data())) && SUCCEEDED(frame->Commit()) &&
                    SUCCEEDED(enc->Commit());
            }
            auto formatOf = [&](const std::wstring& path) {
                WICPixelFormatGUID pf = {};
                Microsoft::WRL::ComPtr<IWICBitmapDecoder> dec;
                Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> fr;
                if (SUCCEEDED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) && dec &&
                    SUCCEEDED(dec->GetFrame(0, &fr)) && fr) {
                    fr->GetPixelFormat(&pf);
                }
                return pf;
            };
            // Turned right: the left column, read from the bottom up, becomes the top row
            paletteOk = written && formatOf(pal) == GUID_WICPixelFormat8bppIndexed && ShellMenuEmulator::RotateImageFile(pal, true) &&
                        formatOf(pal) == GUID_WICPixelFormat8bppIndexed && decode(pal, got) && got.w == 2 && got.h == 4 &&
                        isPixel(got, 0, 0, 255, 255, 255, 0) && isPixel(got, 1, 0, 0, 0, 255, 0) && isPixel(got, 1, 1, 0, 255, 0, 0) &&
                        isPixel(got, 1, 2, 255, 0, 0, 0) && isPixel(got, 1, 3, 255, 255, 255, 0);
        }
        ok = ok && paletteOk;
        photoNote = std::wstring(photoOk ? L"photo ok" : L"photo FAILED") + L", lossless turn " + std::to_wstring(bytesBefore) + L" -> " +
                    std::to_wstring(bytesAfter) + L" bytes" + (paletteOk ? L", palette PNG kept" : L", palette PNG FAILED");
        DeleteFileW(photo.c_str());
        DeleteFileW(odd.c_str());
        DeleteFileW(pal.c_str());
#endif
        DeleteFileW(src.c_str());
        DeleteFileW(corner.c_str());
        DeleteFileW((dir + L"\\picture_crop.bmp").c_str());
        RemoveDirectoryW(dir.c_str());
        tc.Record(ok, L"Stage16.Test21_ImageFiles_CropAndTurnSaved_PhotoKeepsItsData", photoNote);
    }
    {
        // A photo's EXIF block as bytes (JpegSegments.h): what the Linux build carries from a photo into a JPEG it
        // writes, and what it corrects there. A block made by hand, in both byte orders: IFD0 with the orientation
        // (6), the date and a link to the EXIF sub-IFD (pixel size 96 x 64); an IFD1 (the preview picture) after it.
        auto makeExif = [](bool bigEndian, bool withPreview) {
            std::vector<uint8_t> t;
            auto put16 = [&](uint32_t v) {
                t.push_back(static_cast<uint8_t>(bigEndian ? v >> 8 : v));
                t.push_back(static_cast<uint8_t>(bigEndian ? v : v >> 8));
            };
            auto put32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) t.push_back(static_cast<uint8_t>(bigEndian ? v >> (24 - 8 * i) : v >> (8 * i))); };
            auto entry = [&](uint32_t tag, uint32_t type, uint32_t count, uint32_t value) {
                put16(tag); put16(type); put32(count);
                if (type == 3) { put16(value); put16(0); }
                else put32(value);
            };
            t.push_back(bigEndian ? 'M' : 'I');
            t.push_back(bigEndian ? 'M' : 'I');
            put16(42); put32(8);
            put16(3);                                   // IFD0 at 8: 3 entries, the next IFD's offset at 46
            entry(0x0112, 3, 1, 6);
            entry(0x0132, 2, 20, 50);                   // the date at 50
            entry(0x8769, 4, 1, 70);                    // the sub-IFD at 70
            put32(withPreview ? 100 : 0);
            const char* date = "2026:11:19 15:55:30";
            t.insert(t.end(), date, date + 20);
            put16(2);                                   // the sub-IFD: 2 entries
            entry(0xA002, 4, 1, 96);
            entry(0xA003, 3, 1, 64);
            put32(0);
            put16(1);                                   // IFD1 at 100: the compression of a preview picture
            entry(0x0103, 3, 1, 6);
            put32(0);
            std::vector<uint8_t> exif = { 'E', 'x', 'i', 'f', 0, 0 };
            exif.insert(exif.end(), t.begin(), t.end());
            return exif;
        };
        auto tiffU16 = [](const std::vector<uint8_t>& e, size_t at, bool be) {
            return be ? (e[6 + at] << 8) | e[7 + at] : e[6 + at] | (e[7 + at] << 8);
        };
        auto tiffU32 = [&](const std::vector<uint8_t>& e, size_t at, bool be) {
            return be ? (static_cast<uint32_t>(tiffU16(e, at, true)) << 16) | static_cast<uint32_t>(tiffU16(e, at + 2, true))
                      : static_cast<uint32_t>(tiffU16(e, at, false)) | (static_cast<uint32_t>(tiffU16(e, at + 2, false)) << 16);
        };
        bool ok = true;
        for (bool be : { false, true }) {
            std::vector<uint8_t> exif = makeExif(be, true);
            ok = ok && JpegSegments::ExifOrientation(exif) == 6 && JpegSegments::ExifDateTime(exif) == "2026:11:19 15:55:30" &&
                 JpegSegments::FixExifForSavedPicture(exif, 64, 96) &&
                 // orientation 1, the sub-IFD's width (a LONG) and height (a SHORT) are the new ones, IFD1 is unlinked
                 JpegSegments::ExifOrientation(exif) == 1 && tiffU16(exif, 18, be) == 1 && tiffU32(exif, 80, be) == 64 &&
                 tiffU16(exif, 92, be) == 96 && tiffU32(exif, 46, be) == 0 && JpegSegments::ExifDateTime(exif) == "2026:11:19 15:55:30";
        }

        // The header of a JPEG: SOI, a JFIF APP0, an EXIF APP1, a colour profile APP2, a DQT, then the scan
        auto segment = [](std::vector<uint8_t>& out, uint8_t marker, const std::vector<uint8_t>& payload) {
            out.push_back(0xFF);
            out.push_back(marker);
            out.push_back(static_cast<uint8_t>((payload.size() + 2) >> 8));
            out.push_back(static_cast<uint8_t>(payload.size() + 2));
            out.insert(out.end(), payload.begin(), payload.end());
        };
        const std::vector<uint8_t> jfif = { 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0 };
        const std::vector<uint8_t> icc = { 'I', 'C', 'C', '_', 'P', 'R', 'O', 'F', 'I', 'L', 'E', 0, 1, 1, 'p', 'r', 'o', 'f' };
        std::vector<uint8_t> dqt(65, 1);
        dqt[0] = 0;
        const std::vector<uint8_t> scan = { 0xFF, 0xDA, 0x00, 0x02, 0x12, 0x34, 0xFF, 0xD9 };
        std::vector<uint8_t> source = { 0xFF, 0xD8 };
        segment(source, 0xE0, jfif);
        segment(source, 0xE1, makeExif(false, true));
        segment(source, 0xE2, icc);
        segment(source, 0xDB, dqt);
        source.insert(source.end(), scan.begin(), scan.end());
        // What an encoder wrote without the photo data gets it back, corrected, right after its APP0
        std::vector<uint8_t> written = { 0xFF, 0xD8 };
        segment(written, 0xE0, jfif);
        segment(written, 0xDB, dqt);
        written.insert(written.end(), scan.begin(), scan.end());
        std::vector<JpegSegments::Segment> segs;
        ok = ok && JpegSegments::CarryPhotoSegments(source.data(), source.size(), written, 64, 96) &&
             JpegSegments::ListHeaderSegments(written.data(), written.size(), segs) && segs.size() == 4 && segs[0].marker == 0xE0 &&
             segs[1].marker == 0xE1 && segs[2].marker == 0xE2 && segs[3].marker == 0xDB &&
             std::equal(scan.begin(), scan.end(), written.end() - static_cast<std::ptrdiff_t>(scan.size()));
        const std::vector<uint8_t> carried = JpegSegments::FindExif(written.data(), written.size());
        ok = ok && JpegSegments::ExifOrientation(carried) == 1 && JpegSegments::ExifDateTime(carried) == "2026:11:19 15:55:30" &&
             JpegSegments::FindIccSegments(written.data(), written.size()).size() == 1;
        // Replaced in a file that has them already: the old segments go, nothing is doubled
        std::vector<uint8_t> again = source;
        ok = ok && JpegSegments::ReplacePhotoSegments(again, makeExif(true, false), {}) &&
             JpegSegments::ListHeaderSegments(again.data(), again.size(), segs) && segs.size() == 3 && segs[1].marker == 0xE1 &&
             JpegSegments::ExifOrientation(JpegSegments::FindExif(again.data(), again.size())) == 6 &&
             JpegSegments::FindIccSegments(again.data(), again.size()).empty();
        // Damaged input is turned down without reading past its end
        std::vector<uint8_t> cut(source.begin(), source.begin() + 30);
        std::vector<uint8_t> shortExif = makeExif(false, true);
        shortExif.resize(20);
        ok = ok && !JpegSegments::ListHeaderSegments(cut.data(), cut.size(), segs) && JpegSegments::FindExif(cut.data(), cut.size()).empty() &&
             !JpegSegments::ReplacePhotoSegments(cut, {}, {}) && !JpegSegments::FixExifForSavedPicture(shortExif, 1, 1) &&
             JpegSegments::ExifOrientation(shortExif) == 1 && JpegSegments::ExifDateTime({ 'E', 'x', 'i', 'f', 0, 0, 'X', 'X', 0, 0 }).empty();

        // A photo from the platform's own JPEG encoder (32 x 16, a white block in its top left corner) with that
        // EXIF block put in: orientation 6, so it is shown turned right, 16 x 32. Turned right once more and saved
        // into itself it is stored upside down (32 x 16) with orientation 1 - and it still has its date. Windows
        // keeps the date through its imaging library, Linux through JpegSegments (after jpegtran, or a new encode).
        const std::wstring dir = GetScratchTestDir() + L"\\Stage16_Exif";
        CreateDirectoryW(dir.c_str(), nullptr);
        const std::wstring photo = dir + L"\\turn.jpg";
        Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
        bool encoded = false;
        {
            // (in a scope of its own: the encoder holds the file open until it is released)
            Microsoft::WRL::ComPtr<IWICStream> stream;
            Microsoft::WRL::ComPtr<IWICBitmapEncoder> enc;
            Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
            Microsoft::WRL::ComPtr<IPropertyBag2> bag;
            WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
            const UINT W = 32, H = 16;
            if (wic && SUCCEEDED(wic->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(photo.c_str(), GENERIC_WRITE)) &&
                SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &enc)) && SUCCEEDED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
                SUCCEEDED(enc->CreateNewFrame(&frame, &bag)) && SUCCEEDED(frame->Initialize(bag.Get())) && SUCCEEDED(frame->SetSize(W, H)) &&
                SUCCEEDED(frame->SetPixelFormat(&format))) {
                const UINT bpp = (format == GUID_WICPixelFormat24bppBGR) ? 3 : 4;    // Windows' JPEG encoder takes 24-bit
                std::vector<uint8_t> px(static_cast<size_t>(W) * H * bpp, 255);
                for (UINT y = 0; y < H; ++y) {
                    for (UINT x = 0; x < W; ++x) {
                        uint8_t* p = &px[(static_cast<size_t>(y) * W + x) * bpp];
                        p[0] = p[1] = p[2] = (x < 8 && y < 8) ? 255 : 40;
                    }
                }
                encoded = SUCCEEDED(frame->WritePixels(H, W * bpp, static_cast<UINT>(px.size()), px.data())) && SUCCEEDED(frame->Commit()) &&
                          SUCCEEDED(enc->Commit());
            }
        }
        std::vector<uint8_t> bytes;
        uint32_t shownW = 0, shownH = 0;
        bool photoOk = encoded && PathUtils::ReadFileBytes(photo, 1u << 20, bytes) && JpegSegments::ReplacePhotoSegments(bytes, makeExif(false, false), {}) &&
                       PathUtils::WriteFileBytes(photo, bytes.data(), bytes.size()) &&
                       ShellMenuEmulator::ProbeImageDimensions(photo, shownW, shownH) && shownW == 16 && shownH == 32;
        ImageTransformParams turn;
        turn.kind = ImageTransformKind::RotateCW;
        turn.overwriteOriginal = true;
        ImageTransformResult res;
        photoOk = photoOk && ShellMenuEmulator::TransformImageFile(photo, turn, res) && res.ok && res.newW == 32 && res.newH == 16 &&
                  PathUtils::ReadFileBytes(photo, 1u << 20, bytes);
        const std::vector<uint8_t> after = photoOk ? JpegSegments::FindExif(bytes.data(), bytes.size()) : std::vector<uint8_t>();
        photoOk = photoOk && JpegSegments::ExifOrientation(after) == 1 && JpegSegments::ExifDateTime(after) == "2026:11:19 15:55:30";
        // The white block is in the stored bottom right corner now
        {
            Microsoft::WRL::ComPtr<IWICBitmapDecoder> dec;
            Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
            Microsoft::WRL::ComPtr<IWICFormatConverter> conv;
            UINT w = 0, h = 0;
            std::vector<uint8_t> px;
            const bool decoded = photoOk && SUCCEEDED(wic->CreateDecoderFromFilename(photo.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) &&
                dec && SUCCEEDED(dec->GetFrame(0, &frame)) && frame && SUCCEEDED(wic->CreateFormatConverter(&conv)) && conv &&
                SUCCEEDED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)) &&
                SUCCEEDED(conv->GetSize(&w, &h)) && w == 32 && h == 16;
            if (decoded) {
                px.resize(static_cast<size_t>(w) * h * 4);
                conv->CopyPixels(nullptr, w * 4, static_cast<UINT>(px.size()), px.data());
            }
            auto grey = [&](UINT x, UINT y) { return px.empty() ? -1 : static_cast<int>(px[(static_cast<size_t>(y) * w + x) * 4 + 1]); };
            photoOk = decoded && grey(28, 12) > 200 && grey(3, 3) < 90;
        }
        const std::wstring note = !photoOk ? L"photo FAILED" : (res.lossless ? L"photo turned without loss" : L"photo compressed again");
        DeleteFileW(photo.c_str());
        RemoveDirectoryW(dir.c_str());
        tc.Record(ok && photoOk, L"Stage16.Test22_JpegSegments_ExifCarried_AndATurnKeepsTheDate", note);
    }
    {
        // The clipboard history (ClipboardHistory.h), without the clipboard itself: a self-test must not change
        // what the user copied. The same content again moves up instead of adding a row; copied and cut are two
        // things; pinned rows survive the trimming and "clear"; a picture gets a premultiplied preview; an entry is
        // saved as a file under a free name.
        ClipboardHistory h;
        auto text = [](const std::wstring& s) {
            ClipboardEntry e;
            e.kind = ClipboardEntry::Kind::Text;
            e.text = s;
            e.time.wYear = 2026; e.time.wMonth = 11; e.time.wDay = 20; e.time.wHour = 9; e.time.wMinute = 5; e.time.wSecond = 7;
            return e;
        };
        std::wstring failed;
        auto check = [&failed](bool good, const wchar_t* step) { if (!good) failed += std::wstring(failed.empty() ? L"" : L", ") + step; };
        const uint64_t first = h.Add(text(L"pierwszy"));
        const uint64_t second = h.Add(text(L"drugi"));
        check(first && second && first != second && h.Add(text(L"pierwszy")) == first && h.Entries().size() == 2 &&
              h.Entries().front().id == first && h.Add(text(L"")) == 0 && h.Entries().size() == 2, L"same text again");
        ClipboardEntry copied;
        copied.kind = ClipboardEntry::Kind::Files;
        copied.files = { L"C:\\a.txt", L"C:\\b.txt" };
        ClipboardEntry cut = copied;
        cut.cut = true;
        const uint64_t copiedId = h.Add(copied), cutId = h.Add(cut);
        check(copiedId && cutId && copiedId != cutId && h.Entries().size() == 4, L"copied and cut files");
        check(h.TogglePin(second) && h.Find(second) && h.Find(second)->pinned, L"pin");
        for (size_t i = 0; i < ClipboardHistory::kMaxEntries + 5; ++i) h.Add(text(L"tekst " + std::to_wstring(i)));
        check(h.Entries().size() == ClipboardHistory::kMaxEntries && h.Find(second) && !h.Find(first) && !h.Find(copiedId), L"trimmed to the limit");

        // A picture: 400 x 200, half transparent; its preview is 160 x 80 and premultiplied
        ClipboardEntry pic;
        pic.kind = ClipboardEntry::Kind::Image;
        pic.width = 400;
        pic.height = 200;
        pic.pixels.resize(400u * 200u * 4u);
        for (size_t i = 0; i < 400u * 200u; ++i) {
            pic.pixels[i * 4 + 0] = 200; pic.pixels[i * 4 + 1] = 100; pic.pixels[i * 4 + 2] = 50; pic.pixels[i * 4 + 3] = 128;
        }
        pic.time = text(L"x").time;
        const uint64_t picId = h.Add(pic);
        const ClipboardEntry* pe = h.Find(picId);
        check(pe && pe->thumbW == 160 && pe->thumbH == 80 && pe->thumb.size() == 160u * 80u * 4u &&
              pe->thumb[0] == 100 && pe->thumb[1] == 50 && pe->thumb[2] == 25 && pe->thumb[3] == 128, L"preview");
        ClipboardEntry huge;
        huge.kind = ClipboardEntry::Kind::Image;
        huge.width = 8000;
        huge.height = 6000;
        check(h.Add(huge) == 0, L"too large a picture");
        // No more than kMaxImages pictures: the oldest unpinned ones go (with the oldest entries beyond kMaxEntries,
        // so the list can end up shorter than kMaxEntries)
        for (uint32_t i = 0; i < ClipboardHistory::kMaxImages + 3; ++i) {
            ClipboardEntry small_;
            small_.kind = ClipboardEntry::Kind::Image;
            small_.width = small_.height = 2;
            small_.pixels.assign(16, static_cast<uint8_t>(i + 1));
            h.Add(small_);
        }
        size_t images = 0;
        for (const auto& e : h.Entries()) images += (e.kind == ClipboardEntry::Kind::Image) ? 1 : 0;
        check(images == ClipboardHistory::kMaxImages && !h.Find(picId) && h.Find(second) && h.Entries().size() <= ClipboardHistory::kMaxEntries,
              L"pictures trimmed");
        const size_t before = h.Entries().size();
        const size_t cleared = h.ClearUnpinned();
        check(h.Entries().size() == 1 && h.Entries().front().id == second && cleared == before - 1 &&
              h.Remove(second) && h.Entries().empty() && !h.Remove(second), L"clear keeps the pinned one");

        // Saved as files: "Schowek 2026-11-20 09.05.07.txt", then " (2)" while that one is there; a picture as a PNG
        const std::wstring dir = GetScratchTestDir() + L"\\Stage16_Clipboard";
        CreateDirectoryW(dir.c_str(), nullptr);
        const ClipboardEntry note = text(L"zażółć gęślą jaźń");
        std::wstring savedText, savedAgain, savedPicture;
        std::vector<uint8_t> back;
        check(PathUtils::GetFileName(ClipboardIo::FileNameFor(note, Lang::PL, dir)) == L"Schowek 2026-11-20 09.05.07.txt", L"file name");
        check(ClipboardIo::SaveAsFile(note, dir, Lang::PL, savedText) &&
              PathUtils::ReadFileBytes(savedText, 1024, back) && std::string(back.begin(), back.end()) == PathUtils::WideToUtf8(note.text), L"text saved");
        check(ClipboardIo::SaveAsFile(note, dir, Lang::PL, savedAgain) && PathUtils::GetFileName(savedAgain) == L"Schowek 2026-11-20 09.05.07 (2).txt",
              L"second name");
        uint32_t pw = 0, ph = 0;
        std::vector<uint8_t> pixels;
        check(ClipboardIo::SaveAsFile(pic, dir, Lang::EN, savedPicture) && PathUtils::GetFileName(savedPicture) == L"Clipboard 2026-11-20 09.05.07.png" &&
              PathUtils::ReadFileBytes(savedPicture, 4u << 20, back) &&
              ClipboardIo::Detail::DecodePicture(back.data(), back.size(), pw, ph, pixels) && pw == 400 && ph == 200 &&
              pixels.size() == pic.pixels.size() && pixels[0] == 200 && pixels[1] == 100 && pixels[2] == 50 && pixels[3] == 128, L"picture saved");
        // A list of files is no file of its own
        std::wstring none;
        check(!ClipboardIo::SaveAsFile(copied, dir, Lang::PL, none) && none.empty(), L"no file for a file list");
        for (const std::wstring& p : { savedText, savedAgain, savedPicture }) if (!p.empty()) DeleteFileW(p.c_str());
        RemoveDirectoryW(dir.c_str());
        tc.Record(failed.empty(), L"Stage16.Test23_ClipboardHistory_SameMovesUp_PinnedStay_SavedAsFiles", failed.empty() ? L"" : L"failed: " + failed);
    }
    {
        // Game archives: Blowfish against the published test vectors (and pi, which its tables start from); a Joymax
        // PK2 whose directory is encrypted as Silkroad Online's is; GTA IMG version 2 and version 1 (.img + .dir);
        // SiN's SPAK; the ZIP-based packages of Doom 3, Call of Duty and GZDoom.
        const std::vector<uint32_t>& pi = Blowfish::PiFractionWords();
        bool piOk = pi.size() == Blowfish::kPiWords && pi[0] == 0x243F6A88u && pi[1] == 0x85A308D3u && pi[17] == 0x8979FB1Bu &&
                    pi[18] == 0xD1310BA6u && pi[1041] == 0x3AC372E6u;
        auto fishVector = [](const std::vector<uint8_t>& key, uint32_t l, uint32_t r, uint32_t wantL, uint32_t wantR) {
            Blowfish::Cipher c;
            c.Initialize(key.data(), key.size());
            uint32_t a = l, b = r;
            c.Encrypt(a, b);
            const bool enc = a == wantL && b == wantR;
            c.Decrypt(a, b);
            return enc && a == l && b == r;
        };
        const std::string alphabet = "abcdefghijklmnopqrstuvwxyz";
        const bool fishOk = fishVector(std::vector<uint8_t>(8, 0x00), 0, 0, 0x4EF99745u, 0x6198DD78u) &&
                            fishVector(std::vector<uint8_t>(8, 0xFF), 0xFFFFFFFFu, 0xFFFFFFFFu, 0x51866FD5u, 0xB85ECB8Au) &&
                            fishVector({ 0x30, 0, 0, 0, 0, 0, 0, 0 }, 0x10000000u, 0x00000001u, 0x7D856F9Au, 0x613063F2u) &&
                            fishVector(std::vector<uint8_t>(alphabet.begin(), alphabet.end()), 0x424C4F57u, 0x46495348u, 0x324ED0FEu, 0xF413A203u);

        const std::wstring dir = GetScratchTestDir() + L"\\Stage16_GameArchives";
        CreateDirectoryW(dir.c_str(), nullptr);
        auto put = [](std::vector<uint8_t>& b, size_t at, uint64_t v, int bytes) {
            for (int i = 0; i < bytes; ++i) b[at + i] = static_cast<uint8_t>(v >> (8 * i));
        };
        auto rd32 = [](const std::vector<uint8_t>& b, size_t at) {
            return static_cast<uint32_t>(b[at]) | (static_cast<uint32_t>(b[at + 1]) << 8) | (static_cast<uint32_t>(b[at + 2]) << 16) |
                   (static_cast<uint32_t>(b[at + 3]) << 24);
        };
        auto write = [&](const wchar_t* name, const std::vector<uint8_t>& b) {
            const std::wstring path = dir + L"\\" + name;
            PathUtils::WriteFileBytes(path, b.data(), b.size());
            return path;
        };
        // An archive's entries by path; the bytes of one
        auto inspect = [](const std::wstring& path, ArchiveSummaryInfo& info) { info = ArchiveSummaryInfo(); return ArchiveExplorer::InspectArchiveFile(path, info); };
        auto entry = [](const ArchiveSummaryInfo& info, const wchar_t* path) -> const ArchiveItemEntry* {
            for (const auto& e : info.entries) if (e.pathInArchive == path) return &e;
            return nullptr;
        };
        auto extracted = [](const std::wstring& archive, const wchar_t* inner, const std::string& want) {
            std::vector<uint8_t> out;
            return ArchiveExplorer::ExtractSingleEntryToMemory(archive, inner, out) && out.size() >= want.size() &&
                   std::equal(want.begin(), want.end(), out.begin());
        };

        // PK2: header, the root block, the block of the folder "Media", then the files' data
        const uint8_t kBase[] = { 0x03, 0xF8, 0xE4, 0x44, 0x88, 0x99, 0x3F, 0x64, 0xFE, 0x35 };
        uint8_t key[6];
        for (int i = 0; i < 6; ++i) key[i] = static_cast<uint8_t>("169841"[i] ^ kBase[i]);
        Blowfish::Cipher joymax;
        joymax.Initialize(key, sizeof(key));
        const size_t root = 256, media = 256 + 2560, dataAt = 256 + 2 * 2560;
        const std::string readme = "Hello PK2", icon = "DDJ picture";
        std::vector<uint8_t> pk2(dataAt, 0);
        std::memcpy(pk2.data(), "JoyMax File Manager!\n", 21);
        put(pk2, 30, 0x01000002u, 4);
        pk2[34] = 1;
        auto pk2Entry = [&](size_t block, size_t index, uint8_t type, const char* name, uint64_t position, uint32_t size) {
            const size_t e = block + index * 128;
            pk2[e] = type;
            std::memcpy(&pk2[e + 1], name, std::strlen(name));
            put(pk2, e + 106, position, 8);
            put(pk2, e + 114, size, 4);
        };
        pk2Entry(root, 0, 1, ".", root, 0);
        pk2Entry(root, 1, 1, "..", root, 0);
        pk2Entry(root, 2, 1, "Media", media, 0);
        pk2Entry(root, 3, 2, "readme.txt", dataAt, static_cast<uint32_t>(readme.size()));
        pk2Entry(media, 0, 1, ".", media, 0);
        pk2Entry(media, 1, 1, "..", root, 0);
        pk2Entry(media, 2, 2, "icon.ddj", dataAt + readme.size(), static_cast<uint32_t>(icon.size()));
        for (size_t at = root; at < dataAt; at += 8) {
            uint32_t l = rd32(pk2, at), r = rd32(pk2, at + 4);
            joymax.Encrypt(l, r);
            put(pk2, at, l, 4);
            put(pk2, at + 4, r, 4);
        }
        pk2.insert(pk2.end(), readme.begin(), readme.end());
        pk2.insert(pk2.end(), icon.begin(), icon.end());
        const std::wstring pk2Path = write(L"media.pk2", pk2);
        ArchiveSummaryInfo info;
        const ArchiveItemEntry* found = nullptr;
        const bool pk2Ok = inspect(pk2Path, info) && info.formatName == L"Joymax PK2 (Silkroad Online)" && info.entries.size() == 3 &&
                           (found = entry(info, L"Media")) && found->isDirectory &&
                           (found = entry(info, L"readme.txt")) && found->uncompressedSize == readme.size() &&
                           (found = entry(info, L"Media/icon.ddj")) && found->uncompressedSize == icon.size() &&
                           extracted(pk2Path, L"Media/icon.ddj", icon) && extracted(pk2Path, L"readme.txt", readme);

        // GTA IMG v2: "VER2", 2 entries of 32 bytes, each file in whole 2048-byte sectors
        std::vector<uint8_t> img(3 * 2048, 0);
        std::memcpy(img.data(), "VER2", 4);
        put(img, 4, 2, 4);
        put(img, 8, 1, 4); put(img, 12, 1, 2); std::memcpy(&img[16], "infernus.dff", 12);
        put(img, 40, 2, 4); put(img, 44, 1, 2); std::memcpy(&img[48], "infernus.txd", 12);
        std::memcpy(&img[2048], "DFF data", 8);
        std::memcpy(&img[4096], "TXD data", 8);
        const std::wstring imgPath = write(L"gta3.img", img);
        const bool imgV2Ok = inspect(imgPath, info) && info.formatName == L"GTA IMG v2 (San Andreas)" && info.entries.size() == 2 &&
                             (found = entry(info, L"infernus.txd")) && found->uncompressedSize == 2048 && extracted(imgPath, L"infernus.txd", "TXD data");
        // GTA IMG v1: the data alone, its directory in the .dir of the same name
        std::vector<uint8_t> oldImg(2 * 2048, 0), oldDir(64, 0);
        std::memcpy(&oldImg[0], "COLL", 4);
        std::memcpy(&oldImg[2048], "IFP data", 8);
        put(oldDir, 0, 0, 4); put(oldDir, 4, 1, 4); std::memcpy(&oldDir[8], "generic.col", 11);
        put(oldDir, 32, 1, 4); put(oldDir, 36, 1, 4); std::memcpy(&oldDir[40], "ped.ifp", 7);
        const std::wstring oldImgPath = write(L"gta3_old.img", oldImg);
        write(L"gta3_old.dir", oldDir);
        const bool imgV1Ok = inspect(oldImgPath, info) && info.formatName == L"GTA IMG v1 (GTA III / Vice City, .img + .dir)" &&
                             info.entries.size() == 2 && entry(info, L"generic.col") && extracted(oldImgPath, L"ped.ifp", "IFP data");

        // SiN: "SPAK", entries of 128 bytes (a name of 120)
        std::vector<uint8_t> spak(12, 0);
        std::memcpy(spak.data(), "SPAK", 4);
        const std::string bsp = "IBSP level";
        spak.insert(spak.end(), bsp.begin(), bsp.end());
        const size_t spakDir = spak.size();
        spak.resize(spakDir + 128, 0);
        std::memcpy(&spak[spakDir], "maps/sin1.bsp", 13);
        put(spak, spakDir + 120, 12, 4);
        put(spak, spakDir + 124, bsp.size(), 4);
        put(spak, 4, spakDir, 4);
        put(spak, 8, 128, 4);
        const std::wstring spakPath = write(L"pak0.pak", spak);
        const bool spakOk = inspect(spakPath, info) && info.formatName == L"SiN PAK (SPAK)" && entry(info, L"maps/sin1.bsp") &&
                            extracted(spakPath, L"maps/sin1.bsp", bsp);

        // A stored ZIP named .pk4 is a Doom 3 package
        const std::string def = "entityDef monster {}";
        const std::string defName = "def/monster.def";
        const uint32_t crc = Checksum::Crc32(reinterpret_cast<const uint8_t*>(def.data()), def.size());
        std::vector<uint8_t> zip(30, 0);
        put(zip, 0, 0x04034B50u, 4); put(zip, 4, 20, 2); put(zip, 14, crc, 4); put(zip, 18, def.size(), 4); put(zip, 22, def.size(), 4);
        put(zip, 26, defName.size(), 2);
        zip.insert(zip.end(), defName.begin(), defName.end());
        zip.insert(zip.end(), def.begin(), def.end());
        const size_t cdAt = zip.size();
        zip.resize(cdAt + 46, 0);
        put(zip, cdAt, 0x02014B50u, 4); put(zip, cdAt + 4, 20, 2); put(zip, cdAt + 6, 20, 2); put(zip, cdAt + 16, crc, 4);
        put(zip, cdAt + 20, def.size(), 4); put(zip, cdAt + 24, def.size(), 4); put(zip, cdAt + 28, defName.size(), 2);
        zip.insert(zip.end(), defName.begin(), defName.end());
        const size_t endAt = zip.size();
        zip.resize(endAt + 22, 0);
        put(zip, endAt, 0x06054B50u, 4); put(zip, endAt + 8, 1, 2); put(zip, endAt + 10, 1, 2);
        put(zip, endAt + 12, endAt - cdAt, 4); put(zip, endAt + 16, cdAt, 4);
        const std::wstring pk4Path = write(L"pak000.pk4", zip);
        const bool pk4Ok = inspect(pk4Path, info) && info.formatName == L"PK4 (Doom 3 engine package, ZIP)" && extracted(pk4Path, L"def/monster.def", def);

        const bool extOk = ArchiveExplorer::IsArchiveExtension(L".pk2") && ArchiveExplorer::IsArchiveExtension(L".img") &&
                           ArchiveExplorer::IsArchiveExtension(L".pk3") && ArchiveExplorer::IsArchiveExtension(L".pk4") &&
                           ArchiveExplorer::IsArchiveExtension(L".iwd") && ArchiveExplorer::IsArchiveExtension(L".ipk3") &&
                           ArchiveExplorer::IsArchiveExtension(L".pak");
        for (const wchar_t* name : { L"media.pk2", L"gta3.img", L"gta3_old.img", L"gta3_old.dir", L"pak0.pak", L"pak000.pk4" }) {
            DeleteFileW((dir + L"\\" + name).c_str());
        }
        RemoveDirectoryW(dir.c_str());
        std::wstring failed;
        for (const auto& [part, good] : { std::pair<const wchar_t*, bool>{ L"pi ", piOk }, { L"blowfish ", fishOk }, { L"pk2 ", pk2Ok },
                                          { L"img2 ", imgV2Ok }, { L"img1 ", imgV1Ok }, { L"spak ", spakOk }, { L"pk4 ", pk4Ok }, { L"extensions", extOk } }) {
            if (!good) failed += part;
        }
        tc.Record(failed.empty(), L"Stage16.Test24_GameArchives_Blowfish_Pk2_GtaImg_SinPak_Pk4", failed.empty() ? L"" : L"failed: " + failed);
    }
    {
        // GTA collision files (.col): a GTA III model (one sphere, one box and a triangle) and a San Andreas COL3
        // model (two faces over four int16 vertices) in one file, then the zeros an IMG archive pads with. Both are
        // drawn: 1 + 12 + 100 triangles and 2; an empty model and the padding add nothing.
        const std::wstring dir = GetScratchTestDir() + L"\\Stage16_Col";
        CreateDirectoryW(dir.c_str(), nullptr);
        std::vector<uint8_t> col;
        auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) col.push_back(static_cast<uint8_t>(v >> (8 * i))); };
        auto u16 = [&](uint32_t v) { col.push_back(static_cast<uint8_t>(v)); col.push_back(static_cast<uint8_t>(v >> 8)); };
        auto f32 = [&](float f) { uint32_t v = 0; std::memcpy(&v, &f, 4); u32(v); };
        auto vec = [&](float x, float y, float z) { f32(x); f32(y); f32(z); };
        auto header = [&](const char* fourcc, uint32_t modelSize, const char* name) {
            col.insert(col.end(), fourcc, fourcc + 4);
            u32(modelSize - 8);
            const size_t at = col.size();
            col.resize(at + 24, 0);
            std::memcpy(&col[at], name, std::strlen(name));
            col.resize(col.size() + 40, 0);                         // the bounds, not used
        };
        header("COLL", 192, "lamppost");
        u32(1); f32(1.0f); vec(0, 0, 3); u32(0);                     // a sphere: radius, centre, surface
        u32(0);                                                      // the unused section
        u32(1); vec(-1, -1, 0); vec(1, 1, 2); u32(0);                // a box
        u32(3); vec(0, 0, 0); vec(1, 0, 0); vec(0, 1, 0);            // 3 vertices
        u32(1); u32(0); u32(1); u32(2); u32(0);                      // a face
        header("COL2", 108, "nothing");                              // an empty model: counts 0, offsets 0
        col.resize(col.size() + 36, 0);
        const size_t col3 = col.size();
        header("COL3", 160, "ramp");
        u16(0); u16(0); u16(2); col.push_back(0); col.push_back(0); u32(2);       // spheres, boxes, faces, lines, flags
        u32(0); u32(0); u32(0); u32(116); u32(140); u32(0);                       // offsets: vertices at 120, faces at 144
        u32(0); u32(0); u32(0);                                                   // no shadow mesh
        for (int v : { 0, 0, 0, 256, 0, 0, 256, 256, 128, 0, 256, 128 }) u16(static_cast<uint16_t>(v));
        u16(0); u16(1); u16(2); u16(0);
        u16(0); u16(2); u16(3); u16(0);
        const bool laidOut = col.size() - col3 == 160;
        col.resize(col.size() + 64, 0);
        const std::wstring path = dir + L"\\props.col";
        PathUtils::WriteFileBytes(path, col.data(), col.size());
        LoadedMesh3D mesh;
        const bool loaded = Model3DViewer::Is3DModelExtension(L".col") && Model3DViewer::InspectMeshFile(path, mesh) && mesh.loadedOk;
        bool ok = laidOut && loaded && mesh.rawTriangleCount == 115 && mesh.rawVertexCount == 67 &&
                  mesh.formatName == L"GTA collision (.col, COL3), 2 models";
        // A model that says it is longer than the file is not read
        std::vector<uint8_t> bad(col.begin(), col.begin() + 100);
        const std::wstring badPath = dir + L"\\cut.col";
        PathUtils::WriteFileBytes(badPath, bad.data(), bad.size());
        LoadedMesh3D badMesh;
        ok = ok && !Model3DViewer::InspectMeshFile(badPath, badMesh) && !badMesh.loadedOk;
        DeleteFileW(path.c_str());
        DeleteFileW(badPath.c_str());
        RemoveDirectoryW(dir.c_str());
        tc.Record(ok, L"Stage16.Test25_GtaCollision_ModelsDrawn", L"tris=" + std::to_wstring(mesh.rawTriangleCount) + L" verts=" +
                  std::to_wstring(mesh.rawVertexCount) + L" " + mesh.formatName);
    }
    {
        // Clicking the sides of the viewer (ViewerSideZone): a quarter of the picture area on each side, 60 to 320
        // DIPs, never more than a third; the middle and anything outside are no side
        const bool widths = ViewerSideZoneWidth(1800.0f) == 320.0f && ViewerSideZoneWidth(800.0f) == 200.0f &&
                            ViewerSideZoneWidth(200.0f) == 60.0f && std::fabs(ViewerSideZoneWidth(150.0f) - 50.0f) < 0.01f &&
                            ViewerSideZoneWidth(0.0f) == 0.0f && ViewerSideZoneWidth(-5.0f) == 0.0f;
        const bool zones = ViewerSideZone(110.0f, 100.0f, 1900.0f) == -1 && ViewerSideZone(419.0f, 100.0f, 1900.0f) == -1 &&
                           ViewerSideZone(421.0f, 100.0f, 1900.0f) == 0 && ViewerSideZone(1000.0f, 100.0f, 1900.0f) == 0 &&
                           ViewerSideZone(1579.0f, 100.0f, 1900.0f) == 0 && ViewerSideZone(1581.0f, 100.0f, 1900.0f) == 1 &&
                           ViewerSideZone(1900.0f, 100.0f, 1900.0f) == 1 && ViewerSideZone(99.0f, 100.0f, 1900.0f) == 0 &&
                           ViewerSideZone(1901.0f, 100.0f, 1900.0f) == 0 && ViewerSideZone(5.0f, 10.0f, 10.0f) == 0;
        tc.Record(widths && zones, L"Stage16.Test27_Viewer_SideClickZones",
                  std::wstring(widths ? L"" : L"[widths] ") + (zones ? L"" : L"[zones]"));
    }
#ifdef _WIN32
    {
        // "Open with" (the context menu): the programs Windows recommends for a file type, as Explorer lists them -
        // each named, each once, with the shell's handler kept to start it; the second ask comes from the cache; a
        // type Windows knows nothing of gets the fixed list (empty here: this object never ran its start-up scan).
        // Nothing is started: that would open programs on the desktop.
        ShellMenuEmulator emu;
        const ULONGLONG t0 = GetTickCount64();
        const std::vector<OpenWithApp> txt = emu.OpenWithAppsFor(L".txt", false);
        const ULONGLONG t1 = GetTickCount64();
        const std::vector<OpenWithApp> again = emu.OpenWithAppsFor(L".txt", false);
        const ULONGLONG t2 = GetTickCount64();
        bool named = true, once = true, handlers = true, notepad = false;
        for (size_t i = 0; i < txt.size(); ++i) {
            named = named && !txt[i].name.empty();
            handlers = handlers && txt[i].handler != nullptr;
            for (size_t j = 0; j < i; ++j) once = once && _wcsicmp(txt[i].name.c_str(), txt[j].name.c_str()) != 0;
            notepad = notepad || PathUtils::ToLower(PathUtils::GetFileName(txt[i].exePath)) == L"notepad.exe";
        }
        const bool cached = again.size() == txt.size() && (txt.empty() || again.front().handler == txt.front().handler);
        const bool unknown = emu.OpenWithAppsFor(L".e2-no-such-type", false).empty() && emu.OpenWithAppsFor(L"", false).empty();
        emu.ReleaseOpenWithCache();
        tc.Record(named && once && handlers && cached && unknown, L"Stage16.Test26_OpenWith_RecommendedProgramsPerType",
                  L".txt: " + std::to_wstring(txt.size()) + L" programs in " + std::to_wstring(t1 - t0) + L" ms, again in " +
                  std::to_wstring(t2 - t1) + L" ms" + (notepad ? L", Notepad among them" : L"") +
                  (named ? L"" : L" [unnamed]") + (once ? L"" : L" [twice]") + (handlers ? L"" : L" [no handler]") +
                  (cached ? L"" : L" [not cached]") + (unknown ? L"" : L" [unknown type listed]"));
    }
#endif
#ifdef _WIN32
    {
        // The override is written, read back and removed under a scratch key of this process
        const std::wstring parent = L"Software\\Explorer2SelfTest";
        const std::wstring key = parent + L"\\WinE_" + std::to_wstring(GetCurrentProcessId());
        const std::wstring exe = L"C:\\Program Files\\Explorer2\\Explorer2.exe";
        WinEOverride::Remove(key);
        const bool noneAtFirst = WinEOverride::ReadCommand(key).empty() && !WinEOverride::IsSetFor(key, exe);
        const bool refusedQuote = !WinEOverride::Set(key, L"C:\\a\"b\\Explorer2.exe") && WinEOverride::ReadCommand(key).empty();
        const bool set = WinEOverride::Set(key, exe);
        const bool readBack = WinEOverride::ReadCommand(key) == L"\"" + exe + L"\"" &&
                              WinEOverride::IsSetFor(key, exe) &&
                              WinEOverride::IsSetFor(key, L"c:\\program files\\explorer2\\EXPLORER2.EXE") &&
                              !WinEOverride::IsSetFor(key, L"C:\\Other\\Explorer2.exe");
        // Windows starts the command only when DelegateExecute is there and empty
        bool delegateEmpty = false;
        HKEY cmdKey = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, (key + L"\\shell\\opennewwindow\\command").c_str(), 0, KEY_QUERY_VALUE, &cmdKey) == ERROR_SUCCESS) {
            wchar_t value[8] = { L'x', 0 };
            DWORD type = 0;
            DWORD bytes = sizeof(value);
            delegateEmpty = RegQueryValueExW(cmdKey, L"DelegateExecute", nullptr, &type, reinterpret_cast<BYTE*>(value), &bytes) == ERROR_SUCCESS &&
                            type == REG_SZ && value[0] == 0;
            RegCloseKey(cmdKey);
        }
        const bool removed = WinEOverride::Remove(key) && WinEOverride::ReadCommand(key).empty() && !WinEOverride::IsSetFor(key, exe);
        HKEY left = nullptr;
        const bool keyGone = RegOpenKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, KEY_READ, &left) != ERROR_SUCCESS;
        if (left) RegCloseKey(left);
        RegDeleteKeyW(HKEY_CURRENT_USER, parent.c_str());       // goes only when no other run's key is under it
        tc.Record(noneAtFirst && refusedQuote && set && readBack && delegateEmpty && removed && keyGone,
                  L"Stage16.Test9_WinEOverride_SetReadRemove_OnScratchKey",
                  std::wstring(noneAtFirst ? L"" : L"[not empty at first] ") + (refusedQuote ? L"" : L"[took a quoted path] ") +
                  (set ? L"" : L"[set failed] ") + (readBack ? L"" : L"[read back differs] ") +
                  (delegateEmpty ? L"" : L"[DelegateExecute] ") + (removed ? L"" : L"[not removed] ") + (keyGone ? L"" : L"[key left behind]"));
    }
#endif

    // Test 16.28: drawing at 144 DPI, as with a UI scale of 150 %: every length in DIPs becomes one and a half pixels -
    // a filled square, a line's width, a circle, and text, whose glyphs are rasterized bigger. On Windows Direct2D does
    // it; on Linux the HAL's software renderer, which until 2026-11-20 drew at 96 DPI whatever the target's DPI (so the
    // Settings tab offered no text size there, and a forum user with a 27-inch screen could not enlarge anything).
    {
        Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
        Microsoft::WRL::ComPtr<ID2D1Factory> d2d;
        Microsoft::WRL::ComPtr<IDWriteFactory> dwrite;
        Microsoft::WRL::ComPtr<IDWriteTextFormat> format;
        const bool ready = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
                           SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf())) &&
                           SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dwrite.GetAddressOf()))) &&
                           SUCCEEDED(dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                                              DWRITE_FONT_STRETCH_NORMAL, 13.0f, L"pl-PL", &format));
        constexpr int kW = 300, kH = 240;
        auto paint = [&](float dpi, std::vector<uint8_t>& px) -> bool {
            Microsoft::WRL::ComPtr<IWICBitmap> bitmap;
            Microsoft::WRL::ComPtr<ID2D1RenderTarget> rt;
            Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
            const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi, dpi);
            if (FAILED(wic->CreateBitmap(kW, kH, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &bitmap)) ||
                FAILED(d2d->CreateWicBitmapRenderTarget(bitmap.Get(), props, &rt)) ||
                FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(0x000000), &brush))) {
                return false;
            }
            rt->BeginDraw();
            rt->Clear(D2D1::ColorF(D2D1::ColorF::White));
            rt->FillRectangle(D2D1::RectF(10.0f, 10.0f, 50.0f, 50.0f), brush.Get());                       // 40 x 40
            rt->DrawLine(D2D1::Point2F(70.0f, 30.0f), D2D1::Point2F(150.0f, 30.0f), brush.Get(), 4.0f);    // 4 wide
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(30.0f, 100.0f), 15.0f, 15.0f), brush.Get());       // 30 across
            rt->DrawText(L"MMMM", 4, format.Get(), D2D1::RectF(70.0f, 80.0f, 190.0f, 120.0f), brush.Get());
            if (FAILED(rt->EndDraw())) return false;
            px.assign(static_cast<size_t>(kW) * kH * 4, 0);
            return SUCCEEDED(bitmap->CopyPixels(nullptr, kW * 4, static_cast<UINT>(px.size()), px.data()));
        };
        // The box of the dark (at least half covered) pixels in a region given in pixels
        struct Ink {
            int l = 1 << 30, t = 1 << 30, r = -(1 << 30), b = -(1 << 30);
            int w() const { return r > l ? r - l : 0; }
            int h() const { return b > t ? b - t : 0; }
        };
        auto inkIn = [&](const std::vector<uint8_t>& px, int x0, int y0, int x1, int y1) {
            Ink ink;
            for (int y = std::max(0, y0); y < std::min(kH, y1); ++y) {
                for (int x = std::max(0, x0); x < std::min(kW, x1); ++x) {
                    const uint8_t* p = px.data() + (static_cast<size_t>(y) * kW + x) * 4;
                    if (p[0] < 128 && p[1] < 128 && p[2] < 128) {
                        ink.l = std::min(ink.l, x); ink.r = std::max(ink.r, x + 1);
                        ink.t = std::min(ink.t, y); ink.b = std::max(ink.b, y + 1);
                    }
                }
            }
            return ink;
        };
        std::vector<uint8_t> at96, at144;
        const bool painted = ready && paint(96.0f, at96) && paint(144.0f, at144);
        Ink sq96, sq144, ln96, ln144, el96, el144, tx96, tx144;
        if (painted) {   // each shape is looked for where it lies at that DPI
            sq96 = inkIn(at96, 0, 0, 60, 60);         sq144 = inkIn(at144, 0, 0, 90, 90);
            ln96 = inkIn(at96, 65, 20, 160, 40);      ln144 = inkIn(at144, 98, 30, 240, 60);
            el96 = inkIn(at96, 0, 70, 60, 130);       el144 = inkIn(at144, 0, 105, 90, 195);
            tx96 = inkIn(at96, 65, 75, 200, 125);     tx144 = inkIn(at144, 98, 113, 300, 188);
        }
        auto within = [](int got, int want, int tol) { return got >= want - tol && got <= want + tol; };
        const bool square = within(sq96.w(), 40, 1) && within(sq144.w(), 60, 1) && within(sq144.h(), 60, 1) &&
                            within(sq144.l, 15, 1) && within(sq144.t, 15, 1);
        // The line's ends differ (Direct2D's caps are flat, the HAL's round), its width must not
        const bool lineOk = within(ln96.h(), 4, 1) && within(ln144.h(), 6, 1) && ln144.w() >= 118 && ln144.w() <= 130;
        const bool circle = within(el96.w(), 30, 2) && within(el144.w(), 45, 2) && within(el144.h(), 45, 2);
        const double textH = tx96.h() > 0 ? static_cast<double>(tx144.h()) / tx96.h() : 0.0;
        const double textW = tx96.w() > 0 ? static_cast<double>(tx144.w()) / tx96.w() : 0.0;
        const bool text = tx96.h() >= 6 && textH > 1.3 && textH < 1.7 && textW > 1.3 && textW < 1.7;
        wchar_t detail[300] = {};
        swprintf_s(detail, L"square %dx%d -> %dx%d at %d,%d; line %d -> %d wide; circle %d -> %dx%d; text %dx%d -> %dx%d",
                   sq96.w(), sq96.h(), sq144.w(), sq144.h(), sq144.l, sq144.t, ln96.h(), ln144.h(), el96.w(), el144.w(), el144.h(),
                   tx96.w(), tx96.h(), tx144.w(), tx144.h());
        tc.Record(painted && square && lineOk && circle && text, L"Stage16.Test28_Drawing_At144Dpi_DipsBecomeOneAndAHalfPixels",
                  painted ? std::wstring(detail) : std::wstring(L"could not paint"));
    }

    // Test 16.29: PCB tracks drawn as KiCad draws them, with round ends (EdaTrackDraw.h): where two tracks meet at a
    // right angle the outside of the bend is filled, and nothing reaches further than half a track's width from the
    // tracks. With Direct2D's flat line ends the bend had a notch there, and in the preview a chamfered corner's
    // short diagonal stood out as a diamond (forum post #45).
    {
        Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
        Microsoft::WRL::ComPtr<ID2D1Factory> d2d;
        Microsoft::WRL::ComPtr<IWICBitmap> bitmap;
        Microsoft::WRL::ComPtr<ID2D1RenderTarget> rt;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
        constexpr int kW = 100, kH = 100;
        std::vector<uint8_t> px;
        const bool painted =
            SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
            SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf())) &&
            SUCCEEDED(wic->CreateBitmap(kW, kH, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &bitmap)) &&
            SUCCEEDED(d2d->CreateWicBitmapRenderTarget(bitmap.Get(), D2D1::RenderTargetProperties(), &rt)) &&
            SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(0x000000), &brush)) &&
            [&] {
                rt->BeginDraw();
                rt->Clear(D2D1::ColorF(D2D1::ColorF::White));
                DrawTrack(rt.Get(), brush.Get(), D2D1::Point2F(20.0f, 60.0f), D2D1::Point2F(60.0f, 60.0f), 10.0f);   // to the bend
                DrawTrack(rt.Get(), brush.Get(), D2D1::Point2F(60.0f, 60.0f), D2D1::Point2F(60.0f, 20.0f), 10.0f);   // and up
                if (FAILED(rt->EndDraw())) return false;
                px.assign(static_cast<size_t>(kW) * kH * 4, 0);
                return SUCCEEDED(bitmap->CopyPixels(nullptr, kW * 4, static_cast<UINT>(px.size()), px.data()));
            }();
        auto dark = [&](int x, int y) {
            const uint8_t* p = px.data() + (static_cast<size_t>(y) * kW + x) * 4;
            return p[0] < 100 && p[1] < 100 && p[2] < 100;
        };
        const bool tracks = painted && dark(40, 60) && dark(60, 40);
        const bool bendFilled = painted && dark(62, 62);       // 3.5 px from the bend: a round end covers it, flat ends left it
        const bool notBeyond = painted && !dark(66, 66);       // 9 px from the bend, more than half the width
        tc.Record(tracks && bendFilled && notBeyond, L"Stage16.Test29_PcbTracks_RoundEnds_BendWithoutNotch",
                  L"tracks=" + std::to_wstring(tracks ? 1 : 0) + L", outside of the bend filled=" + std::to_wstring(bendFilled ? 1 : 0) +
                  L", nothing beyond=" + std::to_wstring(notBeyond ? 1 : 0));
    }

    // Test 16.30: the rules of a drag of items (DragRules.h, GitHub issue #4). Windows asks the drop source whether a
    // drag that left the window goes on: it does while the button the drag is done with is held - also the right
    // button, which the old answer did not look at, so such a drag dropped at once - letting go of it drops, and
    // Escape or a press of the other button cancels. A drop on the same drive moves, elsewhere it copies.
    {
        const bool left = DragQueryContinue(FALSE, MK_LBUTTON, false) == S_OK &&
                          DragQueryContinue(FALSE, MK_LBUTTON | MK_SHIFT, false) == S_OK &&
                          DragQueryContinue(FALSE, 0, false) == DRAGDROP_S_DROP &&
                          DragQueryContinue(TRUE, MK_LBUTTON, false) == DRAGDROP_S_CANCEL &&
                          DragQueryContinue(FALSE, MK_LBUTTON | MK_RBUTTON, false) == DRAGDROP_S_CANCEL;
        const bool right = DragQueryContinue(FALSE, MK_RBUTTON, true) == S_OK &&
                           DragQueryContinue(FALSE, MK_RBUTTON | MK_CONTROL, true) == S_OK &&
                           DragQueryContinue(FALSE, 0, true) == DRAGDROP_S_DROP &&
                           DragQueryContinue(TRUE, MK_RBUTTON, true) == DRAGDROP_S_CANCEL &&
                           DragQueryContinue(FALSE, MK_RBUTTON | MK_LBUTTON, true) == DRAGDROP_S_CANCEL;
        bool drive = DropStaysOnDrive(L"C:\\Dane\\a.apk", L"c:\\Inne") &&
                     !DropStaysOnDrive(L"C:\\Dane\\a.apk", L"D:\\") &&
                     !DropStaysOnDrive(L"ftp://serwer/a.apk", L"C:\\Inne") &&
                     !DropStaysOnDrive(L"\\\\serwer\\udzial\\a.apk", L"C:\\Inne");
#ifndef _WIN32
        // On Linux the device of the folders: the same one inside the scratch folder
        const std::wstring scratch = GetScratchTestDir();
        drive = drive && DropStaysOnDrive(scratch + L"/a.apk", scratch);
#ifdef __linux__
        drive = drive && !DropStaysOnDrive(scratch + L"/a.apk", L"/proc");     // another file system
#endif
#endif
        tc.Record(left && right && drive, L"Stage16.Test30_DragRules_RightButtonDrag_SameDriveMoves",
                  L"left button=" + std::to_wstring(left ? 1 : 0) + L", right button=" + std::to_wstring(right ? 1 : 0) +
                  L", same drive=" + std::to_wstring(drive ? 1 : 0));
    }

    // Test 16.31: the "E-mail" link when no mail program attaches the files (ShareRules.h, MailtoUrl): subject and
    // body as UTF-8 with %XX for everything but letters, digits and "-._~", line breaks as %0D%0A. The paths used to
    // go in raw, so the first "&" or "#" in a name cut the message short, and the subject had no Polish letters.
    {
        const std::wstring url = MailtoUrl(L"Udostępnione pliki", L"C:\\Dane\\R&D #1.txt\nC:\\b c.png");
        const std::wstring expected =
            L"mailto:?subject=Udost%C4%99pnione%20pliki&body=C%3A%5CDane%5CR%26D%20%231.txt%0D%0AC%3A%5Cb%20c.png";
        tc.Record(url == expected, L"Stage16.Test31_EmailLink_EncodesNamesAndPolishLetters", url);
    }

    // Test 16.32: what "Wyślij do" lists from the SendTo folder (ShareRules.h): shortcuts, programs, "Adresat poczty"
    // (.MAPIMail), "Dokumenty" (.mydocs) - but not desktop.ini, hidden files, folders, or the two entries Explorer2
    // makes itself (.DeskLink, .ZFSendToTarget); only .lnk and .exe used to be listed. And a drop on "Kosz" leaves
    // alone what is already in the Recycle Bin (DragRules.h, IsInsideWindowsRecycleBin).
    {
        const bool listed = IsSendToMenuEntry(L"Notepad++.lnk", 0) && IsSendToMenuEntry(L"Mail Recipient.MAPIMail", 0) &&
                            IsSendToMenuEntry(L"Dokumenty.mydocs", 0) && IsSendToMenuEntry(L"Transfer plików Bluetooth.LNK", 0) &&
                            IsSendToMenuEntry(L"tool.exe", 0);
        const bool skipped = !IsSendToMenuEntry(L"desktop.ini", FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM) &&
                             !IsSendToMenuEntry(L"desktop.ini", 0) &&
                             !IsSendToMenuEntry(L"Desktop (create shortcut).DeskLink", 0) &&
                             !IsSendToMenuEntry(L"Compressed (zipped) Folder.ZFSendToTarget", 0) &&
                             !IsSendToMenuEntry(L"hidden.lnk", FILE_ATTRIBUTE_HIDDEN) &&
                             !IsSendToMenuEntry(L"Podfolder", FILE_ATTRIBUTE_DIRECTORY);
        const bool bin = IsInsideWindowsRecycleBin(L"C:\\$Recycle.Bin\\S-1-5-21-1\\$RAB12CD.txt") &&
                         IsInsideWindowsRecycleBin(L"d:/$RECYCLE.BIN/S-1-5-21-1/$R1.png") &&
                         !IsInsideWindowsRecycleBin(L"C:\\Users\\a\\$Recycle.Bin.txt") &&
                         !IsInsideWindowsRecycleBin(L"C:\\Users\\a\\b.txt");
        tc.Record(listed && skipped && bin, L"Stage16.Test32_SendToEntries_AndRecycleBinItems",
                  L"listed=" + std::to_wstring(listed ? 1 : 0) + L", skipped=" + std::to_wstring(skipped ? 1 : 0) +
                  L", items already in the bin=" + std::to_wstring(bin ? 1 : 0));
    }

    // Test 16.33–16.37c: FileLockInspector — clean folder, Read-Only & SelfHoldInfo detection, nested file lock,
    // Working Directory (CWD) lock, graceful close, TOCTOU startTimeTicks & handle-slot reuse guards,
    // non-destructive surgical CloseRemoteFileHandles (DUPLICATE_CLOSE_SOURCE), ReadDirectoryChangesW + blocked
    // synchronous named pipe resilience, memory-mapped sections after CloseHandle(hFile), and loaded DLL/.so locks.
    {
        const std::wstring lockRoot = GetScratchTestDir() + L"\\LockInspector_" + std::to_wstring(GetCurrentProcessId());
        TransferManager::DeleteTreeNow(lockRoot);
        CreateDirectoryW(lockRoot.c_str(), nullptr);
        const std::wstring subDir = lockRoot + L"\\nested";
        CreateDirectoryW(subDir.c_str(), nullptr);
        const std::wstring plainFile = subDir + L"\\plain.txt";
        PathUtils::WriteFileBytes(plainFile, "ok", 2);

        FileLockReport cleanRep;
        FileLockInspector::InspectFileLocks({ lockRoot }, cleanRep);

        // Verify SelfHoldInfo (previewPath + activeFolderPath) on both Windows and Linux
        SelfHoldInfo shTest;
        shTest.previewPath = plainFile;
        shTest.activeFolderPath = subDir;
        FileLockReport selfRep;
        FileLockInspector::InspectFileLocks({ lockRoot }, selfRep, &shTest);
        bool selfHoldOk = false;
        for (const auto& sp : selfRep.processes) {
            if (sp.isSelfProcess &&
                !sp.DefaultCheckedForUnlock() &&
                (sp.reasonMask & kLockReasonSelfPreview) != 0 &&
                (sp.reasonMask & kLockReasonOpenHandle) != 0 &&
                (sp.reasonMask & kLockReasonFolderOrCwd) != 0)
            {
                selfHoldOk = true;
            }
        }

        bool roDetectedAndCleared = true;
#ifdef _WIN32
        SetFileAttributesW(plainFile.c_str(), FILE_ATTRIBUTE_READONLY);
        FileLockReport roRep;
        FileLockInspector::InspectFileLocks({ lockRoot }, roRep);
        const size_t nCleared = FileLockInspector::ClearReadOnlyAttributes({ lockRoot });
        FileLockReport afterClearRep;
        FileLockInspector::InspectFileLocks({ lockRoot }, afterClearRep);
        roDetectedAndCleared = roRep.HasReadOnlyBlockers() && nCleared >= 1u && !afterClearRep.HasReadOnlyBlockers();
#endif
        tc.Record(!cleanRep.HasAnyBlockers() && cleanRep.scannedFiles >= 1u && cleanRep.scannedDirs >= 2u &&
                  selfHoldOk && roDetectedAndCleared,
                  L"Stage16.Test33_FileLockInspector_CleanDirAndReadOnlyClear",
                  L"scannedFiles=" + std::to_wstring(cleanRep.scannedFiles) +
                  L", scannedDirs=" + std::to_wstring(cleanRep.scannedDirs) +
                  L", selfHoldOk=" + std::to_wstring(selfHoldOk) +
                  L", roOk=" + std::to_wstring(roDetectedAndCleared));

        wchar_t selfExe[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, selfExe, MAX_PATH);

        auto spawnLockHelper = [&](const wchar_t* mode, const std::wstring& target, const std::wstring& readyFile,
                                   PROCESS_INFORMATION& outPi) -> bool
        {
            outPi = {};
            DeleteFileW(readyFile.c_str());
            std::wstring cmd = L"\"" + std::wstring(selfExe) + L"\" --hold-lock-test " + mode +
                               L" \"" + target + L"\" \"" + readyFile + L"\" 9000";
            STARTUPINFOW si = { sizeof(si) };
            si.dwFlags = STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;
            if (!CreateProcessW(selfExe, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &outPi)) {
                return false;
            }
            const ULONGLONG waitEnd = GetTickCount64() + 4000ULL;
            while (GetTickCount64() < waitEnd) {
                if (GetFileAttributesW(readyFile.c_str()) != INVALID_FILE_ATTRIBUTES) return true;
                if (WaitForSingleObject(outPi.hProcess, 15) == WAIT_OBJECT_0) break;
            }
            TerminateProcess(outPi.hProcess, 9u);
            WaitForSingleObject(outPi.hProcess, 1000u);
            if (outPi.hThread) CloseHandle(outPi.hThread);
            if (outPi.hProcess) CloseHandle(outPi.hProcess);
            outPi = {};
            return false;
        };

        auto closeProcHandles = [](PROCESS_INFORMATION& pi) {
            if (pi.hThread) { CloseHandle(pi.hThread); pi.hThread = nullptr; }
            if (pi.hProcess) { CloseHandle(pi.hProcess); pi.hProcess = nullptr; }
        };

        // Test 16.34: File handle lock inside nested subfolder detected when inspecting parent directory (Windows & Linux)
        {
            const std::wstring lockedFile = subDir + L"\\xampp_sim.ini";
            const std::wstring readyFile  = lockRoot + L"\\rdy_file.flg";
            PROCESS_INFORMATION pi = {};
            bool foundPid = false, foundPath = false, delWhileLockedFailed = true, delAfterKillOk = false;
            if (spawnLockHelper(L"file", lockedFile, readyFile, pi)) {
#ifdef _WIN32
                delWhileLockedFailed = !DeleteFileW(lockedFile.c_str()) && GetLastError() == ERROR_SHARING_VIOLATION;
#endif
                FileLockReport rep;
                FileLockInspector::InspectFileLocks({ lockRoot }, rep);
                for (const auto& p : rep.processes) {
                    if (p.pid == pi.dwProcessId && (p.reasonMask & kLockReasonOpenHandle) != 0) {
                        foundPid = true;
                        for (const auto& lp : p.lockedPaths) {
                            if (PathUtils::ToLower(lp).find(L"xampp_sim.ini") != std::wstring::npos) foundPath = true;
                        }
                    }
                }
                FileLockInspector::TerminateLockingProcesses({ pi.dwProcessId }, 2000u);
                WaitForSingleObject(pi.hProcess, 2000u);
                closeProcHandles(pi);
                delAfterKillOk = (DeleteFileW(lockedFile.c_str()) != FALSE);
            }
            tc.Record(delWhileLockedFailed && foundPid && foundPath && delAfterKillOk,
                      L"Stage16.Test34_FileLockInspector_DetectsNestedFileLockInDir_AndKills",
                      L"lockedRefused=" + std::to_wstring(delWhileLockedFailed) +
                      L", foundPid=" + std::to_wstring(foundPid) +
                      L", foundPath=" + std::to_wstring(foundPath) +
                      L", deletedAfterKill=" + std::to_wstring(delAfterKillOk));
        }

        // Test 16.35: Current Working Directory (CWD / "cd") lock on an empty subfolder (Windows & Linux)
        {
            const std::wstring cwdSub = lockRoot + L"\\cwd_held_dir";
            CreateDirectoryW(cwdSub.c_str(), nullptr);
            const std::wstring readyFile = lockRoot + L"\\rdy_cwd.flg";
            PROCESS_INFORMATION pi = {};
            bool rmdirRefused = true, foundCwdLock = false, rmdirAfterOk = false;
            if (spawnLockHelper(L"cwd", cwdSub, readyFile, pi)) {
#ifdef _WIN32
                rmdirRefused = !RemoveDirectoryW(cwdSub.c_str());
#endif
                FileLockReport rep;
                FileLockInspector::InspectFileLocks({ lockRoot }, rep);
                for (const auto& p : rep.processes) {
                    if (p.pid == pi.dwProcessId && (p.reasonMask & kLockReasonFolderOrCwd) != 0) {
                        foundCwdLock = true;
                    }
                }
                FileLockInspector::TerminateLockingProcesses({ pi.dwProcessId }, 2000u);
                WaitForSingleObject(pi.hProcess, 2000u);
                closeProcHandles(pi);
                rmdirAfterOk = (RemoveDirectoryW(cwdSub.c_str()) != FALSE);
            }
            tc.Record(rmdirRefused && foundCwdLock && rmdirAfterOk,
                      L"Stage16.Test35_FileLockInspector_DetectsWorkingDirectoryCwdLock",
                      L"rmdirRefused=" + std::to_wstring(rmdirRefused) +
                      L", foundCwd=" + std::to_wstring(foundCwdLock) +
                      L", rmdirAfter=" + std::to_wstring(rmdirAfterOk));
        }

        // Test 16.36: Graceful WM_CLOSE / SIGTERM unlock releases file with exit code 0 (Windows & Linux)
        {
            const std::wstring graceFile = subDir + L"\\graceful.dat";
            const std::wstring readyFile = lockRoot + L"\\rdy_win.flg";
            PROCESS_INFORMATION pi = {};
            bool closedCleanly = false, delOk = false;
            DWORD exitCode = 99u;
            if (spawnLockHelper(L"window", graceFile, readyFile, pi)) {
                closedCleanly = FileLockInspector::CloseProcessesGracefully({ pi.dwProcessId }, 3000u);
                WaitForSingleObject(pi.hProcess, 2000u);
                GetExitCodeProcess(pi.hProcess, &exitCode);
                closeProcHandles(pi);
                delOk = (DeleteFileW(graceFile.c_str()) != FALSE);
            }
            tc.Record(closedCleanly && exitCode == 0u && delOk,
                      L"Stage16.Test36_FileLockInspector_GracefulCloseUnlocksCleanly",
                      L"closed=" + std::to_wstring(closedCleanly) +
                      L", exitCode=" + std::to_wstring(exitCode) +
                      L", delOk=" + std::to_wstring(delOk));
        }

        // Test 16.37: PID-reuse TOCTOU startTimeTicks guard + AdminUnlock CLI Read-Only tree delete & drive-root guard
        {
            const std::wstring adminSimDir = lockRoot + L"\\admin_sim";
            const std::wstring deepDir     = adminSimDir + L"\\a\\b";
            CreateDirectoryW(adminSimDir.c_str(), nullptr);
            CreateDirectoryW((adminSimDir + L"\\a").c_str(), nullptr);
            CreateDirectoryW(deepDir.c_str(), nullptr);
            for (int k = 0; k < 10; ++k) {
                PathUtils::WriteFileBytes(deepDir + L"\\pad_" + std::to_wstring(k) + L".txt", "pad", 3);
            }
            const std::wstring targetLocked = deepDir + L"\\deep_locked.bin";
            const std::wstring roInAdmin    = deepDir + L"\\ro_cfg.ini";
            PathUtils::WriteFileBytes(roInAdmin, "cfg", 3);
#ifdef _WIN32
            SetFileAttributesW(roInAdmin.c_str(), FILE_ATTRIBUTE_READONLY);
#endif

            const std::wstring readyFile = lockRoot + L"\\rdy_toctou.flg";
            PROCESS_INFORMATION pi = {};
            bool toctouProtected = false, exactDeepFound = false, adminCliSucceeded = false, adminCleanedDir = false;
            if (spawnLockHelper(L"file", targetLocked, readyFile, pi)) {
                FileLockReport rep;
                FileLockInspector::InspectFileLocks({ adminSimDir }, rep);
                uint64_t realStartTick = 0u;
                for (const auto& p : rep.processes) {
                    if (p.pid == pi.dwProcessId) {
                        realStartTick = p.startTimeTicks;
                        for (const auto& lp : p.lockedPaths) {
                            if (PathUtils::ToLower(lp).find(L"deep_locked.bin") != std::wstring::npos) exactDeepFound = true;
                        }
                    }
                }

                // Wrong startTimeTicks MUST NOT kill the process (simulates recycled PID on both Windows & Linux!)
                const std::vector<uint64_t> wrongTicks = { (realStartTick != 0u) ? (realStartTick ^ 0x123456ULL) : 999999ULL };
                FileLockInspector::TerminateLockingProcesses({ pi.dwProcessId }, 400u, nullptr, nullptr, &wrongTicks);
                DWORD liveCode = 0u;
                toctouProtected = (realStartTick != 0u) &&
                                  GetExitCodeProcess(pi.hProcess, &liveCode) &&
                                  (liveCode == STILL_ACTIVE);

                const std::wstring reqPath = lockRoot + L"\\admin_test.req";
                const std::wstring resPath = lockRoot + L"\\admin_test.res";
                const std::wstring reqBody =
                    L"KILL\t" + std::to_wstring(pi.dwProcessId) + L"\t" + std::to_wstring(realStartTick) + L"\n"
#ifdef _WIN32
                    L"DEL\tC:\\\n"
#else
                    L"DEL\t/\n"
#endif
                    L"DEL\t" + adminSimDir + L"\n";
                const std::string reqUtf8 = PathUtils::WideToUtf8(reqBody);
                PathUtils::WriteFileBytes(reqPath, reqUtf8.data(), reqUtf8.size());

                adminCliSucceeded = (FileLockInspector::HandleAdminUnlockCli(reqPath, resPath) == 0);
                WaitForSingleObject(pi.hProcess, 2000u);
                closeProcHandles(pi);
                adminCleanedDir = (GetFileAttributesW(adminSimDir.c_str()) == INVALID_FILE_ATTRIBUTES);
#ifdef _WIN32
                adminCleanedDir = adminCleanedDir && (GetFileAttributesW(L"C:\\Windows") != INVALID_FILE_ATTRIBUTES);
#else
                adminCleanedDir = adminCleanedDir && (GetFileAttributesW(L"/proc") != INVALID_FILE_ATTRIBUTES);
#endif
            }
            tc.Record(exactDeepFound && toctouProtected && adminCliSucceeded && adminCleanedDir,
                      L"Stage16.Test37_FileLockInspector_ToctouStartTickGuardAndAdminUnlockCli",
                      L"deepFound=" + std::to_wstring(exactDeepFound) +
                      L", toctouSafe=" + std::to_wstring(toctouProtected) +
                      L", cliOk=" + std::to_wstring(adminCliSucceeded) +
                      L", cleaned=" + std::to_wstring(adminCleanedDir));
        }

#ifdef _WIN32
        // Test 16.37b: Surgical Non-Destructive Handle Unlock (CloseRemoteFileHandles via DUPLICATE_CLOSE_SOURCE)
        // Verifies: (1) wrong expectedPath (recycled handle slot simulation) is REFUSED, (2) matching handle is closed
        // cleanly, (3) exclusively locked file deletes immediately, AND (4) the target process stays ALIVE!
        {
            const std::wstring surgFile  = subDir + L"\\surgical_unlock.dat";
            const std::wstring otherFile = subDir + L"\\unrelated_other.dat";
            PathUtils::WriteFileBytes(otherFile, "other", 5);
            const std::wstring readyFile = lockRoot + L"\\rdy_surg.flg";
            PROCESS_INFORMATION pi = {};
            bool lockedBefore = false, wrongPathRejected = false, unlockedOk = false, deletedWhileAlive = false, helperStayedAlive = false;
            if (spawnLockHelper(L"file", surgFile, readyFile, pi)) {
                lockedBefore = !DeleteFileW(surgFile.c_str()) && GetLastError() == ERROR_SHARING_VIOLATION;
                FileLockReport rep;
                FileLockInspector::InspectFileLocks({ lockRoot }, rep);

                std::vector<FileLockInspector::RemoteHandleCloseRequest> realReqs;
                std::vector<FileLockInspector::RemoteHandleCloseRequest> wrongPathReqs;
                for (const auto& p : rep.processes) {
                    if (p.pid == pi.dwProcessId && p.HasClosableHandles()) {
                        for (const auto& h : p.openHandles) {
                            realReqs.push_back({ p.pid, p.startTimeTicks, h.handleValue, h.handleAttributes, h.path });
                            wrongPathReqs.push_back({ p.pid, p.startTimeTicks, h.handleValue, h.handleAttributes, otherFile });
                        }
                    }
                }

                // 1. Mismatched expectedPath MUST NOT close the handle!
                size_t wrongClosed = 99u;
                FileLockInspector::CloseRemoteFileHandles(wrongPathReqs, &wrongClosed, nullptr, nullptr);
                wrongPathRejected = (wrongClosed == 0u) && !DeleteFileW(surgFile.c_str());

                // 2. Matching RemoteHandleCloseRequest closes the remote handle while keeping helper alive!
                size_t realClosed = 0u;
                FileLockInspector::CloseRemoteFileHandles(realReqs, &realClosed, nullptr, nullptr);
                unlockedOk = (realClosed >= 1u);
                deletedWhileAlive = (DeleteFileW(surgFile.c_str()) != FALSE);
                DWORD liveCode = 0u;
                helperStayedAlive = (WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT) &&
                                    GetExitCodeProcess(pi.hProcess, &liveCode) && (liveCode == STILL_ACTIVE);

                FileLockInspector::TerminateLockingProcesses({ pi.dwProcessId }, 2000u);
                WaitForSingleObject(pi.hProcess, 2000u);
                closeProcHandles(pi);
            }
            tc.Record(lockedBefore && wrongPathRejected && unlockedOk && deletedWhileAlive && helperStayedAlive,
                      L"Stage16.Test37b_FileLockInspector_SurgicalHandleUnlock_KeepsProcessAlive",
                      L"lockedBefore=" + std::to_wstring(lockedBefore) +
                      L", wrongPathRejected=" + std::to_wstring(wrongPathRejected) +
                      L", unlockedOk=" + std::to_wstring(unlockedOk) +
                      L", deletedWhileAlive=" + std::to_wstring(deletedWhileAlive) +
                      L", helperAlive=" + std::to_wstring(helperStayedAlive));
        }
#endif

        // Test 16.37c: ReadDirectoryChangesW folder watcher + simultaneous blocked synchronous named pipe (< 2s, zero hang),
        // memory-mapped data file after CloseHandle(hFile), and loaded .dll / .so shared library detection (Windows & Linux)
        {
            // 1. dirwatch_pipe
            const std::wstring watchedSub = lockRoot + L"\\watched_with_pipe";
            CreateDirectoryW(watchedSub.c_str(), nullptr);
            const std::wstring rdyWatch = lockRoot + L"\\rdy_watch.flg";
            PROCESS_INFORMATION piWatch = {};
            bool watchFound = false, watchFast = false;
            if (spawnLockHelper(L"dirwatch_pipe", watchedSub, rdyWatch, piWatch)) {
                const ULONGLONG t0 = GetTickCount64();
                FileLockReport rep;
                FileLockInspector::InspectFileLocks({ lockRoot }, rep);
                const ULONGLONG dt = GetTickCount64() - t0;
                watchFast = (dt < 2200ULL);
                for (const auto& p : rep.processes) {
                    if (p.pid == piWatch.dwProcessId && (p.reasonMask & kLockReasonFolderOrCwd) != 0) {
                        watchFound = true;
                    }
                }
                FileLockInspector::TerminateLockingProcesses({ piWatch.dwProcessId }, 2000u);
                WaitForSingleObject(piWatch.hProcess, 2000u);
                closeProcHandles(piWatch);
            }

            // 2. mmap (file handle closed by helper; ONLY virtual memory section mapping remains!)
            const std::wstring mmapFile = subDir + L"\\mapped_no_handle.bin";
            const std::wstring rdyMmap  = lockRoot + L"\\rdy_mmap.flg";
            PROCESS_INFORMATION piMmap = {};
            bool mmapFound = false;
            if (spawnLockHelper(L"mmap", mmapFile, rdyMmap, piMmap)) {
                FileLockReport rep;
                FileLockInspector::InspectFileLocks({ lockRoot }, rep);
                for (const auto& p : rep.processes) {
                    if (p.pid == piMmap.dwProcessId && (p.reasonMask & kLockReasonOpenHandle) != 0) {
                        for (const auto& lp : p.lockedPaths) {
                            if (PathUtils::ToLower(lp).find(L"mapped_no_handle.bin") != std::wstring::npos) mmapFound = true;
                        }
                    }
                }
                FileLockInspector::TerminateLockingProcesses({ piMmap.dwProcessId }, 2000u);
                WaitForSingleObject(piMmap.hProcess, 2000u);
                closeProcHandles(piMmap);
            }

            // 3. dll / .so loaded module (kLockReasonLoadedDll)
            bool dllFound = false;
#ifdef _WIN32
            wchar_t sysDir[MAX_PATH] = {};
            GetSystemDirectoryW(sysDir, MAX_PATH);
            const std::wstring srcSysDll = std::wstring(sysDir) + L"\\lz32.dll";
            const std::wstring testDll   = subDir + L"\\test_plugin.dll";
            if (CopyFileW(srcSysDll.c_str(), testDll.c_str(), FALSE)) {
                const std::wstring rdyDll = lockRoot + L"\\rdy_dll.flg";
                PROCESS_INFORMATION piDll = {};
                if (spawnLockHelper(L"dll", testDll, rdyDll, piDll)) {
                    FileLockReport rep;
                    FileLockInspector::InspectFileLocks({ lockRoot }, rep);
                    for (const auto& p : rep.processes) {
                        if (p.pid == piDll.dwProcessId && (p.reasonMask & kLockReasonLoadedDll) != 0) {
                            dllFound = true;
                        }
                    }
                    FileLockInspector::TerminateLockingProcesses({ piDll.dwProcessId }, 2000u);
                    WaitForSingleObject(piDll.hProcess, 2000u);
                    closeProcHandles(piDll);
                }
            }
#else
            const std::wstring testSo = subDir + L"\\libtest_plugin.so";
            char soSeed[128] = { 0x7F, 'E', 'L', 'F', 2, 1, 1, 0 };
            PathUtils::WriteFileBytes(testSo, soSeed, sizeof(soSeed));
            const std::wstring rdySo = lockRoot + L"\\rdy_so.flg";
            PROCESS_INFORMATION piSo = {};
            if (spawnLockHelper(L"dll", testSo, rdySo, piSo)) {
                FileLockReport rep;
                FileLockInspector::InspectFileLocks({ lockRoot }, rep);
                for (const auto& p : rep.processes) {
                    if (p.pid == piSo.dwProcessId && (p.reasonMask & kLockReasonLoadedDll) != 0) {
                        dllFound = true;
                    }
                }
                FileLockInspector::TerminateLockingProcesses({ piSo.dwProcessId }, 2000u);
                WaitForSingleObject(piSo.hProcess, 2000u);
                closeProcHandles(piSo);
            }
#endif

            tc.Record(watchFound && watchFast && mmapFound && dllFound,
                      L"Stage16.Test37c_FileLockInspector_DirWatchPipe_MmapSection_AndLoadedDll",
                      L"watchFound=" + std::to_wstring(watchFound) +
                      L", watchFast=" + std::to_wstring(watchFast) +
                      L", mmapFound=" + std::to_wstring(mmapFound) +
                      L", dllFound=" + std::to_wstring(dllFound));
        }

        // Test 16.37d: Recycle-Bin & permanent delete jobs on a live locked file must map Shell CopyEngine
        // HRESULT 0x80270027 (COPYENGINE_E_SHARING_VIOLATION_SRC) to ERROR_SHARING_VIOLATION (never raw
        // ERROR_GEN_FAILURE) so ShowDeleteFailures always opens the Unlocker dialog, and RetryFailedInJob
        // removes the file cleanly once unlocked.
        // Windows only: Linux has no share modes, so a file another process holds open is deleted at once.
#ifdef _WIN32
        {
            const std::wstring lockedBinTarget = lockRoot + L"\\locked_for_kosz.exe";
            PathUtils::WriteFileBytes(lockedBinTarget, "MZ_LOCKED_RECYCLE_TEST", 22);
            const std::wstring readyBin = lockRoot + L"\\rdy_kosz.flg";
            PROCESS_INFORMATION piKosz = {};
            bool errMappedForUnlocker = false;
            bool retryDeletedCleanly = false;

            if (spawnLockHelper(L"file", lockedBinTarget, readyBin, piKosz)) {
                TransferManager tmKosz;
                tmKosz.Initialize(nullptr);
                const bool hasBin = !TransferManager::PathHasNoRecycleBin(lockedBinTarget);
                const int jid = tmKosz.EnqueueDelete({ lockedBinTarget }, /*permanent=*/!hasBin);
                TransferCompletionEvent doneEv = {};
                bool gotEv = false;
                const ULONGLONG tEnd = GetTickCount64() + 6000ULL;
                while (GetTickCount64() < tEnd && !gotEv) {
                    auto evs = tmKosz.TakeCompletionEvents();
                    for (const auto& ev : evs) {
                        if (ev.jobId == jid) { doneEv = ev; gotEv = true; break; }
                    }
                    if (!gotEv) Sleep(15);
                }

                if (gotEv && doneEv.finalState == TransferJobState::CompletedWithErrors && !doneEv.firstErrors.empty()) {
                    const DWORD wErr = doneEv.firstErrors[0].win32Error;
                    // Either Recycle Bin mapped 0x80270027 -> ERROR_SHARING_VIOLATION / ERROR_ACCESS_DENIED,
                    // or this volume has Recycle Bin disabled (ERROR_NOT_SUPPORTED in notRecyclablePaths).
                    errMappedForUnlocker =
                        (wErr == ERROR_SHARING_VIOLATION || wErr == ERROR_ACCESS_DENIED ||
                         (!doneEv.notRecyclablePaths.empty() && wErr == ERROR_NOT_SUPPORTED));
                }

                FileLockInspector::TerminateLockingProcesses({ piKosz.dwProcessId }, 2000u);
                WaitForSingleObject(piKosz.hProcess, 2000u);
                closeProcHandles(piKosz);

                if (gotEv && doneEv.notRecyclablePaths.empty()) {
                    if (tmKosz.RetryFailedInJob(jid)) {
                        const ULONGLONG tRetry = GetTickCount64() + 6000ULL;
                        while (GetTickCount64() < tRetry) {
                            auto evs = tmKosz.TakeCompletionEvents();
                            bool fin = false;
                            for (const auto& ev : evs) {
                                if (ev.jobId == jid) {
                                    retryDeletedCleanly = (ev.finalState == TransferJobState::Completed) &&
                                                          (GetFileAttributesW(lockedBinTarget.c_str()) == INVALID_FILE_ATTRIBUTES);
                                    fin = true;
                                }
                            }
                            if (fin) break;
                            Sleep(15);
                        }
                        FileEngine feClean;
                        const std::wstring wantOrig = PathUtils::NormalizePathKey(lockedBinTarget);
                        for (const FileEntry& be : feClean.EnumerateDirectory(L"RECYCLE_BIN", true, true, Lang::PL)) {
                            if (PathUtils::NormalizePathKey(be.originalPath) == wantOrig) {
                                FileEngine::DeleteRecycleBinItemPermanently(be.fullPath);
                            }
                        }
                    }
                } else {
                    retryDeletedCleanly = TransferManager::DeleteTreeNow(lockedBinTarget);
                }
                tmKosz.Shutdown();
            }

            tc.Record(errMappedForUnlocker && retryDeletedCleanly,
                      L"Stage16.Test37d_RecycleBinDeleteOnLockedFile_MapsShellErrorForUnlocker",
                      L"errMapped=" + std::to_wstring(errMappedForUnlocker) +
                      L", retryDeleted=" + std::to_wstring(retryDeletedCleanly));
        }
#endif

        TransferManager::DeleteTreeNow(lockRoot);
    }

    // Test 16.38-16.41: the folder-size scan and the folder watcher must not flood the window. On 2026-11-22 the
    // Proporcje view of a Temp folder (11,954 subfolders, 11,040 of them without any data) stopped painting for
    // minutes: Windows paints only when no posted message waits, and the window was sent messages faster than it
    // could handle them. (FileEngine.h: RequestFolderSizes, TakeFolderSizesChanged, DirChangeHandled.)
    {
        const std::wstring root = GetScratchTestDir() + L"\\SizeScan_" + std::to_wstring(GetCurrentProcessId());
        TransferManager::DeleteTreeNow(root);
        CreateDirectoryW(root.c_str(), nullptr);
        auto makeDir = [](const std::wstring& path) { CreateDirectoryW(path.c_str(), nullptr); };
        auto waitUntilScanned = [](FileEngine& fe) {
            for (int i = 0; i < 6000 && fe.IsAnyFolderSizeCalculating(); ++i) Sleep(5);
            return !fe.IsAnyFolderSizeCalculating();
        };
        auto entryNamed = [](const std::vector<FileEntry>& entries, const wchar_t* name) -> const FileEntry* {
            for (const auto& e : entries) {
                if (e.name == name) return &e;
            }
            return nullptr;
        };
        auto sizeShown = [](const FileEntry* e) { return e && !e->sizeStr.empty() && e->sizeStr != L"..."; };

        // "full" holds its data three folders down, "full2" beside it has a name that starts the same, "empty"
        // holds nothing, and "zero" only an empty file and an empty folder
        const std::wstring listed = root + L"\\listed";
        makeDir(listed);
        makeDir(listed + L"\\full");
        makeDir(listed + L"\\full\\a");
        makeDir(listed + L"\\full\\a\\b");
        PathUtils::WriteFileBytes(listed + L"\\full\\a\\b\\data.bin", "0123456789", 10);
        makeDir(listed + L"\\full2");
        PathUtils::WriteFileBytes(listed + L"\\full2\\data.bin", "01234", 5);
        makeDir(listed + L"\\empty");
        makeDir(listed + L"\\zero");
        makeDir(listed + L"\\zero\\sub");
        PathUtils::WriteFileBytes(listed + L"\\zero\\nothing.txt", "", 0);

        // Test 16.38: a folder without data is scanned once. It gets no list of children (there is nothing to
        // list), and for that reason it counted as "not scanned yet": every refresh of the listing queued all
        // such folders again.
        {
            FileEngine fe;
            fe.Initialize(nullptr);
            auto entries = fe.EnumerateDirectory(listed, true, true, Lang::EN);
            fe.RequestFolderSizes(entries, false);
            const uint64_t firstPass = fe.FolderScansQueued();
            const bool scanned = waitUntilScanned(fe);
            fe.SyncDirectorySizes(entries);
            const FileEntry* full = entryNamed(entries, L"full");
            const FileEntry* full2 = entryNamed(entries, L"full2");
            const FileEntry* empty = entryNamed(entries, L"empty");
            const FileEntry* zero = entryNamed(entries, L"zero");
            const bool sizes = full && full->size == 10 && full2 && full2->size == 5 &&
                               empty && empty->size == 0 && sizeShown(empty) && zero && zero->size == 0 && sizeShown(zero);
            std::vector<TreemapChildNode> kids;
            const bool childLists = full && fe.GetFolderTreemapChildren(full->normKey, kids) && !kids.empty() &&
                                    empty && !fe.GetFolderTreemapChildren(empty->normKey, kids);

            // The listing is read again, as after every change in the folder: nothing is left to scan, and the
            // sizes are there at once
            auto again = fe.EnumerateDirectory(listed, true, true, Lang::EN);
            fe.RequestFolderSizes(again, false);
            const uint64_t afterRefresh = fe.FolderScansQueued();
            const bool shownAtOnce = sizeShown(entryNamed(again, L"empty")) && sizeShown(entryNamed(again, L"zero")) &&
                                     sizeShown(entryNamed(again, L"full"));
            const bool idle = !fe.IsAnyFolderSizeCalculating();
            fe.Shutdown();

            tc.Record(scanned && firstPass == 4 && sizes && childLists && afterRefresh == firstPass && shownAtOnce && idle,
                      L"Stage16.Test38_FolderSizes_FoldersWithoutDataAreScannedOnce",
                      L"folders queued by the first request: " + std::to_wstring(firstPass) + L", after the listing was read again: " +
                      std::to_wstring(afterRefresh) + L", sizes right=" + std::to_wstring(sizes ? 1 : 0) +
                      L", child lists=" + std::to_wstring(childLists ? 1 : 0) + L", shown at once=" + std::to_wstring(shownAtOnce ? 1 : 0));
        }

        // Test 16.39: the forced rescan ("Przelicz") forgets what is known about the folders it is given and about
        // everything inside them, and nothing else. It walked both tables once for each folder; now once in all.
        // The data of "full" is deleted before, so that a list of children which stayed behind would show (the
        // rescan of a folder without data stores none).
        {
            FileEngine fe;
            fe.Initialize(nullptr);
            auto entries = fe.EnumerateDirectory(listed, true, true, Lang::EN);
            fe.RequestFolderSizes(entries, false);
            const bool scanned = waitUntilScanned(fe);
            const FileEntry* full = entryNamed(entries, L"full");
            const FileEntry* full2 = entryNamed(entries, L"full2");
            const std::wstring innerKey = PathUtils::NormalizePathKey(listed + L"\\full\\a");
            std::vector<TreemapChildNode> kids;
            const bool knownBefore = full && full2 && fe.GetFolderTreemapChildren(full->normKey, kids) &&
                                     fe.GetFolderTreemapChildren(innerKey, kids) && fe.GetFolderTreemapChildren(full2->normKey, kids);

            DeleteFileW((listed + L"\\full\\a\\b\\data.bin").c_str());
            std::vector<FileEntry> onlyFull;
            if (full) onlyFull.push_back(*full);
            const uint64_t before = fe.FolderScansQueued();
            fe.RequestFolderSizes(onlyFull, true);
            const uint64_t after = fe.FolderScansQueued();
            const bool rescanned = waitUntilScanned(fe);
            const bool forgotten = full && !fe.GetFolderTreemapChildren(full->normKey, kids) && !fe.GetFolderTreemapChildren(innerKey, kids);
            const bool othersKept = full2 && fe.GetFolderTreemapChildren(full2->normKey, kids) && !kids.empty();
            auto now = fe.EnumerateDirectory(listed, true, true, Lang::EN);
            const FileEntry* fullNow = entryNamed(now, L"full");
            const FileEntry* full2Now = entryNamed(now, L"full2");
            const bool sizes = fullNow && fullNow->size == 0 && sizeShown(fullNow) && full2Now && full2Now->size == 5 &&
                               sizeShown(entryNamed(now, L"empty"));
            fe.RequestFolderSizes(now, false);          // and nothing is asked for again after that
            const uint64_t atEnd = fe.FolderScansQueued();
            fe.Shutdown();

            tc.Record(scanned && knownBefore && after == before + 1 && rescanned && forgotten && othersKept && sizes && atEnd == after,
                      L"Stage16.Test39_FolderSizes_ForcedRescan_ForgetsTheFolderAndWhatIsInside_NothingElse",
                      L"known before=" + std::to_wstring(knownBefore ? 1 : 0) + L", queued by the forced request: " + std::to_wstring(after - before) +
                      L", forgotten=" + std::to_wstring(forgotten ? 1 : 0) + L", the folder beside it kept=" + std::to_wstring(othersKept ? 1 : 0) +
                      L", sizes right=" + std::to_wstring(sizes ? 1 : 0));
        }

        // Test 16.40: the window is not told about every folder a worker finishes. It is told once, when the last
        // worker has run out of work, and not again while it has not answered; in between it asks on its timer
        // (TakeFolderSizesChanged). The workers used to post after every folder as soon as the window had read
        // the sizes, so that a message was always waiting and WM_PAINT never got its turn.
        {
            const std::wstring many = root + L"\\many";
            makeDir(many);
            const int kFolders = 300;
            for (int i = 0; i < kFolders; ++i) {
                makeDir(many + L"\\d" + std::to_wstring(i));
                if (i % 25 == 0) PathUtils::WriteFileBytes(many + L"\\d" + std::to_wstring(i) + L"\\x.bin", "abcd", 4);
            }
            HWND notify = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
            auto countTold = [&](int waitMs) {
                // The message is posted just after the engine has become idle: wait for the first one, then see
                // whether more follow
                int told = 0;
                MSG msg = {};
                for (int waited = 0; notify && waited <= waitMs; waited += 5) {
                    while (PeekMessageW(&msg, notify, WM_APP_FOLDER_SIZE_UPDATED, WM_APP_FOLDER_SIZE_UPDATED, PM_REMOVE)) ++told;
                    if (told > 0 && waited >= 60) break;
                    Sleep(5);
                }
                return told;
            };
            FileEngine fe;
            fe.Initialize(notify);
            auto entries = fe.EnumerateDirectory(many, true, true, Lang::EN);

            // 1. One scan of 300 folders, while the window reads the sizes all the time (as it does on its timer)
            fe.RequestFolderSizes(entries, false);
            bool news = false;
            for (int i = 0; i < 6000 && fe.IsAnyFolderSizeCalculating(); ++i) {
                news = fe.TakeFolderSizesChanged() || news;
                fe.SyncDirectorySizes(entries);
                Sleep(1);
            }
            news = fe.TakeFolderSizesChanged() || news;
            const int toldFirst = countTold(2000);
            fe.SyncDirectorySizes(entries);
            int known = 0;
            uint64_t bytes = 0;
            for (const auto& e : entries) {
                if (sizeShown(&e)) ++known;
                bytes += e.size;
            }

            // 2. The window has not answered: a second scan ends without another message (the news is still
            //    to be had on the timer)
            fe.RequestFolderSizes(entries, true);
            const bool second = waitUntilScanned(fe);
            const int toldUnanswered = countTold(150);
            const bool newsSecond = fe.TakeFolderSizesChanged();

            // 3. It answers: the end of the next scan is told again, once
            fe.AcknowledgeSizeNotification();
            fe.RequestFolderSizes(entries, true);
            const bool third = waitUntilScanned(fe);
            const int toldAnswered = countTold(2000);
            fe.Shutdown();
            if (notify) DestroyWindow(notify);

            tc.Record(entries.size() == static_cast<size_t>(kFolders) && news && toldFirst == 1 && known == kFolders && bytes == 48 &&
                      second && toldUnanswered == 0 && newsSecond && third && toldAnswered == 1,
                      L"Stage16.Test40_FolderSizes_WindowToldOnceWhenTheWorkersAreDone",
                      L"folders: " + std::to_wstring(entries.size()) + L", messages for the first scan: " + std::to_wstring(toldFirst) +
                      L", sizes known: " + std::to_wstring(known) + L" (" + std::to_wstring(bytes) + L" bytes), messages while unanswered: " +
                      std::to_wstring(toldUnanswered) + L", after the answer: " + std::to_wstring(toldAnswered) +
                      L", news on the timer=" + std::to_wstring((news && newsSecond) ? 1 : 0));
        }

#ifdef _WIN32
        // Test 16.41: the folder watcher posts one WM_APP_DIR_CHANGED and waits for the window (DirChangeHandled)
        // before the next, then leaves it alone for four times as long as its refresh took. It posted every 250 ms
        // as long as the folder kept changing, whether or not the window kept up. (Windows only: whether the
        // watcher works at all where the Linux tests run is not known.)
        {
            const std::wstring watched = root + L"\\watched";
            makeDir(watched);
            HWND notify = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
            auto countPosted = [&]() {
                int posted = 0;
                MSG msg = {};
                while (notify && PeekMessageW(&msg, notify, WM_APP_DIR_CHANGED, WM_APP_DIR_CHANGED, PM_REMOVE)) ++posted;
                return posted;
            };
            auto change = [&](int n) { PathUtils::WriteFileBytes(watched + L"\\f" + std::to_wstring(n) + L".tmp", "x", 1); };
            // waits for the next message and gives the time it came after `sinceTick`, or -1
            auto nextPostedAfter = [&](ULONGLONG sinceTick, int withinMs) -> long long {
                for (int waited = 0; waited <= withinMs; waited += 10) {
                    if (countPosted() > 0) return static_cast<long long>(GetTickCount64() - sinceTick);
                    Sleep(10);
                }
                return -1;
            };
            FileEngine fe;
            fe.Initialize(notify);
            fe.WatchDirectory(watched);
            Sleep(300);                                     // the watcher thread opens the folder

            // 1. The folder changes for a second and a half and the window does not answer: one message
            for (int n = 0; n < 30; ++n) {
                change(n);
                Sleep(50);
            }
            Sleep(400);
            const int whileUnanswered = countPosted();

            // 2. The window answers: it is told about the next change
            fe.DirChangeHandled(0);
            change(100);
            const long long afterAnswer = nextPostedAfter(GetTickCount64(), 5000);

            // 3. Its refresh took 300 ms: the next message does not come before 1200 ms have passed
            Sleep(300);                                     // (anything the watcher still held is posted by now)
            countPosted();
            fe.DirChangeHandled(300);
            const ULONGLONG pauseFrom = GetTickCount64();
            change(101);
            const long long afterPause = nextPostedAfter(pauseFrom, 8000);
            fe.Shutdown();
            if (notify) DestroyWindow(notify);

            tc.Record(whileUnanswered == 1 && afterAnswer >= 0 && afterPause >= 1100,
                      L"Stage16.Test41_FolderWatcher_OneMessageUntilTheWindowAnswers_ThenAPause",
                      L"messages while the window did not answer: " + std::to_wstring(whileUnanswered) +
                      L", next one after the answer: " + std::to_wstring(afterAnswer) + L" ms, after a 300 ms refresh: " +
                      std::to_wstring(afterPause) + L" ms (not before 1200)");
        }
#endif

        // Test 16.42: a forced rescan ("Przelicz") ends the scans of the folders it is given and of what is inside
        // them, goes to the head of the queue, and loses no other scan: one that waits keeps its place behind, one
        // that runs makes way and starts over. It used to empty the whole queue and stop every running scan: the
        // sizes of the navigation tree asked for by the same click were never worked out, and of a scan of another
        // folder that was stopped half way the part counted so far stayed behind and passed for the whole size.
        {
            const std::wstring many = root + L"\\many";         // 300 folders, 12 of them with a 4-byte file (Test 16.40)
            auto rootEntries = FileEngine().EnumerateDirectory(root, true, true, Lang::EN);
            std::vector<FileEntry> onlyMany;
            if (const FileEntry* m = entryNamed(rootEntries, L"many")) onlyMany.push_back(*m);
            const std::wstring manyKey = PathUtils::NormalizePathKey(many);

            // 1. Without workers (an engine that was not started only queues), so that nothing depends on timing:
            //    300 folders wait, the last ten of them are asked for again by force - all 300 still wait, and
            //    those ten are now the first to be taken, in the order of the listing
            bool queueKept = false;
            {
                FileEngine idle;
                auto entries = idle.EnumerateDirectory(many, true, true, Lang::EN);
                idle.RequestFolderSizes(entries, false);
                std::vector<FileEntry> ten(entries.end() - std::min<size_t>(10, entries.size()), entries.end());
                idle.RequestFolderSizes(ten, true);
                std::vector<std::wstring> order = idle.WaitingFolderScans();
                bool forcedFirst = order.size() == entries.size() && ten.size() == 10;
                for (size_t i = 0; i < ten.size() && forcedFirst; ++i) forcedFirst = (order[i] == ten[i].normKey);
                // the 290 others behind them, as they were
                for (size_t i = ten.size(); i < order.size() && forcedFirst; ++i) forcedFirst = (order[i] == entries[i - ten.size()].normKey);
                const std::vector<std::wstring> manyOrder = order;

                // Another listing is opened: its four folders go before everything that waits. The first
                // listing is opened again: its folders, waiting all the while, move back up in their order.
                // A folder of the navigation tree is asked for: it goes to the end.
                auto other = idle.EnumerateDirectory(listed, true, true, Lang::EN);
                idle.RequestFolderSizes(other, false);
                order = idle.WaitingFolderScans();
                bool shownFirst = other.size() == 4 && order.size() == manyOrder.size() + 4;
                for (size_t i = 0; i < other.size() && shownFirst; ++i) shownFirst = (order[i] == other[i].normKey);
                idle.RequestFolderSizes(entries, false);
                std::vector<TreeNode> treeFolder(1);
                treeFolder[0].path = root;
                treeFolder[0].normKey = PathUtils::NormalizePathKey(root);
                treeFolder[0].indent = 1;
                idle.RequestTreeFolderSizes(treeFolder, false);
                order = idle.WaitingFolderScans();
                shownFirst = shownFirst && order.size() == manyOrder.size() + 5 && order.back() == treeFolder[0].normKey;
                for (size_t i = 0; i < manyOrder.size() && shownFirst; ++i) shownFirst = (order[i] == manyOrder[i]);
                for (size_t i = 0; i < other.size() && shownFirst; ++i) shownFirst = (order[manyOrder.size() + i] == other[i].normKey);
                forcedFirst = forcedFirst && shownFirst;
                std::vector<char> waiting;
                idle.GetFoldersInFlight(entries, waiting);
                size_t stillWaiting = 0;
                bool sameAsOneByOne = waiting.size() == entries.size();
                for (size_t i = 0; i < entries.size() && sameAsOneByOne; ++i) {
                    if (waiting[i]) ++stillWaiting;
                    sameAsOneByOne = (waiting[i] != 0) == idle.IsFolderInFlight(entries[i].normKey);
                }
                // an entry that is no folder, and one without a key, are never "in flight"
                std::vector<FileEntry> odd(2);
                odd[0].name = L"file.bin";
                odd[0].normKey = entries.empty() ? L"" : entries[0].normKey;
                odd[1].isDirectory = true;
                idle.GetFoldersInFlight(odd, waiting);
                queueKept = entries.size() == 300 && stillWaiting == 300 && sameAsOneByOne && idle.FolderScansQueued() == 315 &&
                            forcedFirst && waiting.size() == 2 && !waiting[0] && !waiting[1];
            }

            // 2. With workers. The tree's folder is asked for, then another folder's listing is rescanned by force
            //    (the order the window used): the tree's size is worked out all the same
            FileEngine fe;
            fe.Initialize(nullptr);
            auto listedEntries = fe.EnumerateDirectory(listed, true, true, Lang::EN);
            std::vector<TreeNode> tree(1);
            tree[0].path = many;
            tree[0].normKey = manyKey;
            tree[0].indent = 1;
            fe.RequestTreeFolderSizes(tree, false);
            fe.RequestFolderSizes(listedEntries, true);
            const bool first = waitUntilScanned(fe);
            fe.SyncTreeNodeSizes(tree);
            const bool treeSurvived = first && tree[0].size == 48 && !tree[0].sizeStr.empty() && tree[0].sizeStr != L"...";

            // 3. The same for a scan of a listing: "many" is being scanned when another listing is rescanned by force
            fe.RequestFolderSizes(onlyMany, true);
            fe.RequestFolderSizes(listedEntries, true);
            const bool second = waitUntilScanned(fe);
            auto manyNow = onlyMany;
            fe.SyncDirectorySizes(manyNow);
            std::vector<TreemapChildNode> kids;
            const bool listingSurvived = second && manyNow.size() == 1 && manyNow[0].size == 48 && sizeShown(&manyNow[0]) &&
                                         fe.GetFolderTreemapChildren(manyKey, kids) && !kids.empty();

            // 4. A folder rescanned by force while it is being scanned: one whole result, nothing left waiting
            const uint64_t before = fe.FolderScansQueued();
            fe.RequestFolderSizes(onlyMany, true);
            fe.RequestFolderSizes(onlyMany, true);
            const bool third = waitUntilScanned(fe);
            manyNow = onlyMany;
            fe.SyncDirectorySizes(manyNow);
            const bool sameFolderTwice = third && fe.FolderScansQueued() == before + 2 && manyNow.size() == 1 && manyNow[0].size == 48 &&
                                         !fe.IsFolderInFlight(manyKey) && fe.GetFolderTreemapChildren(manyKey, kids) && !kids.empty();
            // and the other listing's own folders came out right each time ("full" lost its data in Test 16.39)
            auto listedNow = fe.EnumerateDirectory(listed, true, true, Lang::EN);
            const FileEntry* full2 = entryNamed(listedNow, L"full2");
            const bool othersRight = full2 && full2->size == 5 && sizeShown(entryNamed(listedNow, L"empty")) && sizeShown(entryNamed(listedNow, L"full"));

            // 5. Folders of two different listings rescanned by force in one go: those two anew, and nothing
            //    else of either listing is forgotten (a request for all of "many" finds nothing to queue)
            auto manyEntries = fe.EnumerateDirectory(many, true, true, Lang::EN);
            std::vector<FileEntry> mixed;
            if (const FileEntry* d0 = entryNamed(manyEntries, L"d0")) mixed.push_back(*d0);
            if (full2) mixed.push_back(*full2);
            const uint64_t beforeMixed = fe.FolderScansQueued();
            fe.RequestFolderSizes(mixed, true);
            const bool fourth = waitUntilScanned(fe);
            fe.RequestFolderSizes(manyEntries, false);
            fe.RequestFolderSizes(listedNow, false);
            const uint64_t afterMixed = fe.FolderScansQueued();
            auto mixedNow = mixed;
            fe.SyncDirectorySizes(mixedNow);
            const bool twoListings = fourth && mixedNow.size() == 2 && afterMixed == beforeMixed + 2 &&
                                     mixedNow[0].size == 4 && mixedNow[1].size == 5 && !fe.IsAnyFolderSizeCalculating();
            fe.Shutdown();

            tc.Record(queueKept && treeSurvived && listingSurvived && sameFolderTwice && othersRight && twoListings,
                      L"Stage16.Test42_FolderSizes_ForcedRescan_StopsOnlyTheFoldersItIsGiven",
                      L"waiting scans kept, shown listing first=" + std::to_wstring(queueKept ? 1 : 0) + L", tree size still worked out=" + std::to_wstring(treeSurvived ? 1 : 0) +
                      L" (" + std::to_wstring(tree[0].size) + L" bytes), other listing's scan went on=" + std::to_wstring(listingSurvived ? 1 : 0) +
                      L", same folder twice=" + std::to_wstring(sameFolderTwice ? 1 : 0) + L", forced folders right=" + std::to_wstring(othersRight ? 1 : 0) +
                      L", two listings at once=" + std::to_wstring(twoListings ? 1 : 0) + L" (queued: " + std::to_wstring(afterMixed - beforeMixed) + L")");
        }

        // Test 16.50: a finished delete takes what it removed off every known size above it, without scanning
        // anything again (forum #43: after a delete from the tree, the folders above kept their old sizes), and the
        // treemap blocks on the way lose it too. What the job could not remove changes nothing; a removed folder
        // whose size was never worked out makes the sizes above it forgotten (to be asked for again), and so does a
        // size that a scan stored while the job ran; Ctrl+Z forgets the sizes above what came back.
        {
            const std::wstring top = root + L"\\shrink";
            makeDir(top);
            makeDir(top + L"\\a");
            makeDir(top + L"\\a\\b");
            makeDir(top + L"\\a\\c");
            const std::string k1(1000, 'x'), k5(500, 'y'), k3(300, 'z'), k2(200, 'w');
            PathUtils::WriteFileBytes(top + L"\\a\\b\\f1.bin", k1.data(), k1.size());
            PathUtils::WriteFileBytes(top + L"\\a\\g.bin", k5.data(), k5.size());
            PathUtils::WriteFileBytes(top + L"\\a\\c\\h.bin", k3.data(), k3.size());
            FileEngine fe;
            fe.Initialize(nullptr);
            auto rootEntries = fe.EnumerateDirectory(root, true, true, Lang::EN);
            std::vector<FileEntry> topOnly;
            if (const FileEntry* t = entryNamed(rootEntries, L"shrink")) topOnly.push_back(*t);
            fe.RequestFolderSizes(topOnly, false);
            const bool scanned = waitUntilScanned(fe);
            // The known size of a folder, -1 when none is known
            auto known = [&](const std::wstring& path) -> long long {
                std::vector<FileEntry> one(1);
                one[0].isDirectory = true;
                one[0].normKey = PathUtils::NormalizePathKey(path);
                fe.SyncDirectorySizes(one);
                return one[0].sizeStr.empty() ? -1LL : static_cast<long long>(one[0].size);
            };
            auto blocks = [&](const std::wstring& path) {
                std::vector<TreemapChildNode> kids;
                std::wstring names;
                if (fe.GetFolderTreemapChildren(PathUtils::NormalizePathKey(path), kids)) {
                    for (const auto& k : kids) names += k.name + L":" + std::to_wstring(k.size) + L" ";
                }
                return names;
            };
            const bool before = scanned && known(top) == 1800 && known(top + L"\\a") == 1800 && known(top + L"\\a\\b") == 1000 &&
                                known(top + L"\\a\\c") == 300;
            const uint64_t queuedBefore = fe.FolderScansQueued();

            // 1. A file three folders down
            const std::wstring f1 = top + L"\\a\\b\\f1.bin";
            fe.BeginDelete({ f1 }, true);
            DeleteFileW(f1.c_str());
            const bool forgot1 = fe.EndDelete({ f1 });
            const std::wstring blocksA1 = blocks(top + L"\\a");
            const long long top1 = known(top);
            const bool file = !forgot1 && top1 == 800 && known(top + L"\\a") == 800 && known(top + L"\\a\\b") == 0 &&
                              blocksA1 == L"g.bin:500 c:300 " && blocks(top + L"\\a\\b").empty();

            // 2. A folder whose size is known: it is forgotten, and taken off above
            const std::wstring c = top + L"\\a\\c";
            fe.BeginDelete({ c }, true);
            TransferManager::DeleteTreeNow(c);
            const bool forgot2 = fe.EndDelete({ c });
            const bool folder = !forgot2 && known(top) == 500 && known(top + L"\\a") == 500 && known(c) == -1 &&
                                blocks(top + L"\\a") == L"g.bin:500 ";

            // 3. What the job could not remove (here: did not) changes nothing
            const std::wstring g = top + L"\\a\\g.bin";
            fe.BeginDelete({ g }, true);
            const bool forgot3 = fe.EndDelete({ g });
            const bool kept = !forgot3 && known(top) == 500 && known(top + L"\\a") == 500;
            const bool noScans = fe.FolderScansQueued() == queuedBefore && !fe.IsAnyFolderSizeCalculating();

            // 4. A folder made after the scan: its size was never worked out, so the sizes above it are forgotten
            const std::wstring late = top + L"\\a\\late";
            makeDir(late);
            PathUtils::WriteFileBytes(late + L"\\n.bin", k2.data(), k2.size());
            fe.BeginDelete({ late }, true);
            TransferManager::DeleteTreeNow(late);
            const bool forgot4 = fe.EndDelete({ late });
            const bool unknownFolder = forgot4 && known(top) == -1 && known(top + L"\\a") == -1 && blocks(top + L"\\a").empty();

            // 5. A size that a scan stored while the job ran (here: after the file went) may not hold the file any
            //    more: it is forgotten, not made smaller once again. A size that is still the one known when the
            //    job began has the file taken off.
            const std::wstring x = top + L"\\a\\x.bin";
            PathUtils::WriteFileBytes(x, k3.data(), k3.size());
            fe.RequestFolderSizes(topOnly, false);
            const bool rescanned = waitUntilScanned(fe) && known(top) == 800 && known(top + L"\\a") == 800;
            fe.BeginDelete({ x }, true);
            DeleteFileW(x.c_str());
            const auto topEntries = fe.EnumerateDirectory(top, true, true, Lang::EN);
            std::vector<FileEntry> onlyA;
            if (const FileEntry* a = entryNamed(topEntries, L"a")) onlyA.push_back(*a);
            fe.RequestFolderSizes(onlyA, true);
            const bool aMeanwhile = waitUntilScanned(fe) && known(top + L"\\a") == 500;
            const bool forgot5 = fe.EndDelete({ x });
            const long long top5 = known(top), a5 = known(top + L"\\a");
            const bool storedMeanwhile = rescanned && aMeanwhile && forgot5 && top5 == 500 && a5 == -1;
            fe.Shutdown();

            tc.Record(before && file && folder && kept && noScans && unknownFolder && storedMeanwhile,
                      L"Stage16.Test50_FolderSizes_DeleteTakesTheItemOffTheSizesAbove",
                      L"known before=" + std::to_wstring(before ? 1 : 0) + L", file taken off=" + std::to_wstring(file ? 1 : 0) +
                      L" (top " + std::to_wstring(top1) + L", blocks of a: " + blocksA1 + L"), folder taken off=" +
                      std::to_wstring(folder ? 1 : 0) + L", not removed kept=" + std::to_wstring(kept ? 1 : 0) +
                      L", no scans=" + std::to_wstring(noScans ? 1 : 0) + L", unknown folder forgets above=" + std::to_wstring(unknownFolder ? 1 : 0) +
                      L", size stored meanwhile forgotten=" + std::to_wstring(storedMeanwhile ? 1 : 0) + L" (top " + std::to_wstring(top5) +
                      L", a " + std::to_wstring(a5) + L")");
        }
        TransferManager::DeleteTreeNow(root);
    }

    // Test 16.43: SpreadsheetDocViewer trims and clips overflowing cell text strictly within each column (including
    // header row, odd/even data rows, and multiline cell values) so long text never bleeds into adjacent columns,
    // and draws interactive vertical and horizontal scrollbars for spreadsheets and rich documents.
    {
        Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
        Microsoft::WRL::ComPtr<ID2D1Factory> d2d;
        Microsoft::WRL::ComPtr<IDWriteFactory> dwrite;
        Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtReg, fmtSmall, fmtBold;
        Microsoft::WRL::ComPtr<IWICBitmap> bitmap;
        Microsoft::WRL::ComPtr<ID2D1RenderTarget> rt;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
        constexpr int kW = 460, kH = 320;

        const bool ready =
            SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
            SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf())) &&
            SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dwrite.GetAddressOf()))) &&
            SUCCEEDED(dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.0f, L"pl-PL", &fmtReg)) &&
            SUCCEEDED(dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 11.0f, L"pl-PL", &fmtSmall)) &&
            SUCCEEDED(dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.0f, L"pl-PL", &fmtBold)) &&
            SUCCEEDED(wic->CreateBitmap(kW, kH, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &bitmap)) &&
            SUCCEEDED(d2d->CreateWicBitmapRenderTarget(bitmap.Get(), D2D1::RenderTargetProperties(), &rt)) &&
            SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(0x000000), &brush));

        bool colADrawn = false;
        bool colBNoBleed = false;
        bool scrollbarsShown = false;
        bool scrollbarsInteractive = false;
        bool colResizeWorks = false;
        bool docScrollbarWorks = false;

        if (ready) {
            // Configure shared formats identically to ExplorerApp (fmtSmall and fmtBold have NO trimming of their own)
            fmtReg->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            fmtReg->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            fmtSmall->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            fmtSmall->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            fmtBold->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            fmtBold->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

            ParsedOfficeDocument sheetDoc;
            sheetDoc.valid = true;
            sheetDoc.isSpreadsheet = true;
            sheetDoc.formatTitle = L"OpenDocument Spreadsheet (.ods)";
            SpreadsheetSheet sh;
            sh.name = L"Umowy";
            sh.maxCols = 12;
            for (int r = 0; r < 40; ++r) {
                std::vector<std::wstring> row(12);
                if (r == 0) {
                    row[0] = L"Tytuł umowy z bardzo długim nagłówkiem kolumny który wykracza poza szerokość komórki";
                } else if (r == 1) {
                    row[0] = L"Zaprojektowanie i implementacja kompletnego systemu raportowania finansowego";
                } else if (r == 2) {
                    row[0] = L"Własny szablon wordpress dla witryny korporacyjnej klienta zewnętrznego";
                } else if (r == 3) {
                    row[0] = L"Rozwój aplikacji mobilnej\ni panelu administracyjnego\nze statystykami";
                } else {
                    row[0] = L"Wiersz testowy nr " + std::to_wstring(r);
                }
                row[1] = L""; // Column B intentionally empty to detect any text bleed from Column A
                for (int c = 2; c < 12; ++c) {
                    row[c] = L"12,00%";
                }
                sh.rows.push_back(std::move(row));
            }
            sheetDoc.sheets.push_back(std::move(sh));

            SpreadsheetDocViewer viewer;
            viewer.Initialize(nullptr, dwrite.Get());
            viewer.ShowLoadedDocument(L"test.ods", std::move(sheetDoc));

            const D2D1_RECT_F viewR = D2D1::RectF(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH));
            rt->BeginDraw();
            rt->Clear(D2D1::ColorF(D2D1::ColorF::White));
            viewer.Draw(rt.Get(), brush.Get(), fmtReg.Get(), fmtSmall.Get(), fmtBold.Get(), viewR, Lang::PL, D2D1::Point2F(-1.0f, -1.0f));
            const bool drewOk = SUCCEEDED(rt->EndDraw());

            std::vector<uint8_t> px(static_cast<size_t>(kW) * kH * 4, 255);
            if (drewOk && SUCCEEDED(bitmap->CopyPixels(nullptr, kW * 4, static_cast<UINT>(px.size()), px.data()))) {
                auto countDarkInk = [&](int x0, int y0, int x1, int y1) -> size_t {
                    size_t cnt = 0;
                    for (int y = std::max(0, y0); y < std::min(kH, y1); ++y) {
                        for (int x = std::max(0, x0); x < std::min(kW, x1); ++x) {
                            const uint8_t* p = px.data() + (static_cast<size_t>(y) * kW + x) * 4;
                            if (p[0] < 110 && p[1] < 100 && p[2] < 100) ++cnt;
                        }
                    }
                    return cnt;
                };
                // Rows 0..3 occupy y=[76..160]; Column A is x=[46..154], empty Column B interior is x=[158..258]
                const size_t inkR0 = countDarkInk(51, 78, 149, 95);
                const size_t inkR1 = countDarkInk(51, 99, 149, 116);
                const size_t inkR2 = countDarkInk(51, 120, 149, 137);
                const size_t inkR3 = countDarkInk(51, 141, 149, 158);
                colADrawn = (inkR0 > 20 && inkR1 > 20 && inkR2 > 20 && inkR3 > 20);
                colBNoBleed = (countDarkInk(158, 78, 258, 158) == 0);
            }

            const D2D1_RECT_F vThumb = viewer.VScrollThumbRect();
            const D2D1_RECT_F hThumb = viewer.HScrollThumbRect();
            scrollbarsShown = (vThumb.bottom > vThumb.top + 10.0f) && (hThumb.right > hThumb.left + 10.0f);

            if (scrollbarsShown) {
                // Drag vertical scrollbar thumb to bottom -> TopRow advances
                float vx = (vThumb.left + vThumb.right) * 0.5f;
                float vy = (vThumb.top + vThumb.bottom) * 0.5f;
                viewer.OnMouseDown(vx, vy, false, Lang::PL, nullptr);
                viewer.OnMouseMove(vx, vy + 220.0f);
                viewer.OnMouseUp();
                const int scrolledTopRow = viewer.TopRow();

                // Drag horizontal scrollbar thumb to right -> LeftCol advances
                float hx = (hThumb.left + hThumb.right) * 0.5f;
                float hy = (hThumb.top + hThumb.bottom) * 0.5f;
                viewer.OnMouseDown(hx, hy, false, Lang::PL, nullptr);
                viewer.OnMouseMove(hx + 360.0f, hy);
                viewer.OnMouseUp();
                const int scrolledLeftCol = viewer.LeftCol();

                // Horizontal tilt-wheel scrolls back left
                viewer.OnMouseHWheel(-WHEEL_DELTA, 120.0f, 120.0f);
                scrollbarsInteractive = (scrolledTopRow > 15) && (scrolledLeftCol >= 6) && (viewer.LeftCol() == scrolledLeftCol - 1);
            }

            // Column divider resize handle in header bar (y ~ 65, first visible divider at x = 46 + 108 = 154)
            if (viewer.WantsHorizontalResizeCursor(154.0f, 65.0f)) {
                viewer.OnMouseDown(154.0f, 65.0f, false, Lang::PL, nullptr);
                viewer.OnMouseMove(214.0f, 65.0f);
                viewer.OnMouseUp();
                rt->BeginDraw();
                viewer.Draw(rt.Get(), brush.Get(), fmtReg.Get(), fmtSmall.Get(), fmtBold.Get(), viewR, Lang::PL, D2D1::Point2F(-1.0f, -1.0f));
                rt->EndDraw();
                colResizeWorks = viewer.WantsHorizontalResizeCursor(214.0f, 65.0f);
            }

            // Rich Document mode (.odt / .docx) also exposes a working vertical scrollbar
            ParsedOfficeDocument textDoc;
            textDoc.valid = true;
            textDoc.isSpreadsheet = false;
            textDoc.formatTitle = L"OpenDocument Text (.odt)";
            for (int p = 0; p < 30; ++p) {
                textDoc.paragraphs.push_back({ L"Akapit dokumentu nr " + std::to_wstring(p + 1) + L" z dłuższą treścią testową.", 0, false, false });
            }
            viewer.ShowLoadedDocument(L"test.odt", std::move(textDoc));
            rt->BeginDraw();
            viewer.Draw(rt.Get(), brush.Get(), fmtReg.Get(), fmtSmall.Get(), fmtBold.Get(), viewR, Lang::PL, D2D1::Point2F(-1.0f, -1.0f));
            rt->EndDraw();
            const D2D1_RECT_F docThumb = viewer.VScrollThumbRect();
            if (docThumb.bottom > docThumb.top + 10.0f) {
                float dx = (docThumb.left + docThumb.right) * 0.5f;
                float dy = (docThumb.top + docThumb.bottom) * 0.5f;
                viewer.OnMouseDown(dx, dy, false, Lang::PL, nullptr);
                viewer.OnMouseMove(dx, dy + 180.0f);
                viewer.OnMouseUp();
                docScrollbarWorks = (viewer.DocScrollY() > 100.0f);
            }
            viewer.Shutdown();
        }

        tc.Record(ready && colADrawn && colBNoBleed && scrollbarsShown && scrollbarsInteractive && colResizeWorks && docScrollbarWorks,
                  L"Stage16.Test43_SpreadsheetViewer_TrimsColumnTextAndScrollbars",
                  L"colADrawn=" + std::to_wstring(colADrawn ? 1 : 0) +
                  L", colBNoBleed=" + std::to_wstring(colBNoBleed ? 1 : 0) +
                  L", scrollbarsShown=" + std::to_wstring(scrollbarsShown ? 1 : 0) +
                  L", scrollbarsInteractive=" + std::to_wstring(scrollbarsInteractive ? 1 : 0) +
                  L", colResizeWorks=" + std::to_wstring(colResizeWorks ? 1 : 0) +
                  L", docScrollbarWorks=" + std::to_wstring(docScrollbarWorks ? 1 : 0));
    }
    {
        // SATA SMART without administrator rights: the disk driver's failure prediction (IOCTL_STORAGE_PREDICT_FAILURE)
        // gives the drive's attribute table without its thresholds, and the drive's own verdict. What the disk panel
        // makes of such a table.
        uint8_t table[512] = {};
        table[0] = 0x10;                                  // revision 16
        auto put = [&table](int slot, int id, uint16_t flags, int current, int worst, uint64_t raw) {
            uint8_t* e = table + 2 + slot * 12;
            e[0] = static_cast<uint8_t>(id);
            e[1] = static_cast<uint8_t>(flags & 0xFF);
            e[2] = static_cast<uint8_t>(flags >> 8);
            e[3] = static_cast<uint8_t>(current);
            e[4] = static_cast<uint8_t>(worst);
            for (int b = 0; b < 6; ++b) e[5 + b] = static_cast<uint8_t>(raw >> (8 * b));
        };
        put(0, 5, 0x0033, 100, 100, 0);                   // reallocated sectors (pre-failure)
        put(1, 9, 0x0032, 58, 58, 18465);                 // power-on hours
        put(2, 12, 0x0032, 99, 99, 1828);                 // power cycles
        put(3, 194, 0x0002, 196, 100, 27ull | (12ull << 16) | (45ull << 32));   // 27 C now (lowest 12, highest 45)
        put(4, 197, 0x0022, 100, 100, 2);                 // 2 pending sectors: a warning
        uint8_t empty[512] = {};
        uint8_t tempOnly[512] = {};
        std::memcpy(tempOnly, table, 2);
        std::memcpy(tempOnly + 2, table + 2 + 3 * 12, 12);   // only a temperature entry: nothing to trust as an ATA table
        bool ok = AtaSmart::LooksLikeAttributeTable(table) && !AtaSmart::LooksLikeAttributeTable(empty) &&
                  !AtaSmart::LooksLikeAttributeTable(tempOnly);

        auto row = [](const HwPhysicalDisk& pd, int id) -> const HwSmartAttr* {
            for (const auto& a : pd.smartAttrs) if (a.id == id) return &a;
            return nullptr;
        };
        HwPhysicalDisk passed;
        AtaSmart::ApplyTable(passed, table, nullptr, 0);
        bool thresholdsUnknown = true;
        for (const auto& a : passed.smartAttrs) if (a.id > 0 && a.threshold != -1) thresholdsUnknown = false;
        ok = ok && passed.smartState == HwSmartState::Ok && passed.smartAttrs.size() == 6 &&
             passed.smartAttrs[0].id == 0 && passed.smartAttrs[0].name == L"SMART Overall Health" &&
             passed.smartAttrs[0].rawText == L"PASSED" && passed.smartAttrs[0].status == 0 && thresholdsUnknown &&
             passed.powerOnHours == 18465 && passed.powerCycles == 1828 && passed.tempC == 27 &&
             row(passed, 197) && row(passed, 197)->status == 1 && passed.healthLevel == 1;

        // The drive says it is failing: the panel says so, thresholds or not
        HwPhysicalDisk failing;
        AtaSmart::ApplyTable(failing, table, nullptr, 1);
        ok = ok && !failing.smartAttrs.empty() && failing.smartAttrs[0].rawText == L"FAILING" &&
             failing.smartAttrs[0].status == 2 && failing.healthLevel == 2;

        // Elevated, with the threshold table: no verdict row, known thresholds, and a pre-failure value at its threshold
        // fails
        uint8_t thr[512] = {};
        thr[2] = 5;
        thr[3] = 100;                                     // reallocated sectors: threshold 100, value 100
        HwPhysicalDisk elevated;
        AtaSmart::ApplyTable(elevated, table, thr, -1);
        ok = ok && elevated.smartAttrs.size() == 5 && row(elevated, 5) && row(elevated, 5)->threshold == 100 &&
             row(elevated, 5)->status == 2 && row(elevated, 9) && row(elevated, 9)->threshold == 0 && elevated.healthLevel == 2;
        tc.Record(ok, L"Stage16.Test44_AtaSmart_TableWithoutAdmin_ThresholdsUnknownAndVerdict",
                  L"rows=" + std::to_wstring(passed.smartAttrs.size()) + L", health=" + std::to_wstring(passed.healthLevel) +
                  L", failingHealth=" + std::to_wstring(failing.healthLevel) + L", elevatedHealth=" + std::to_wstring(elevated.healthLevel));
    }

    // 45. A console typed in the address bar (forum #58): its name in any case, with or without ".exe", and what
    // follows it as arguments; paths and other words are addresses
    {
        FileEngine::AddressCommand c;
        bool ok = FileEngine::ParseAddressCommand(L"  CMD  ", c) && c.args.empty();
#ifdef _WIN32
        ok = ok && c.program == L"cmd.exe";
        FileEngine::AddressCommand p;
        ok = ok && FileEngine::ParseAddressCommand(L"powershell.exe -NoExit -Command Get-Date", p) &&
             p.program == L"powershell.exe" && p.args == L"-NoExit -Command Get-Date";
        FileEngine::AddressCommand w;
        ok = ok && FileEngine::ParseAddressCommand(L"wt", w) && w.program == L"wt.exe";
#else
        ok = ok && c.program == L"cmd";
        FileEngine::AddressCommand t;
        ok = ok && FileEngine::ParseAddressCommand(L"terminal", t) && t.program == L"terminal";
#endif
        FileEngine::AddressCommand none;
        ok = ok && !FileEngine::ParseAddressCommand(L"C:\\Windows", none) && !FileEngine::ParseAddressCommand(L"cmdline", none) &&
             !FileEngine::ParseAddressCommand(L"Documents", none) && !FileEngine::ParseAddressCommand(L"", none) &&
             !FileEngine::ParseAddressCommand(L"ten komputer", none) && none.program.empty();
        tc.Record(ok, L"Stage16.Test45_AddressBar_ConsoleNames_AreCommandsNotFolders",
                  L"cmd=" + c.program + L", args=[" + c.args + L"]");
    }

    // 46. Regex search in names (forum #58): found anywhere unless anchored, case by the option, and a pattern that
    // does not compile is refused with a reason (the window then starts no search)
    {
        std::wstring err;
        bool ok = FileEngine::SearchRegexMatches(L"^IMG_\\d{4}\\.jpe?g$", false, L"img_0042.JPG") &&
                  !FileEngine::SearchRegexMatches(L"^IMG_\\d{4}\\.jpe?g$", true, L"img_0042.JPG") &&
                  FileEngine::SearchRegexMatches(L"^IMG_\\d{4}\\.jpe?g$", true, L"IMG_0042.jpeg") &&
                  !FileEngine::SearchRegexMatches(L"^IMG_\\d{4}\\.jpe?g$", false, L"IMG_42.jpg") &&
                  FileEngine::SearchRegexMatches(L"rap(or)?t", false, L"Raport roczny.docx") &&
                  FileEngine::SearchRegexMatches(L"\\.(c|h)(pp)?$", false, L"FileEngine.cpp") &&
                  !FileEngine::SearchRegexMatches(L"\\.(c|h)(pp)?$", false, L"notes.txt") &&
                  FileEngine::IsValidSearchRegex(L"a|b", false, &err) && err.empty() &&
                  !FileEngine::IsValidSearchRegex(L"foo(", false, &err) && !err.empty() &&
                  !FileEngine::SearchRegexMatches(L"foo(", false, L"foo(");
        tc.Record(ok, L"Stage16.Test46_RegexSearch_NamesMatchAndBadPatternsAreRefused", L"error for \"foo(\": " + err);
    }

    // 47. settings.ini (forum #62): the text is written as UTF-16LE whatever the size of wchar_t (on Linux a copy of
    // the string's memory was UTF-32 behind the UTF-16 mark, and no setting was ever read back), and the profile
    // functions read every key of it back, Polish letters and a character outside the BMP included. On Linux a
    // file in the old form is still read, so the settings saved by the builds up to v1.0.36 come back once.
    {
        const std::vector<uint8_t> sample = Utf16Le::Encode(L"Aą\U0001F600", true);
        const std::vector<uint8_t> sampleWant = { 0xFF, 0xFE, 0x41, 0x00, 0x05, 0x01, 0x3D, 0xD8, 0x00, 0xDE };
        const bool encodes = sample == sampleWant && Utf16Le::Encode(L"Ok", false) == std::vector<uint8_t>{ 0x4F, 0x00, 0x6B, 0x00 };

        const std::wstring ini = ScratchTestDir() + L"\\settings_test47.ini";
        const std::wstring lastPath = L"/home/u/Zdjęcia żółw \U0001F422";
        const std::wstring text = L"[UI]\r\nDarkMode=1\r\nUiScalePct=150\r\nLastPath=" + lastPath +
                                  L"\r\n\r\n[Updates]\r\nLatestTag=v1.0.36\r\n";
        auto readBack = [&ini, &lastPath](std::wstring& detail) {
            wchar_t path[256] = {};
            wchar_t tag[32] = {};
            GetPrivateProfileStringW(L"UI", L"LastPath", L"", path, static_cast<DWORD>(std::size(path)), ini.c_str());
            GetPrivateProfileStringW(L"Updates", L"LatestTag", L"", tag, static_cast<DWORD>(std::size(tag)), ini.c_str());
            const UINT dark = GetPrivateProfileIntW(L"UI", L"DarkMode", 0, ini.c_str());
            const UINT scale = GetPrivateProfileIntW(L"UI", L"UiScalePct", 100, ini.c_str());
            detail += L" [DarkMode=" + std::to_wstring(dark) + L" UiScalePct=" + std::to_wstring(scale) +
                      L" LastPath=" + path + L" LatestTag=" + tag + L"]";
            return dark == 1 && scale == 150 && lastPath == path && std::wstring(tag) == L"v1.0.36";
        };

        std::wstring detail = L"utf-16:";
        const std::vector<uint8_t> bytes = Utf16Le::Encode(text, true);
        const bool written = PathUtils::WriteFileBytes(ini, bytes.data(), bytes.size());
        const bool utf16ReadBack = written && readBack(detail);

        bool oldLinuxFileRead = true;
#ifndef _WIN32
        {
            // What the released Linux builds wrote: FF FE, then each 4-byte wchar_t as it is in memory
            std::vector<uint8_t> old = { 0xFF, 0xFE };
            for (const wchar_t ch : text) {
                const uint32_t cp = static_cast<uint32_t>(ch);
                for (int b = 0; b < 4; ++b) old.push_back(static_cast<uint8_t>((cp >> (8 * b)) & 0xFFu));
            }
            detail += L" utf-32:";
            oldLinuxFileRead = PathUtils::WriteFileBytes(ini, old.data(), old.size()) && readBack(detail);
        }
#endif
        DeleteFileW(ini.c_str());
        tc.Record(encodes && utf16ReadBack && oldLinuxFileRead, L"Stage16.Test47_SettingsFile_IsUtf16LeOnEverySystem_AndReadsBack",
                  std::wstring(encodes ? L"encoder ok, " : L"encoder WRONG, ") + detail);
    }

    // 48. The navigation tree's menu offers Cut / Copy / Delete (forum #43) for subfolders opened below a drive, a
    // pinned folder or a cloud folder, never for those entries themselves, headers, virtual places or FTP nodes
    {
        auto node = [](const wchar_t* path, int indent, bool header = false, bool drive = false, bool ftp = false) {
            TreeNode n;
            n.path = path;
            n.indent = indent;
            n.isHeader = header;
            n.isDrive = drive;
            n.isFtpNode = ftp;
            return n;
        };
        const std::vector<TreeNode> tree = {
            node(L"", 0, true),                              //  0 the Quick access header
            node(L"C:\\Users\\u\\Desktop", 1),               //  1 a pinned folder
            node(L"C:\\Users\\u\\Desktop\\Notes", 2),        //  2 a folder opened below it
            node(L"C:\\Users\\u\\OneDrive", 0),              //  3 a cloud folder (an entry of its own)
            node(L"C:\\Users\\u\\OneDrive\\Docs", 1),        //  4 a folder below it
            node(L"RECYCLE_BIN", 0),                         //  5
            node(L"THIS_PC", 0, true),                       //  6 the This PC header
            node(L"C:\\", 1, false, true),                   //  7 a drive
            node(L"C:\\Projects", 2),                        //  8
            node(L"C:\\Projects\\old", 3),                   //  9
            node(L"THIS_PC", 1),                             // 10 the FTP group
            node(L"ftp://host/", 2, false, false, true),     // 11 an FTP server
            node(L"\\\\nas", 1),                             // 12 a server (its list of shares)
            node(L"\\\\nas\\public", 2),                     // 13 a share
            node(L"\\\\nas\\public\\photos", 3),             // 14 a folder in it
        };
        const bool want[] = { false, false, true, false, true, false, false, false, true, true, false, false, false, false, true };
        std::wstring got;
        bool ok = true;
        for (size_t i = 0; i < tree.size(); ++i) {
            const bool is = NavTreeNodeIsSubfolder(tree, i);
            got += is ? L'1' : L'0';
            ok = ok && is == want[i];
        }
        ok = ok && !NavTreeNodeIsSubfolder(tree, tree.size());
        tc.Record(ok, L"Stage16.Test48_NavTree_MenuDeletesSubfoldersOnly", L"got " + got);
    }

    // 49. Which places have no Recycle Bin, and why (forum #53): a USB stick or a memory card has none on Windows,
    // but the bin was tried first there, and the question came afterwards blaming the size of 50 MB of folders
    {
        using R = TransferManager::NoRecycleBinReason;
        bool ok = TransferManager::RecycleBinMissingReason(L"\\\\nas01\\public\\a.txt") == R::Network &&
                  TransferManager::RecycleBinMissingReason(L"") == R::None &&
                  TransferManager::RecycleBinMissingReason(L"ftp://host/a.txt") == R::None;
        std::wstring detail;
#ifdef _WIN32
        // Every drive letter of this machine: its type decides
        const DWORD mask = GetLogicalDrives();
        for (int d = 0; d < 26; ++d) {
            if (!(mask & (1u << d))) continue;
            const wchar_t root[4] = { static_cast<wchar_t>(L'A' + d), L':', L'\\', 0 };
            const UINT type = GetDriveTypeW(root);
            const R want = type == DRIVE_REMOTE ? R::Network : type == DRIVE_REMOVABLE ? R::Removable :
                           type == DRIVE_RAMDISK ? R::RamDisk : type == DRIVE_CDROM ? R::Optical : R::None;
            const R got = TransferManager::RecycleBinMissingReason(std::wstring(root) + L"folder\\file.txt");
            detail += std::wstring(1, root[0]) + L"=" + std::to_wstring(static_cast<int>(got)) + L" ";
            ok = ok && got == want && TransferManager::PathHasNoRecycleBin(std::wstring(root) + L"x.txt") == (want != R::None);
        }
        // The switched-off check reads a real drive's settings without failing (the answer is the user's own)
        detail += TransferManager::RecycleBinSwitchedOff(L"C:\\Windows\\notepad.exe") ? L"C: bin off" : L"C: bin on";
#else
        ok = ok && TransferManager::RecycleBinMissingReason(L"/proc/self/status") == R::NoTrashHere &&
             !TransferManager::RecycleBinSwitchedOff(L"/tmp/a.txt");
#endif
        tc.Record(ok, L"Stage16.Test49_RecycleBin_MissingReasonByDriveType", detail);
    }

    // 51. The virtual memory indicator of the status bar (forum #65): amber from 80 %, red from 90 %, one warning per
    // climb past 90 %, and the processes counted per program, because a browser runs as many of them
    {
        using namespace MemoryWatch;
        const bool levels = LevelFor(-1) == 0 && LevelFor(79) == 0 && LevelFor(80) == 1 && LevelFor(89) == 1 &&
                            LevelFor(90) == 2 && LevelFor(100) == 2;
        Warner warner;
        std::wstring seq;
        for (int pct : { 70, 91, 95, 88, 92, 84, 90, -1, 99 }) seq += warner.Step(pct) ? L'W' : L'.';
        const bool warns = (seq == L".W....W..");

        std::vector<ProcessRow> rows(7);
        rows[0].pid = 10; rows[0].exe = L"firefox.exe";              rows[0].bytes = 1000; rows[0].startTicks = 1;
        rows[1].pid = 11; rows[1].exe = L"Firefox.EXE";              rows[1].bytes = 3000; rows[1].startTicks = 2;
        rows[2].pid = 12; rows[2].exe = L"chrome";                   rows[2].bytes = 2500; rows[2].startTicks = 3;
        rows[3].pid = 13; rows[3].exe = L"/usr/lib/firefox/firefox"; rows[3].bytes = 500;  rows[3].startTicks = 4;
        rows[4].pid = 99; rows[4].exe = L"Explorer2.exe";            rows[4].bytes = 9000; rows[4].startTicks = 5;   // this window
        rows[5].pid = 14; rows[5].exe = L"tiny";                     rows[5].bytes = 10;   rows[5].startTicks = 6;
        rows[6].pid = 15; rows[6].exe = L"";                         rows[6].bytes = 50;   rows[6].startTicks = 7;
        const auto g = GroupPrograms(rows, 99, 2);
        const bool grouped = g.size() == 2 && g[0].name == L"firefox" && g[0].bytes == 4500 &&
                             g[0].pids == std::vector<uint32_t>{ 10, 11, 13 } && g[0].startTicks == std::vector<uint64_t>{ 1, 2, 4 } &&
                             g[1].name == L"chrome" && g[1].bytes == 2500 && g[1].pids.size() == 1 &&
                             ProgramName(L"C:\\Program Files\\Mozilla Firefox\\firefox.exe") == L"firefox" && ProgramName(L"a.exe") == L"a";

        // This machine: the usage can be read, this process is listed with its memory, and a process that is gone
        // (or a PID that now belongs to another start) does not count as running
        const Usage u = Query();
        const bool live = u.ok && u.limitBytes > 0 && u.usedBytes <= u.limitBytes && u.Pct() >= 0 && u.Pct() <= 100;
        const auto procs = ListProcesses();
        const uint32_t self = GetCurrentProcessId();
        uint64_t selfTicks = 0, selfBytes = 0;
        for (const auto& r : procs) {
            if (r.pid == self) { selfTicks = r.startTicks; selfBytes = r.bytes; }
        }
        bool alive = ProcessAlive(self, selfTicks) && !ProcessAlive(0x7FFFFFF0u, 0);
#ifdef _WIN32
        alive = alive && selfTicks != 0 && !ProcessAlive(self, selfTicks + 1);
#endif
        const auto top = GroupPrograms(procs, self, 3);
        const bool ok = levels && warns && grouped && live && selfBytes > 0 && alive && !top.empty();
        tc.Record(ok, L"Stage16.Test51_MemoryWatch_LevelsWarningAndProgramsByExecutable",
                  L"levels=" + std::to_wstring(levels) + L" warns=" + seq + L" grouped=" + std::to_wstring(grouped) +
                  L" usage=" + std::to_wstring(u.Pct()) + L"% (" + FileEngine::FormatSizeDetailed(u.usedBytes) + L" / " +
                  FileEngine::FormatSizeDetailed(u.limitBytes) + L") processes=" + std::to_wstring(procs.size()) +
                  L" self=" + FileEngine::FormatSizeDetailed(selfBytes) + L" alive=" + std::to_wstring(alive) +
                  L" top=" + (top.empty() ? std::wstring(L"-") : top[0].name + L" " + FileEngine::FormatSizeDetailed(top[0].bytes)));
    }
}

} // namespace

int RunStageTests(const std::wstring& stageName, const std::wstring& outReportPath) {
    TestCounter tc;
    std::wstring stageLower = PathUtils::ToLower(stageName);

    // Not a stage: the child process of Stage13.Test26
    if (stageLower == L"pdf-exit-child") {
        return RunPdfExitChild(outReportPath);
    }

    // The report is written when the run is over. Until then the file says so, so that a run that never
    // finished cannot be mistaken for the previous, complete one.
    if (!outReportPath.empty()) {
        const std::string unfinished = PathUtils::WideToUtf8(
            L"SELF-TEST RUN NOT FINISHED (" + stageName + L"). If this is all the report says after the program has ended, "
            L"a test took the program down; " + outReportPath + L".crash.txt says where.\r\n");
        PathUtils::WriteFileBytes(outReportPath, unfinished.data(), unfinished.size());
    }

    if (stageLower == L"100x" || stageLower == L"stress" || stageLower == L"stage11") {
        ULONGLONG t0 = GetTickCount64();
        int passesCompleted = 0;
        for (int pass = 1; pass <= 100; ++pass) {
            tc.quietPass = (pass < 100); // log any failure on any pass, and log full 50 test lines on pass 100
            int beforeFailed = tc.failed;
            RunStage1Tests(tc);
            RunStage2Tests(tc);
            RunStage3Tests(tc);
            RunStage4Tests(tc);
            RunStage5Tests(tc);
            RunStage6Tests(tc);
            RunStage7Tests(tc);
            RunStage8Tests(tc);
            RunStage9Tests(tc);
            RunStage10Tests(tc);
            if (tc.failed == beforeFailed) {
                ++passesCompleted;
            }
        }
        ULONGLONG elapsedMs = GetTickCount64() - t0;
        wchar_t summary[384] = {};
        swprintf_s(summary,
            L"=== 100x DEEP STRESS TEST SUMMARY: %d/100 PASSES (%d PASSED, %d FAILED) in %llu ms ===\r\n",
            passesCompleted, tc.passed, tc.failed, elapsedMs);
        tc.log += summary;

        if (!outReportPath.empty()) {
            std::string u8 = PathUtils::WideToUtf8(tc.log);
            PathUtils::WriteFileBytes(outReportPath, u8.data(), u8.size());
        }
        return (tc.failed == 0 && passesCompleted == 100 && tc.passed >= 5000) ? 0 : 1;
    }

    if (stageLower == L"1" || stageLower == L"stage1" || stageLower == L"all") {
        RunStage1Tests(tc);
    }
    if (stageLower == L"2" || stageLower == L"stage2" || stageLower == L"all") {
        RunStage2Tests(tc);
    }
    if (stageLower == L"3" || stageLower == L"stage3" || stageLower == L"all") {
        RunStage3Tests(tc);
    }
    if (stageLower == L"4" || stageLower == L"stage4" || stageLower == L"all") {
        RunStage4Tests(tc);
    }
    if (stageLower == L"5" || stageLower == L"stage5" || stageLower == L"all") {
        RunStage5Tests(tc);
    }
    if (stageLower == L"6" || stageLower == L"stage6" || stageLower == L"all") {
        RunStage6Tests(tc);
    }
    if (stageLower == L"7" || stageLower == L"stage7" || stageLower == L"all") {
        RunStage7Tests(tc);
    }
    if (stageLower == L"8" || stageLower == L"stage8" || stageLower == L"all") {
        RunStage8Tests(tc);
    }
    if (stageLower == L"9" || stageLower == L"stage9" || stageLower == L"all") {
        RunStage9Tests(tc);
    }
    if (stageLower == L"10" || stageLower == L"stage10" || stageLower == L"all") {
        RunStage10Tests(tc);
    }
    if (stageLower == L"12" || stageLower == L"stage12" || stageLower == L"pdf" || stageLower == L"all") {
        RunStage12Tests(tc);
    }
    if (stageLower == L"12" || stageLower == L"stage12" || stageLower == L"vcs" || stageLower == L"all") {
        RunVcsTests(tc);
    }
    if (stageLower == L"13" || stageLower == L"stage13" || stageLower == L"transfers" || stageLower == L"all") {
        RunStage13Tests(tc);
    }
    if (stageLower == L"14" || stageLower == L"stage14" || stageLower == L"formats" || stageLower == L"all") {
        RunStage14Tests(tc);
    }
    if (stageLower == L"16" || stageLower == L"stage16" || stageLower == L"ui" || stageLower == L"all") {
        RunStage16Tests(tc);
    }
    // Stage 15: the format readers, one file per family; "15.3d", "15.eda", "15.images", "15.docs" (both
    // document files, or "15.docs.office" / "15.docs.system" alone) and "15.archives" run one family alone
    const bool stage15 = (stageLower == L"15" || stageLower == L"stage15" || stageLower == L"formats" || stageLower == L"all");
    if (stage15 || stageLower == L"15.3d") RunFormatTests3D(tc);
    if (stage15 || stageLower == L"15.eda") RunFormatTestsEda(tc);
    if (stage15 || stageLower == L"15.images") RunFormatTestsImages(tc);
    if (stage15 || stageLower == L"15.docs" || stageLower == L"15.docs.office") RunFormatTestsDocs(tc);
    if (stage15 || stageLower == L"15.docs" || stageLower == L"15.docs.system") RunFormatTestsDocsSystem(tc);
    if (stage15 || stageLower == L"15.archives") RunFormatTestsArchives(tc);
    if (stage15 || stageLower == L"15.media") RunFormatTestsMedia(tc);

    // Run from a release package, the program has no testdata folder beside it, and every test that reads one of its
    // sample files fails. Say so at both ends of the report: a run like that once showed 217 failures and nothing else
    // wrong. (The last line stays the summary, which CI shows.)
    if (tc.failed > 0) {
        const DWORD tdAttr = GetFileAttributesW(GetTestDataDir().c_str());
        if (tdAttr == INVALID_FILE_ATTRIBUTES || !(tdAttr & FILE_ATTRIBUTE_DIRECTORY)) {
            wchar_t cwd[MAX_PATH] = {};
            GetCurrentDirectoryW(MAX_PATH, cwd);
            auto shown = [](std::wstring p) {
                if (!p.empty() && p[0] == L'/') std::replace(p.begin(), p.end(), L'\\', L'/');
                return p;
            };
            tc.log = L"[NOTE] No testdata folder (looked for " + shown(GetExeDir() + L"\\testdata") + L" and " +
                     shown(std::wstring(cwd) + L"\\testdata") + L"): every test that reads one of the repository's sample "
                     L"files fails without it, and the release packages do not include it. To run them, start the "
                     L"self-test with a copy of the repository as the current folder "
                     L"(https://github.com/openshwprojects/Explorer2).\r\n" + tc.log;
            tc.log += L"[NOTE] No testdata folder (see the first line): the tests that read a sample file failed for that reason.\r\n";
        }
    }

    wchar_t summary[256] = {};
    swprintf_s(summary, L"=== SELF-TEST SUMMARY (%s): %d PASSED, %d FAILED ===\r\n",
        stageName.c_str(), tc.passed, tc.failed);
    tc.log += summary;

    if (!outReportPath.empty()) {
        std::string u8 = PathUtils::WideToUtf8(tc.log);
        PathUtils::WriteFileBytes(outReportPath, u8.data(), u8.size());
    }
    return (tc.failed == 0 && tc.passed > 0) ? 0 : 1;
}

// ============================================================================
// Robustness diagnostics: run the file readers on a list of files (see SelfTestSuite.h)
// ============================================================================
namespace {

HANDLE g_inspectOut = INVALID_HANDLE_VALUE;
volatile LONG g_inspectIndex = -1;
const char* volatile g_inspectReader = "";
std::atomic<ULONGLONG> g_inspectStepStart{ 0 };

void InspectWrite(const char* text, int len) {
    if (len <= 0) return;
    DWORD written = 0;
    WriteFile(g_inspectOut, text, static_cast<DWORD>(len), &written, nullptr);
    FlushFileBuffers(g_inspectOut);
}

// Records where the process died and ends it at once, without Windows Error Reporting getting involved
LONG WINAPI InspectCrashFilter(EXCEPTION_POINTERS* ep) {
    const DWORD code = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionCode : 0;
    const ULONG_PTR addr = (ep && ep->ExceptionRecord) ? reinterpret_cast<ULONG_PTR>(ep->ExceptionRecord->ExceptionAddress) : 0;
    char moduleName[64] = "?";
    ULONG_PTR offset = 0;
    HMODULE mod = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(addr), &mod) && mod) {
        offset = addr - reinterpret_cast<ULONG_PTR>(mod);
        wchar_t path[MAX_PATH] = {};
        GetModuleFileNameW(mod, path, MAX_PATH);
        const wchar_t* leaf = wcsrchr(path, L'\\');
        WideCharToMultiByte(CP_UTF8, 0, leaf ? leaf + 1 : path, -1, moduleName, sizeof(moduleName) - 1, nullptr, nullptr);
    }
    char line[224] = {};
    const int n = sprintf_s(line, "X\t%ld\t%s\t%08lX\t%s\t%llX\n", static_cast<long>(g_inspectIndex), g_inspectReader,
                            code, moduleName, static_cast<unsigned long long>(offset));
    InspectWrite(line, n);
    TerminateProcess(GetCurrentProcess(), 3);
    return EXCEPTION_EXECUTE_HANDLER;
}

#ifndef _WIN32
char g_posixInspectAltStack[64 * 1024];

void InspectPosixCrashHandler(int sig, siginfo_t*, void* context) {
    const int fd = Compat::FdOf(g_inspectOut);
    uintptr_t pc = 0;
#if defined(__x86_64__) && defined(REG_RIP)
    pc = static_cast<uintptr_t>(static_cast<ucontext_t*>(context)->uc_mcontext.gregs[REG_RIP]);
#elif defined(__i386__) && defined(REG_EIP)
    pc = static_cast<uintptr_t>(static_cast<ucontext_t*>(context)->uc_mcontext.gregs[REG_EIP]);
#elif defined(__aarch64__)
    pc = static_cast<uintptr_t>(static_cast<ucontext_t*>(context)->uc_mcontext.pc);
#else
    (void)context;
#endif
    const char* sigName = (sig == SIGSEGV) ? "SIGSEGV" : (sig == SIGBUS) ? "SIGBUS" :
                          (sig == SIGFPE) ? "SIGFPE" : (sig == SIGILL) ? "SIGILL" :
                          (sig == SIGABRT) ? "SIGABRT" : "SIGNAL";
    const char* modName = "?";
    uintptr_t offset = pc;
    Dl_info where{};
    if (pc && ::dladdr(reinterpret_cast<void*>(pc), &where) && where.dli_fname && *where.dli_fname) {
        const char* base = where.dli_fname;
        for (const char* p = where.dli_fname; *p; ++p) {
            if (*p == '/') base = p + 1;
        }
        modName = base;
        offset = pc - reinterpret_cast<uintptr_t>(where.dli_fbase);
    }

    // Async-signal-safe formatting (avoids non-signal-safe snprintf / stdio / locale / heap locks)
    char buf[384];
    size_t pos = 0;
    auto putCh = [&](char c) {
        if (pos + 1 < sizeof(buf)) buf[pos++] = c;
    };
    auto putStr = [&](const char* s) {
        if (!s) return;
        while (*s && pos + 1 < sizeof(buf)) buf[pos++] = *s++;
    };
    auto putSignedDec = [&](long v) {
        unsigned long u = 0;
        if (v < 0) {
            putCh('-');
            u = static_cast<unsigned long>(-(v + 1)) + 1ul;
        } else {
            u = static_cast<unsigned long>(v);
        }
        char tmp[32];
        int n = 0;
        do {
            tmp[n++] = static_cast<char>('0' + (u % 10ul));
            u /= 10ul;
        } while (u > 0 && n < 30);
        while (n > 0) putCh(tmp[--n]);
    };
    auto putHex = [&](unsigned long long v) {
        static const char kHex[] = "0123456789ABCDEF";
        char tmp[24];
        int n = 0;
        do {
            tmp[n++] = kHex[v & 0xFu];
            v >>= 4;
        } while (v > 0 && n < 20);
        while (n > 0) putCh(tmp[--n]);
    };

    putStr("X\t");
    putSignedDec(static_cast<long>(g_inspectIndex));
    putCh('\t');
    putStr(g_inspectReader ? g_inspectReader : "");
    putCh('\t');
    putStr(sigName);
    putCh('\t');
    putStr(modName);
    putCh('\t');
    putHex(static_cast<unsigned long long>(offset));
    putCh('\n');

    if (fd >= 0 && pos > 0) {
        const ssize_t wr = ::write(fd, buf, pos);
        (void)wr;
    }
    ::_exit(3);
}

void InstallPosixInspectHandlers() {
    stack_t alt{};
    alt.ss_sp = g_posixInspectAltStack;
    alt.ss_size = sizeof(g_posixInspectAltStack);
    ::sigaltstack(&alt, nullptr);
    struct sigaction sa{};
    sa.sa_sigaction = InspectPosixCrashHandler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    for (int sig : { SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT, SIGTRAP }) {
        ::sigaction(sig, &sa, nullptr);
    }
}
#endif

} // namespace

namespace {
using ReaderInspect::InspectText;
} // namespace

int InspectFiles(const std::wstring& listFile, const std::wstring& resultFile) {
    std::vector<std::wstring> paths;
    if (!ReaderInspect::ReadPathList(listFile, paths)) return 2;

    g_inspectOut = CreateFileW(resultFile.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (g_inspectOut == INVALID_HANDLE_VALUE) return 2;
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    SetUnhandledExceptionFilter(InspectCrashFilter);
#ifndef _WIN32
    InstallPosixInspectHandlers();
#endif

    // A reader that never returns is a fault too: note it and end the process so the driver can go on
    std::atomic<bool> finished{ false };
    std::thread watchdog([&finished]() {
        while (!finished.load()) {
            Sleep(250);
            const ULONGLONG started = g_inspectStepStart.load();
            if (started != 0 && GetTickCount64() - started > 20000) {
                char line[128] = {};
                const int n = sprintf_s(line, "H\t%ld\t%s\n", static_cast<long>(g_inspectIndex), g_inspectReader);
                InspectWrite(line, n);
                TerminateProcess(GetCurrentProcess(), 4);
            }
        }
    });

    for (size_t i = 0; i < paths.size(); ++i) {
        const std::wstring& path = paths[i];
        const std::wstring ext = PathUtils::GetExtension(path);
        bool anyReader = false;

        std::string summary;        // what the reader made of the file (the "S" line)
        auto step = [&](const char* reader, const std::function<bool()>& run) {
            anyReader = true;
            summary.clear();
            g_inspectIndex = static_cast<LONG>(i);
            g_inspectReader = reader;
            char line[512] = {};
            InspectWrite(line, sprintf_s(line, "B\t%zu\t%s\n", i, reader));
            const ULONGLONG started = GetTickCount64();
            g_inspectStepStart.store(started);
            bool accepted = false;
            std::string thrown;
            bool didThrow = false;
            const uint64_t stoppedBefore = ReaderGuard::StoppedCount();
            try {
                accepted = run();
            } catch (const std::exception& e) {
                didThrow = true;
                thrown = e.what();
            } catch (...) {
                didThrow = true;
                thrown = "unknown C++ exception";
            }
            // An exception that the reader's own safety net stopped is still a fault of the reader
            if (!didThrow && ReaderGuard::StoppedCount() != stoppedBefore) {
                didThrow = true;
                thrown = ReaderGuard::LastMessage();
            }
            g_inspectStepStart.store(0);
            if (didThrow) {
                if (thrown.size() > 300) thrown.resize(300);
                InspectWrite(line, sprintf_s(line, "T\t%zu\t%s\t%s\n", i, reader, thrown.c_str()));
            } else {
                InspectWrite(line, sprintf_s(line, "E\t%zu\t%s\t%d\t%llu\n", i, reader, accepted ? 1 : 0,
                                             static_cast<unsigned long long>(GetTickCount64() - started)));
                if (!summary.empty()) {
                    const std::string s = ReaderInspect::SummaryLine(i, reader, summary);
                    InspectWrite(s.data(), static_cast<int>(s.size()));
                }
            }
        };

        // Self-check of this diagnostic itself: a "reader" that crashes, throws or hangs on purpose
        if (ReaderInspect::IsSelfCheckFile(path)) {
            step("selfcheck", [&]() { return ReaderInspect::RunSelfCheckReader(path); });
            continue;
        }

        // The readers of every family run here (ReaderInspect.h, shared with the Linux runner); PDF, which uses
        // Windows' own renderer, runs at its place in the order: after the document readers
        ReaderInspect::RunReaders(path, i, summary, step, [&]() {
            if (PdfViewer::IsPdfExtension(ext)) {
                step("pdf", [&]() {
                    PdfDocumentSummary pdf;
                    const bool ok = PdfViewer::InspectPdfFile(path, pdf) && pdf.valid;
                    char b[160] = {};
                    sprintf_s(b, "%s %s | %u pages, %zu text characters | ", InspectText(pdf.format).c_str(), InspectText(pdf.pdfVersion).c_str(), pdf.pageCount, pdf.allExtractedText.size());
                    summary = b + InspectText(pdf.allExtractedText, 80);
                    return ok;
                });
            }
        });
        if (!anyReader) {
            char line[64] = {};
            InspectWrite(line, sprintf_s(line, "N\t%zu\n", i));
        }
    }

    InspectWrite("D\n", 2);
    finished.store(true);
    watchdog.join();
    CloseHandle(g_inspectOut);
    g_inspectOut = INVALID_HANDLE_VALUE;
    return 0;
}

} // namespace Explorer2::SelfTestSuite
