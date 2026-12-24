#include "ImageCache.h"
#include "ThreadUtils.h"
#include "ImageFormatLoader.h"
#include "ImageOrientation.h"
#include "ArchiveExplorer.h"
#include "FtpClient.h"
#include "RepoBrowser.h"
#include "ShellMenuEmulator.h"
#include "PathUtils.h"
#include <wrl/client.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <commctrl.h>
#include <commoncontrols.h>
#include <algorithm>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "gdi32.lib")

using Microsoft::WRL::ComPtr;

namespace Explorer2 {

constexpr size_t kMaxCachedThumbnails = 600;
constexpr size_t kMaxCachedFullImages = 6;

ImageCache::ImageCache() = default;

ImageCache::~ImageCache() {
    Shutdown();
}

void ImageCache::Initialize(HWND notifyHwnd) {
    m_notifyHwnd = notifyHwnd;
    m_running = true;
    m_transforms->wanted = true;

    unsigned int hwThreads = std::thread::hardware_concurrency();
    unsigned int numThumbWorkers = std::max(2u, std::min(8u, hwThreads > 1 ? hwThreads - 1 : 2u));

    for (unsigned int i = 0; i < numThumbWorkers; ++i) {
        m_thumbThreads.emplace_back(&ImageCache::ThumbWorkerLoop, this);
    }

    m_fullImgThread = std::thread(&ImageCache::FullImageWorkerLoop, this);
    m_iconThread = std::thread(&ImageCache::IconWorkerLoop, this);
}

void ImageCache::Shutdown() {
    m_transforms->wanted = false;   // a rotation or resize under way finishes its current file and stops
    if (m_running.exchange(false)) {
        // Each queue's mutex is taken before its wake-up: a worker that has just found nothing to do and is
        // about to wait would otherwise miss the wake-up and wait for ever
        { std::lock_guard<std::mutex> lock(m_thumbQueueMutex); }
        m_thumbQueueCv.notify_all();
        { std::lock_guard<std::mutex> lock(m_fullImgMutex); }
        m_fullImgCv.notify_all();
        { std::lock_guard<std::mutex> lock(m_iconMutex); }
        m_iconCv.notify_all();

        // The workers call into the shell (thumbnails, icons): see JoinServingCom
        for (auto& t : m_thumbThreads) {
            JoinServingCom(t);
        }
        m_thumbThreads.clear();
        JoinServingCom(m_fullImgThread);
        JoinServingCom(m_iconThread);
    }
    DiscardDeviceResources();
}

void ImageCache::DiscardDeviceResources() {
    {
        std::lock_guard<std::mutex> lock(m_thumbCacheMutex);
        for (auto& kv : m_thumbBitmaps) {
            if (kv.second) kv.second->Release();
        }
        m_thumbBitmaps.clear();
        m_thumbLruOrder.clear();
        m_inFlightThumb.clear();
    }
    {
        std::lock_guard<std::mutex> lock(m_fullImgMutex);
        for (auto& kv : m_fullImgBitmaps) {
            if (kv.second) kv.second->Release();
        }
        m_fullImgBitmaps.clear();
        m_fullImgLru.clear();
        m_fullImgInFlight.clear();
    }
    for (auto& pages : m_iconPages) {
        for (auto& page : pages) {
            if (page.texture) page.texture->Release();
        }
        pages.clear();
    }
    m_sysIcons.clear();
}

void ImageCache::BumpViewportGeneration() {
    uint64_t newGen = m_generation.fetch_add(1, std::memory_order_relaxed) + 1;
    std::lock_guard<std::mutex> qLock(m_thumbQueueMutex);
    if (!m_thumbQueue.empty()) {
        std::lock_guard<std::mutex> cLock(m_thumbCacheMutex);
        for (const auto& req : m_thumbQueue) {
            if (req.generation + 1 < newGen) {
                if (req.isFolderPreview) m_inFlightFolderPreview.erase(req.normKey);
                else m_inFlightThumb.erase(req.path);
            }
        }
        m_thumbQueue.erase(
            std::remove_if(m_thumbQueue.begin(), m_thumbQueue.end(),
                           [newGen](const ThumbRequest& r) { return r.generation + 1 < newGen; }),
            m_thumbQueue.end());
    }
}

// A control character no file name holds stands between the path and the page's number
static constexpr wchar_t kPageMark = L'\x1';

std::wstring ImageCache::PagePath(const std::wstring& path, uint32_t page) {
    return page == 0 ? path : path + kPageMark + std::to_wstring(page);
}

bool ImageCache::DecodeImageFromDiskZeroLock(
    IWICImagingFactory* wicFactory,
    const std::wstring& pagePath,
    uint32_t maxDimension,
    RawImageBuffer& outBuf)
{
    outBuf = {};
    if (!wicFactory || pagePath.empty()) {
        outBuf.failed = true;
        return false;
    }
    const size_t mark = pagePath.rfind(kPageMark);
    const std::wstring path = pagePath.substr(0, mark);
    const uint32_t page = mark == std::wstring::npos ? 0u : static_cast<uint32_t>(std::wcstoul(pagePath.c_str() + mark + 1, nullptr, 10));

    std::vector<uint8_t> fileBytes;
    DWORD bytesRead = 0;

    // Open with full sharing (READ | WRITE | DELETE), copy compressed bytes into RAM,
    // and CLOSE THE FILE HANDLE IMMEDIATELY before decoding!
    HANDLE hFile = CreateFileW(
        path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_SEQUENTIAL_SCAN,
        nullptr);

    if (hFile != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER fileSize = {};
        if (!GetFileSizeEx(hFile, &fileSize) || fileSize.QuadPart <= 0 || fileSize.QuadPart > (256LL * 1024 * 1024)) {
            CloseHandle(hFile);
            outBuf.failed = true;
            return false;
        }

        fileBytes.resize(static_cast<size_t>(fileSize.QuadPart));
        BOOL readOk = ReadFile(hFile, fileBytes.data(), static_cast<DWORD>(fileBytes.size()), &bytesRead, nullptr);
        CloseHandle(hFile);

        if (!readOk || bytesRead == 0) {
            outBuf.failed = true;
            return false;
        }
    } else if (FtpClient::IsFtpPath(path) || RepoBrowser::IsRepoUrl(path)) {
        std::wstring tempFile;
        const bool fetched = FtpClient::IsFtpPath(path) ? FtpClient::DownloadFtpFileToTempCache(path, tempFile)
                                                         : RepoBrowser::FetchFileToTemp(path, tempFile);
        if (!fetched || tempFile.empty() ||
            !PathUtils::ReadFileBytes(tempFile, 256ULL * 1024 * 1024, fileBytes) || fileBytes.empty()) {
            outBuf.failed = true;
            return false;
        }
        bytesRead = static_cast<DWORD>(fileBytes.size());
    } else {
        // Support virtual paths inside archives (e.g. C:\...\photos.rar\photo.png)
        std::wstring arcFile, innerEntry;
        if (!ArchiveExplorer::SplitVirtualArchivePath(path, arcFile, innerEntry) || innerEntry.empty()) {
            outBuf.failed = true;
            return false;
        }

        if (ArchiveExplorer::ExtractSingleEntryToMemory(arcFile, innerEntry, fileBytes) && !fileBytes.empty()) {
            bytesRead = static_cast<DWORD>(fileBytes.size());
        } else {
            std::wstring tempFile;
            if (!ArchiveExplorer::ExtractSingleEntryToTempFile(arcFile, innerEntry, tempFile) || tempFile.empty()) {
                outBuf.failed = true;
                return false;
            }
            if (!PathUtils::ReadFileBytes(tempFile, 256ULL * 1024 * 1024, fileBytes) || fileBytes.empty()) {
                outBuf.failed = true;
                return false;
            }
            bytesRead = static_cast<DWORD>(fileBytes.size());
        }
    }

    std::wstring extLower = PathUtils::GetExtension(path);
    if (ImageFormatLoader::IsExtendedImageExtension(extLower)) {
        ExtendedImageInfo extInfo;
        if (ImageFormatLoader::DecodeImagePage(fileBytes.data(), bytesRead, extLower, page, maxDimension, extInfo, outBuf.pages) && extInfo.valid) {
            outBuf.width = extInfo.width;
            outBuf.height = extInfo.height;
            outBuf.origWidth = extInfo.origWidth;
            outBuf.origHeight = extInfo.origHeight;
            outBuf.bgraPixels = std::move(extInfo.bgraPixels);
            outBuf.failed = false;
            return true;
        }
    }
    if (page > 0) {
        outBuf.failed = true;
        return false;
    }

    ComPtr<IWICStream> stream;
    if (FAILED(wicFactory->CreateStream(&stream)) || !stream) {
        outBuf.failed = true;
        return false;
    }

    if (FAILED(stream->InitializeFromMemory(fileBytes.data(), bytesRead))) {
        outBuf.failed = true;
        return false;
    }

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wicFactory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) || !decoder) {
        outBuf.failed = true;
        return false;
    }

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) {
        outBuf.failed = true;
        return false;
    }

    UINT origW = 0, origH = 0;
    frame->GetSize(&origW, &origH);
    if (origW == 0 || origH == 0) {
        outBuf.failed = true;
        return false;
    }

    outBuf.origWidth = origW;
    outBuf.origHeight = origH;

    UINT targetW = origW;
    UINT targetH = origH;
    if (maxDimension > 0 && (origW > maxDimension || origH > maxDimension)) {
        if (origW >= origH) {
            targetW = maxDimension;
            targetH = std::max(1u, static_cast<UINT>((static_cast<uint64_t>(origH) * maxDimension) / origW));
        } else {
            targetH = maxDimension;
            targetW = std::max(1u, static_cast<UINT>((static_cast<uint64_t>(origW) * maxDimension) / origH));
        }
    }

    IWICBitmapSource* sourceToConvert = frame.Get();
    ComPtr<IWICBitmapScaler> scaler;

    if (targetW != origW || targetH != origH) {
        if (SUCCEEDED(wicFactory->CreateBitmapScaler(&scaler)) && scaler) {
            WICBitmapInterpolationMode interp = (maxDimension <= 300)
                ? WICBitmapInterpolationModeLinear
                : WICBitmapInterpolationModeFant;
            if (SUCCEEDED(scaler->Initialize(frame.Get(), targetW, targetH, interp))) {
                sourceToConvert = scaler.Get();
            }
        }
    }

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(wicFactory->CreateFormatConverter(&converter)) || !converter) {
        outBuf.failed = true;
        return false;
    }

    if (FAILED(converter->Initialize(
            sourceToConvert,
            GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone,
            nullptr,
            0.0,
            WICBitmapPaletteTypeMedianCut))) {
        outBuf.failed = true;
        return false;
    }

    outBuf.width = targetW;
    outBuf.height = targetH;
    UINT stride = targetW * 4;
    UINT bufSize = stride * targetH;
    outBuf.bgraPixels.resize(bufSize);

    if (FAILED(converter->CopyPixels(nullptr, stride, bufSize, outBuf.bgraPixels.data()))) {
        outBuf.bgraPixels.clear();
        outBuf.failed = true;
        return false;
    }

    // A photo that is stored turned (EXIF orientation: phones store what the sensor saw and note how the phone was
    // held) is shown upright, as Windows and the phone itself show it. The sizes reported are the upright ones.
    const int storedTurn = ShellMenuEmulator::ReadExifOrientation(frame.Get());
    if (storedTurn != ImageTurn::kNone) {
        ImageTurn::TurnPixels(storedTurn, outBuf.width, outBuf.height, outBuf.bgraPixels);
        if (ImageTurn::SwapsSides(storedTurn)) std::swap(outBuf.origWidth, outBuf.origHeight);
    }

    return true;
}

bool ImageCache::DecodeShellThumbnail(
    const std::wstring& path,
    uint32_t maxDimension,
    RawImageBuffer& outBuf)
{
    outBuf = {};
    if (FtpClient::IsFtpPath(path) || RepoBrowser::IsRepoUrl(path)) {
        outBuf.failed = true;
        return false;
    }
    std::wstring effectivePath = path;
    if (GetFileAttributesW(effectivePath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        std::wstring arcFile, innerEntry;
        if (ArchiveExplorer::SplitVirtualArchivePath(path, arcFile, innerEntry) && !innerEntry.empty()) {
            std::wstring tempFile;
            if (ArchiveExplorer::ExtractSingleEntryToTempFile(arcFile, innerEntry, tempFile) && !tempFile.empty()) {
                effectivePath = tempFile;
            }
        }
    }
    ComPtr<IShellItemImageFactory> imgFactory;
    if (FAILED(SHCreateItemFromParsingName(effectivePath.c_str(), nullptr, IID_PPV_ARGS(&imgFactory))) || !imgFactory) {
        outBuf.failed = true;
        return false;
    }

    SIZE sz = { static_cast<LONG>(maxDimension), static_cast<LONG>(maxDimension) };
    HBITMAP hbm = nullptr;
    if (FAILED(imgFactory->GetImage(sz, SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK, &hbm)) || !hbm) {
        outBuf.failed = true;
        return false;
    }

    BITMAP bm = {};
    GetObjectW(hbm, sizeof(bm), &bm);
    if (bm.bmWidth <= 0 || bm.bmHeight <= 0) {
        DeleteObject(hbm);
        outBuf.failed = true;
        return false;
    }

    int w = bm.bmWidth;
    int h = bm.bmHeight;
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h; // Top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    outBuf.width = static_cast<uint32_t>(w);
    outBuf.height = static_cast<uint32_t>(h);
    outBuf.origWidth = outBuf.width;
    outBuf.origHeight = outBuf.height;
    outBuf.bgraPixels.resize(static_cast<size_t>(w * h * 4));

    HDC hdc = GetDC(nullptr);
    GetDIBits(hdc, hbm, 0, h, outBuf.bgraPixels.data(), &bmi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, hdc);
    DeleteObject(hbm);

    // Ensure opaque alpha if shell thumbnail returned 0 alpha channel
    for (size_t i = 0; i < outBuf.bgraPixels.size(); i += 4) {
        outBuf.bgraPixels[i + 3] = 255;
    }
    return true;
}

void ImageCache::ThumbWorkerLoop() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    ComPtr<IWICImagingFactory> wicFactory;
    CoCreateInstance(
        CLSID_WICImagingFactory,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&wicFactory));

    while (m_running) {
        ThumbRequest req;
        {
            std::unique_lock<std::mutex> lock(m_thumbQueueMutex);
            m_thumbQueueCv.wait(lock, [this]() { return !m_running || !m_thumbQueue.empty(); });
            if (!m_running) break;

            req = std::move(m_thumbQueue.back());
            m_thumbQueue.pop_back();
        }

        uint64_t curGen = m_generation.load(std::memory_order_relaxed);
        if (req.generation + 2 < curGen) {
            std::lock_guard<std::mutex> cLock(m_thumbCacheMutex);
            if (req.isFolderPreview) m_inFlightFolderPreview.erase(req.normKey);
            else m_inFlightThumb.erase(req.path);
            continue;
        }

        if (req.isFolderPreview) {
            FolderPreviewData prevData;
            prevData.ready = true;

            std::vector<FolderPreviewItem> mediaItems;
            std::vector<FolderPreviewItem> fileItems;
            std::vector<FolderPreviewItem> subDirItems;

            auto scanDirForPreview = [&](const std::wstring& dirToScan, bool countTotal, bool allowSubDirs) {
                std::wstring prefix = PathUtils::EnsureTrailingSlash(dirToScan);
                std::wstring pattern = prefix + L"*";
                WIN32_FIND_DATAW ffd;
                HANDLE hFind = FindFirstFileExW(
                    pattern.c_str(),
                    FindExInfoBasic,
                    &ffd,
                    FindExSearchNameMatch,
                    nullptr,
                    FIND_FIRST_EX_LARGE_FETCH);
                if (hFind == INVALID_HANDLE_VALUE) {
                    std::wstring arcFile, innerDir;
                    if (ArchiveExplorer::SplitVirtualArchivePath(dirToScan, arcFile, innerDir)) {
                        std::vector<ArchiveItemEntry> arcChildren;
                        if (ArchiveExplorer::EnumerateArchiveFolder(arcFile, innerDir, arcChildren)) {
                            for (const auto& ac : arcChildren) {
                                if (countTotal) ++prevData.totalCount;
                                if (ac.isDirectory) {
                                    if (allowSubDirs && subDirItems.size() < 4) {
                                        FolderPreviewItem fp;
                                        fp.name = ac.name;
                                        fp.fullPath = prefix + ac.name;
                                        fp.isDirectory = true;
                                        subDirItems.push_back(std::move(fp));
                                    }
                                } else {
                                    std::wstring ext = PathUtils::GetExtension(ac.name);
                                    bool isImg = IsImageExtension(ext);
                                    bool isVid = !isImg && IsVideoExtension(ext);
                                    if ((isImg || isVid) && mediaItems.size() < 4) {
                                        FolderPreviewItem fp;
                                        fp.name = ac.name;
                                        fp.fullPath = prefix + ac.name;
                                        fp.ext = std::move(ext);
                                        fp.isImage = isImg;
                                        fp.isVideo = isVid;
                                        mediaItems.push_back(std::move(fp));
                                    } else if (!isImg && !isVid && fileItems.size() < 4) {
                                        FolderPreviewItem fp;
                                        fp.name = ac.name;
                                        fp.fullPath = prefix + ac.name;
                                        fp.ext = std::move(ext);
                                        fileItems.push_back(std::move(fp));
                                    }
                                }
                            }
                        }
                    }
                    return;
                }

                int scanned = 0;
                do {
                    const wchar_t* name = ffd.cFileName;
                    if (name[0] == L'.' && (name[1] == L'\0' || (name[1] == L'.' && name[2] == L'\0'))) continue;
                    if (ffd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) continue;
                    if (_wcsicmp(name, L"desktop.ini") == 0 || _wcsicmp(name, L"thumbs.db") == 0) continue;

                    if (countTotal) ++prevData.totalCount;
                    ++scanned;

                    bool isDir = (ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                    if (isDir) {
                        if (allowSubDirs && subDirItems.size() < 4) {
                            FolderPreviewItem fp;
                            fp.name = name;
                            fp.fullPath = prefix + name;
                            fp.isDirectory = true;
                            subDirItems.push_back(std::move(fp));
                        }
                    } else {
                        const wchar_t* dot = wcsrchr(name, L'.');
                        std::wstring ext = dot ? PathUtils::ToLower(dot) : L"";
                        bool isImg = IsImageExtension(ext);
                        bool isVid = !isImg && IsVideoExtension(ext);
                        if ((isImg || isVid) && mediaItems.size() < 4) {
                            FolderPreviewItem fp;
                            fp.name = name;
                            fp.fullPath = prefix + name;
                            fp.ext = std::move(ext);
                            fp.isImage = isImg;
                            fp.isVideo = isVid;
                            mediaItems.push_back(std::move(fp));
                        } else if (!isImg && !isVid && fileItems.size() < 4) {
                            FolderPreviewItem fp;
                            fp.name = name;
                            fp.fullPath = prefix + name;
                            fp.ext = std::move(ext);
                            fileItems.push_back(std::move(fp));
                        }
                    }
                } while (scanned < 120 && FindNextFileW(hFind, &ffd));
                FindClose(hFind);
            };

            scanDirForPreview(req.path, true, true);

            // If fewer than 4 images in root, peek 1 level into the first 2 subfolders for images!
            for (size_t s = 0; s < subDirItems.size() && s < 2 && mediaItems.size() < 4; ++s) {
                scanDirForPreview(subDirItems[s].fullPath, false, false);
            }

            for (auto& m : mediaItems) {
                if (prevData.items.size() < 4) prevData.items.push_back(std::move(m));
            }
            for (auto& f : fileItems) {
                if (prevData.items.size() < 4) prevData.items.push_back(std::move(f));
            }
            for (auto& d : subDirItems) {
                if (prevData.items.size() < 4) prevData.items.push_back(std::move(d));
            }

            {
                std::lock_guard<std::mutex> cLock(m_thumbCacheMutex);
                m_inFlightFolderPreview.erase(req.normKey);
                m_folderPreviewCache[req.normKey] = std::move(prevData);
            }
            if (m_notifyHwnd && !m_thumbNotifyPending.exchange(true, std::memory_order_relaxed)) {
                PostMessageW(m_notifyHwnd, WM_APP_THUMB_READY, 0, 0);
            }
            continue;
        }

        RawImageBuffer decoded;
        const wchar_t* dot = wcsrchr(req.path.c_str(), L'.');
        std::wstring ext = dot ? PathUtils::ToLower(dot) : L"";
        if (IsVideoExtension(ext)) {
            DecodeShellThumbnail(req.path, 384, decoded);
        } else if (ArchiveReaders::IsComicBookExtension(ext)) {
            // A comic book shows its cover: the first page, read out of the archive
            std::wstring cover;
            decoded.failed = true;
            if (ArchiveReaders::FindComicFirstPage(req.path, cover)) {
                std::replace(cover.begin(), cover.end(), L'/', L'\\');
                DecodeImageFromDiskZeroLock(wicFactory.Get(), req.path + L"\\" + cover, 384, decoded);
            }
        } else {
            DecodeImageFromDiskZeroLock(wicFactory.Get(), req.path, 384, decoded);
        }

        {
            std::lock_guard<std::mutex> cLock(m_thumbCacheMutex);
            m_inFlightThumb.erase(req.path);
            if (decoded.failed) {
                m_failedThumbs[req.path] = true;
            } else {
                m_pendingThumbCpu[req.path] = std::move(decoded);
            }
        }

        if (m_notifyHwnd && !m_thumbNotifyPending.exchange(true, std::memory_order_relaxed)) {
            PostMessageW(m_notifyHwnd, WM_APP_THUMB_READY, 0, 0);
        }
    }

    CoUninitialize();
}

ID2D1Bitmap* ImageCache::GetOrQueueThumbnail(ID2D1RenderTarget* rt, const std::wstring& path) {
    if (!rt || path.empty()) return nullptr;
    m_thumbNotifyPending.store(false, std::memory_order_relaxed);

    {
        std::lock_guard<std::mutex> lock(m_thumbCacheMutex);

        auto cpuIt = m_pendingThumbCpu.find(path);
        if (cpuIt != m_pendingThumbCpu.end()) {
            if (OverPaintBudget()) {
                // Uploaded in the next paint; until then the previous bitmap, if there is one
                auto previous = m_thumbBitmaps.find(path);
                return (previous != m_thumbBitmaps.end()) ? previous->second : nullptr;
            }
            const RawImageBuffer& buf = cpuIt->second;
            if (!buf.failed && !buf.bgraPixels.empty()) {
                D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
                ID2D1Bitmap* bmp = nullptr;
                if (SUCCEEDED(rt->CreateBitmap(
                        D2D1::SizeU(buf.width, buf.height),
                        buf.bgraPixels.data(),
                        buf.width * 4,
                        &props,
                        &bmp)) && bmp)
                {
                    NoteUpload();
                    NoteItemMade();
                    while (m_thumbLruOrder.size() >= kMaxCachedThumbnails) {
                        std::wstring oldest = m_thumbLruOrder.front();
                        m_thumbLruOrder.pop_front();
                        auto oldIt = m_thumbBitmaps.find(oldest);
                        if (oldIt != m_thumbBitmaps.end()) {
                            if (oldIt->second) oldIt->second->Release();
                            m_thumbBitmaps.erase(oldIt);
                        }
                    }
                    m_thumbBitmaps[path] = bmp;
                    m_thumbLruOrder.push_back(path);
                }
            }
            m_pendingThumbCpu.erase(cpuIt);
        }

        auto bmpIt = m_thumbBitmaps.find(path);
        if (bmpIt != m_thumbBitmaps.end()) {
            return bmpIt->second;
        }

        if (m_failedThumbs.find(path) != m_failedThumbs.end() ||
            m_inFlightThumb.find(path) != m_inFlightThumb.end()) {
            return nullptr;
        }

        m_inFlightThumb[path] = true;
    }

    {
        std::lock_guard<std::mutex> qLock(m_thumbQueueMutex);
        m_thumbQueue.push_back(ThumbRequest{ path, m_generation.load(std::memory_order_relaxed), false, L"" });
    }
    m_thumbQueueCv.notify_one();
    return nullptr;
}

bool ImageCache::GetOrQueueFolderPreview(const std::wstring& folderPath, const std::wstring& normKey, FolderPreviewData& outPreview) {
    if (folderPath.empty() || normKey.empty() || IsVirtualFolder(folderPath) || FtpClient::IsFtpPath(folderPath) ||
        RepoBrowser::IsRepoUrl(folderPath)) return false;
    m_thumbNotifyPending.store(false, std::memory_order_relaxed);

    {
        std::lock_guard<std::mutex> lock(m_thumbCacheMutex);
        auto it = m_folderPreviewCache.find(normKey);
        if (it != m_folderPreviewCache.end()) {
            outPreview = it->second;
            return true;
        }
        if (m_inFlightFolderPreview.find(normKey) != m_inFlightFolderPreview.end()) {
            return false;
        }
        m_inFlightFolderPreview[normKey] = true;
    }

    {
        std::lock_guard<std::mutex> qLock(m_thumbQueueMutex);
        m_thumbQueue.push_back(ThumbRequest{ folderPath, m_generation.load(std::memory_order_relaxed), true, normKey });
    }
    m_thumbQueueCv.notify_one();
    return false;
}

void ImageCache::FullImageWorkerLoop() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    ComPtr<IWICImagingFactory> wicFactory;
    CoCreateInstance(
        CLSID_WICImagingFactory,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&wicFactory));

    while (m_running) {
        std::wstring path;
        {
            std::unique_lock<std::mutex> lock(m_fullImgMutex);
            m_fullImgCv.wait(lock, [this]() { return !m_running || !m_fullImgQueue.empty(); });
            if (!m_running) break;

            path = std::move(m_fullImgQueue.front());
            m_fullImgQueue.pop_front();
        }

        RawImageBuffer decoded;
        DecodeImageFromDiskZeroLock(wicFactory.Get(), path, 4096, decoded);

        {
            std::lock_guard<std::mutex> lock(m_fullImgMutex);
            m_fullImgInFlight.erase(path);
            if (decoded.failed) {
                m_fullImgFailed[path] = true;
            } else {
                m_fullImgFacts[path] = { decoded.origWidth, decoded.origHeight, decoded.pages };
                m_fullImgCpu[path] = std::move(decoded);
            }
        }

        if (m_notifyHwnd) {
            PostMessageW(m_notifyHwnd, WM_APP_FULLIMG_READY, 0, 0);
        }
    }

    CoUninitialize();
}

FullImageMeta ImageCache::GetOrQueueFullImage(
    ID2D1RenderTarget* rt,
    const std::wstring& currentPath,
    const std::wstring& prevPath,
    const std::wstring& nextPath)
{
    FullImageMeta meta = {};
    if (!rt || currentPath.empty()) return meta;

    std::lock_guard<std::mutex> lock(m_fullImgMutex);

    for (auto it = m_fullImgCpu.begin(); it != m_fullImgCpu.end(); ) {
        const std::wstring& p = it->first;
        const RawImageBuffer& buf = it->second;
        if (!buf.failed && !buf.bgraPixels.empty() && m_fullImgBitmaps.find(p) == m_fullImgBitmaps.end()) {
            D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            ID2D1Bitmap* bmp = nullptr;
            if (SUCCEEDED(rt->CreateBitmap(
                    D2D1::SizeU(buf.width, buf.height),
                    buf.bgraPixels.data(),
                    buf.width * 4,
                    &props,
                    &bmp)) && bmp)
            {
                while (m_fullImgLru.size() >= kMaxCachedFullImages) {
                    std::wstring oldest = m_fullImgLru.front();
                    m_fullImgLru.pop_front();
                    auto oldIt = m_fullImgBitmaps.find(oldest);
                    if (oldIt != m_fullImgBitmaps.end()) {
                        if (oldIt->second) oldIt->second->Release();
                        m_fullImgBitmaps.erase(oldIt);
                    }
                }
                m_fullImgBitmaps[p] = bmp;
                m_fullImgLru.push_back(p);
            }
        }
        it = m_fullImgCpu.erase(it);
    }

    auto queueIfNeeded = [&](const std::wstring& p, bool highPriority) {
        if (p.empty()) return;
        if (m_fullImgBitmaps.find(p) != m_fullImgBitmaps.end()) return;
        if (m_fullImgFailed.find(p) != m_fullImgFailed.end()) return;
        if (m_fullImgInFlight.find(p) != m_fullImgInFlight.end()) return;

        m_fullImgInFlight[p] = true;
        if (highPriority) {
            m_fullImgQueue.push_front(p);
        } else {
            m_fullImgQueue.push_back(p);
        }
        m_fullImgCv.notify_one();
    };

    queueIfNeeded(currentPath, true);
    queueIfNeeded(nextPath, false);
    queueIfNeeded(prevPath, false);

    auto bmpIt = m_fullImgBitmaps.find(currentPath);
    if (bmpIt != m_fullImgBitmaps.end()) {
        meta.bitmap = bmpIt->second;
        auto factIt = m_fullImgFacts.find(currentPath);
        if (factIt != m_fullImgFacts.end()) {
            meta.origWidth = factIt->second.width;
            meta.origHeight = factIt->second.height;
            meta.pages = factIt->second.pages;
        }
        return meta;
    }

    if (m_fullImgFailed.find(currentPath) != m_fullImgFailed.end()) {
        meta.failed = true;
        return meta;
    }

    meta.loading = true;
    return meta;
}

bool ImageCache::ThumbnailFailed(const std::wstring& path) {
    std::lock_guard<std::mutex> lock(m_thumbCacheMutex);
    return m_failedThumbs.find(path) != m_failedThumbs.end();
}

void ImageCache::EvictPath(const std::wstring& path) {
    {
        std::lock_guard<std::mutex> lock(m_thumbCacheMutex);
        auto it = m_thumbBitmaps.find(path);
        if (it != m_thumbBitmaps.end()) {
            if (it->second) it->second->Release();
            m_thumbBitmaps.erase(it);
        }
        m_pendingThumbCpu.erase(path);
        m_failedThumbs.erase(path);
        m_thumbLruOrder.remove(path);
    }
    {
        std::lock_guard<std::mutex> lock(m_fullImgMutex);
        // the file's own picture and its further pages
        const std::wstring pages = path + kPageMark;
        const auto ofFile = [&](const std::wstring& key) { return key == path || key.compare(0, pages.size(), pages) == 0; };
        for (auto& kv : m_fullImgBitmaps) {
            if (kv.second && ofFile(kv.first)) kv.second->Release();
        }
        const auto drop = [&](auto& map) { std::erase_if(map, [&](const auto& kv) { return ofFile(kv.first); }); };
        drop(m_fullImgBitmaps);
        drop(m_fullImgCpu);
        drop(m_fullImgFailed);
        drop(m_fullImgFacts);
        m_fullImgLru.remove_if(ofFile);
    }
    {
        std::lock_guard<std::mutex> lock(m_iconMutex);
        m_perFileIconCache.erase(path);
    }
}

void ImageCache::QueueRotateImages(const std::vector<std::wstring>& paths, bool clockwise) {
    if (paths.empty()) return;

    std::vector<std::wstring> toRotate;
    {
        std::lock_guard<std::mutex> lock(m_transforms->mutex);
        for (const auto& p : paths) {
            std::wstring nk = PathUtils::NormalizePathKey(p);
            if (!nk.empty() && m_transforms->busyNormKeys.find(nk) == m_transforms->busyNormKeys.end()) {
                m_transforms->busyNormKeys.insert(nk);
                toRotate.push_back(p);
            }
        }
    }
    if (toRotate.empty()) return;

    // The thread works on the shared block only, never on the cache itself (see TransformState)
    HWND notifyHwnd = m_notifyHwnd;
    std::thread([state = m_transforms, toRotate = std::move(toRotate), clockwise, notifyHwnd]() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        for (const auto& imgPath : toRotate) {
            if (!state->wanted) break;
            ShellMenuEmulator::RotateImageFile(imgPath, clockwise);

            std::wstring nk = PathUtils::NormalizePathKey(imgPath);
            {
                std::lock_guard<std::mutex> lock(state->mutex);
                state->busyNormKeys.erase(nk);
                state->completedPaths.push_back(imgPath);
            }
            if (notifyHwnd && state->wanted) {
                PostMessageW(notifyHwnd, WM_APP_IMAGE_ROTATED, 0, 0);
            }
        }
        CoUninitialize();
    }).detach();
}

bool ImageCache::IsPathRotating(const std::wstring& normKey) const {
    if (normKey.empty()) return false;
    std::lock_guard<std::mutex> lock(m_transforms->mutex);
    return m_transforms->busyNormKeys.find(normKey) != m_transforms->busyNormKeys.end();
}

bool ImageCache::IsAnyImageTransforming() const {
    std::lock_guard<std::mutex> lock(m_transforms->mutex);
    return !m_transforms->busyNormKeys.empty();
}

void ImageCache::QueueTransformImages(const std::vector<std::wstring>& paths, const ImageTransformParams& params) {
    if (paths.empty()) return;

    std::vector<std::wstring> toProcess;
    {
        std::lock_guard<std::mutex> lock(m_transforms->mutex);
        for (const auto& p : paths) {
            std::wstring nk = PathUtils::NormalizePathKey(p);
            if (!nk.empty() && m_transforms->busyNormKeys.find(nk) == m_transforms->busyNormKeys.end()) {
                m_transforms->busyNormKeys.insert(nk);
                toProcess.push_back(p);
            }
        }
    }
    if (toProcess.empty()) return;

    // The thread works on the shared block only, never on the cache itself (see TransformState)
    HWND notifyHwnd = m_notifyHwnd;
    std::thread([state = m_transforms, toProcess = std::move(toProcess), params, notifyHwnd]() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        for (const auto& imgPath : toProcess) {
            if (!state->wanted) break;
            ImageTransformResult res;
            ShellMenuEmulator::TransformImageFile(imgPath, params, res);

            std::wstring nk = PathUtils::NormalizePathKey(imgPath);
            {
                std::lock_guard<std::mutex> lock(state->mutex);
                state->busyNormKeys.erase(nk);
                state->completedPaths.push_back(imgPath);
                if (!res.outPath.empty() && _wcsicmp(res.outPath.c_str(), imgPath.c_str()) != 0) {
                    state->completedPaths.push_back(res.outPath);
                }
                state->completedTransforms.push_back(std::move(res));
            }
            if (notifyHwnd && state->wanted) {
                PostMessageW(notifyHwnd, WM_APP_IMAGE_ROTATED, 0, 0);
            }
        }
        CoUninitialize();
    }).detach();
}

std::vector<std::wstring> ImageCache::TakeCompletedRotations() {
    std::vector<std::wstring> done;
    {
        std::lock_guard<std::mutex> lock(m_transforms->mutex);
        done.swap(m_transforms->completedPaths);
    }
    for (const auto& p : done) {
        EvictPath(p);
    }
    return done;
}

std::vector<ImageTransformResult> ImageCache::TakeCompletedTransforms() {
    std::vector<ImageTransformResult> done;
    {
        std::lock_guard<std::mutex> lock(m_transforms->mutex);
        done.swap(m_transforms->completedTransforms);
    }
    for (const auto& r : done) {
        if (!r.srcPath.empty()) EvictPath(r.srcPath);
        if (!r.outPath.empty()) EvictPath(r.outPath);
    }
    return done;
}

int ImageCache::GetOrQueuePerFileIconIndex(const std::wstring& path, int fallbackSysIconIndex) {
    if (path.empty() || FtpClient::IsFtpPath(path) || RepoBrowser::IsRepoUrl(path) || ArchiveExplorer::IsVirtualArchivePath(path)) {
        return fallbackSysIconIndex;
    }
    m_iconNotifyPending.store(false, std::memory_order_relaxed);

    std::lock_guard<std::mutex> lock(m_iconMutex);
    auto it = m_perFileIconCache.find(path);
    if (it != m_perFileIconCache.end()) {
        // -1: the file has no icon of its own; the caller's type icon is the right one (it may have changed
        // since the lookup, from the generic stand-in to the real type icon)
        return (it->second >= 0) ? it->second : fallbackSysIconIndex;
    }

    if (m_inFlightIcons.find(path) == m_inFlightIcons.end()) {
        m_inFlightIcons.insert(path);
        m_iconQueue.push_back(IconRequest{ path, fallbackSysIconIndex, m_generation.load(std::memory_order_relaxed) });
        m_iconCv.notify_one();
    }
    return fallbackSysIconIndex;
}

void ImageCache::IconWorkerLoop() {
    HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    while (m_running.load(std::memory_order_relaxed)) {
        IconRequest req;
        uint64_t sysIconKey = 0;
        bool makeSysIcon = false;
        {
            std::unique_lock<std::mutex> lock(m_iconMutex);
            m_iconCv.wait(lock, [this]() {
                return !m_running.load(std::memory_order_relaxed) || !m_iconQueue.empty() || !m_sysIconQueue.empty();
            });
            if (!m_running.load(std::memory_order_relaxed)) break;

            if (!m_sysIconQueue.empty()) {
                // Icons the window is waiting to draw come first, the newest request first
                sysIconKey = m_sysIconQueue.back();
                m_sysIconQueue.pop_back();
                makeSysIcon = true;
            }
        }
        if (makeSysIcon) {
            IconPixels pixels;
            if (!RenderSystemIconPixels(static_cast<int>(sysIconKey >> 2), static_cast<int>(sysIconKey & 3), pixels)) {
                pixels = IconPixels();
                pixels.failed = true;
            }
            {
                std::lock_guard<std::mutex> lock(m_iconMutex);
                m_sysIconPixels[sysIconKey] = std::move(pixels);
                m_sysIconInFlight.erase(sysIconKey);
            }
            if (m_notifyHwnd && !m_iconNotifyPending.exchange(true, std::memory_order_relaxed)) {
                PostMessageW(m_notifyHwnd, WM_APP_THUMB_READY, 0, 0);
            }
            continue;
        }
        {
            std::unique_lock<std::mutex> lock(m_iconMutex);
            if (m_iconQueue.empty()) continue;

            // LIFO pop so visible viewport items resolve first
            req = std::move(m_iconQueue.back());
            m_iconQueue.pop_back();

            uint64_t curGen = m_generation.load(std::memory_order_relaxed);
            if (req.generation + 2 < curGen) {
                m_inFlightIcons.erase(req.path);
                continue;
            }
        }

        int resolved = -1;          // no icon of its own (see GetOrQueuePerFileIconIndex)
        SHFILEINFOW sfi = {};
        DWORD_PTR ok = SHGetFileInfoW(req.path.c_str(), 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX);
        if (ok != 0 && sfi.iIcon > 0) {
            resolved = sfi.iIcon;
        }

        {
            std::lock_guard<std::mutex> lock(m_iconMutex);
            if (m_perFileIconCache.size() >= 4096) {
                m_perFileIconCache.clear();
            }
            m_perFileIconCache[req.path] = resolved;
            m_inFlightIcons.erase(req.path);
        }

        if (m_notifyHwnd && !m_iconNotifyPending.exchange(true, std::memory_order_relaxed)) {
            PostMessageW(m_notifyHwnd, WM_APP_THUMB_READY, 0, 0);
        }
    }

    if (SUCCEEDED(hrCo)) {
        CoUninitialize();
    }
}

void ImageCache::BeginPaintBudget(double milliseconds) {
    LARGE_INTEGER now = {}, freq = {};
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    m_paintBudgetDeadline = now.QuadPart + static_cast<LONGLONG>(milliseconds * static_cast<double>(freq.QuadPart) / 1000.0);
    m_paintUploadsLeft = kUploadsPerPaint;
    m_paintItemsMade = 0;
    m_paintBudgetExceeded = false;
}

bool ImageCache::TakePaintBudgetExceeded() {
    const bool exceeded = m_paintBudgetExceeded;
    m_paintBudgetExceeded = false;
    m_paintBudgetDeadline = 0;
    return exceeded;
}

bool ImageCache::OverPaintBudget() {
    if (m_paintBudgetDeadline == 0) return false;
    if (m_paintItemsMade < kMinItemsPerPaint) return false;
    LARGE_INTEGER now = {};
    QueryPerformanceCounter(&now);
    if (now.QuadPart < m_paintBudgetDeadline && m_paintUploadsLeft > 0) return false;
    m_paintBudgetExceeded = true;
    return true;
}

ImageCache::SystemIcon ImageCache::GetSystemIcon(ID2D1RenderTarget* rt, int sysIconIndex, int sizeTier) {
    if (!rt || sysIconIndex < 0) return {};
    sizeTier = std::clamp(sizeTier, 0, 2);
    m_iconNotifyPending.store(false, std::memory_order_relaxed);     // the window is drawing icons: tell it again

    const uint64_t key = (static_cast<uint64_t>(sysIconIndex) << 2) | static_cast<uint64_t>(sizeTier);
    auto it = m_sysIcons.find(key);
    if (it != m_sysIcons.end()) {
        return it->second;
    }

    IconPixels pixels;
    if (m_running.load(std::memory_order_relaxed)) {
        std::lock_guard<std::mutex> lock(m_iconMutex);
        auto ready = m_sysIconPixels.find(key);
        if (ready == m_sysIconPixels.end()) {
            if (m_sysIconInFlight.insert(key).second) {
                m_sysIconQueue.push_back(key);
                m_iconCv.notify_one();
            }
            return {};                          // made by the icon worker
        }
        pixels = std::move(ready->second);
        m_sysIconPixels.erase(ready);
    } else {
        if (OverPaintBudget()) return {};       // made in the next paint
        RenderSystemIconPixels(sysIconIndex, sizeTier, pixels);
    }
    if (!pixels.failed && OverPaintBudget()) {
        // Copying into the shared texture is quick, but not free: keep the pixels for the next paint
        std::lock_guard<std::mutex> lock(m_iconMutex);
        m_sysIconPixels[key] = std::move(pixels);
        return {};
    }

    SystemIcon icon;
    if (!pixels.failed && pixels.width > 0 && pixels.height > 0 && !pixels.bgra.empty()) {
        PlaceInIconPage(rt, sizeTier, pixels, icon);
    }
    m_sysIcons[key] = icon;                     // an empty one: the caller draws its generic icon
    return icon;
}

bool ImageCache::PlaceInIconPage(ID2D1RenderTarget* rt, int sizeTier, const IconPixels& pixels, SystemIcon& out) {
    (void)sizeTier;     // the page is chosen by the icon's real size: Windows hands out small icons for big sizes too
    // Largest icon a cell takes, and the page size, per size class (pages are made when the first icon needs them)
    static const uint32_t kCellContent[3] = { 32, 96, 256 };
    static const uint32_t kPageSize[3] = { 1024, 1024, 2048 };
    const uint32_t biggest = std::max(pixels.width, pixels.height);
    int sizeClass = 0;
    while (sizeClass < 2 && biggest > kCellContent[sizeClass]) ++sizeClass;
    uint32_t content = kCellContent[sizeClass];
    uint32_t pageSize = kPageSize[sizeClass];
    if (biggest > content) {
        content = biggest;                      // larger than the biggest cells (rare): a page of its own
        pageSize = biggest + 2;
    }
    const uint32_t cell = content + 2;

    std::vector<IconPage>& pages = m_iconPages[sizeClass];
    IconPage* page = nullptr;
    for (IconPage& p : pages) {
        if (p.cell == cell && p.used < p.capacity) {
            page = &p;
            break;
        }
    }
    if (!page) {
        const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        ID2D1Bitmap* texture = nullptr;
        if (FAILED(rt->CreateBitmap(D2D1::SizeU(pageSize, pageSize), nullptr, 0, &props, &texture)) || !texture) {
            return false;
        }
        NoteUpload();
        IconPage fresh;
        fresh.texture = texture;
        fresh.cell = cell;
        fresh.columns = pageSize / cell;
        fresh.capacity = fresh.columns * fresh.columns;
        pages.push_back(fresh);
        page = &pages.back();
    }

    const uint32_t index = page->used;
    const uint32_t x = (index % page->columns) * cell;
    const uint32_t y = (index / page->columns) * cell;
    // The whole cell: the icon one pixel in from its corner, everything around it transparent. A new page
    // holds no defined pixels, and an icon drawn smaller than it is may sample a little beyond its border.
    const uint32_t w = cell;
    const uint32_t h = cell;
    std::vector<uint8_t> block(static_cast<size_t>(w) * h * 4, 0);
    for (uint32_t row = 0; row < pixels.height; ++row) {
        memcpy(block.data() + (static_cast<size_t>(row + 1) * w + 1) * 4,
               pixels.bgra.data() + static_cast<size_t>(row) * pixels.width * 4, static_cast<size_t>(pixels.width) * 4);
    }
    const D2D1_RECT_U target = { x, y, x + w, y + h };
    if (FAILED(page->texture->CopyFromMemory(&target, block.data(), w * 4))) return false;
    ++page->used;
    NoteItemMade();

    out.texture = page->texture;
    out.source = D2D1::RectF(x + 1.0f, y + 1.0f, x + 1.0f + pixels.width, y + 1.0f + pixels.height);
    out.width = static_cast<float>(pixels.width);
    out.height = static_cast<float>(pixels.height);
    return true;
}

// Turns a system icon into premultiplied BGRA pixels. Thread-safe; used by the icon worker. For the jumbo
// size, an icon Windows does not have that large comes from the extra-large list.
bool ImageCache::RenderSystemIconPixels(int sysIconIndex, int sizeTier, IconPixels& out) {
    out = IconPixels();
    ComPtr<IImageList> imgList;
    int shil = (sizeTier == 2) ? SHIL_JUMBO : ((sizeTier == 1) ? SHIL_EXTRALARGE : SHIL_SMALL);
    if (FAILED(SHGetImageList(shil, IID_PPV_ARGS(&imgList))) || !imgList) {
        if (sizeTier == 2) return RenderSystemIconPixels(sysIconIndex, 1, out);
        return false;
    }

    HICON hIcon = nullptr;
    if (FAILED(imgList->GetIcon(sysIconIndex, ILD_TRANSPARENT, &hIcon)) || !hIcon) {
        if (sizeTier == 2) return RenderSystemIconPixels(sysIconIndex, 1, out);
        return false;
    }

    ICONINFO iconInfo = {};
    if (!GetIconInfo(hIcon, &iconInfo)) {
        DestroyIcon(hIcon);
        return false;
    }

    int fallbackDim = (sizeTier == 2) ? 256 : ((sizeTier == 1) ? 48 : 16);
    BITMAP bm = {};
    GetObjectW(iconInfo.hbmColor ? iconInfo.hbmColor : iconInfo.hbmMask, sizeof(bm), &bm);
    int w = bm.bmWidth > 0 ? bm.bmWidth : fallbackDim;
    int h = bm.bmHeight > 0 ? bm.bmHeight : fallbackDim;
    if (!iconInfo.hbmColor && iconInfo.hbmMask && h == w * 2) {
        h = w;
    }

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    std::vector<uint8_t> pixels(static_cast<size_t>(w * h * 4), 0);
    std::vector<uint8_t> maskPixels;
    bool hasMask = false;

    HDC hdc = GetDC(nullptr);
    if (iconInfo.hbmColor) {
        GetDIBits(hdc, iconInfo.hbmColor, 0, h, pixels.data(), &bmi, DIB_RGB_COLORS);
        if (iconInfo.hbmMask) {
            maskPixels.resize(static_cast<size_t>(w * h * 4), 0);
            if (GetDIBits(hdc, iconInfo.hbmMask, 0, h, maskPixels.data(), &bmi, DIB_RGB_COLORS) > 0) {
                hasMask = true;
            }
        }
    } else {
        void* bits = nullptr;
        HBITMAP hDib = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (hDib && bits) {
            HDC memDc = CreateCompatibleDC(hdc);
            HGDIOBJ oldObj = SelectObject(memDc, hDib);
            DrawIconEx(memDc, 0, 0, hIcon, w, h, 0, nullptr, DI_NORMAL);
            memcpy(pixels.data(), bits, pixels.size());
            SelectObject(memDc, oldObj);
            DeleteDC(memDc);
            DeleteObject(hDib);
        }
    }
    ReleaseDC(nullptr, hdc);

    if (iconInfo.hbmColor) DeleteObject(iconInfo.hbmColor);
    if (iconInfo.hbmMask) DeleteObject(iconInfo.hbmMask);
    DestroyIcon(hIcon);

    bool hasAlpha = false;
    for (size_t i = 0; i < pixels.size(); i += 4) {
        if (pixels[i + 3] != 0) {
            hasAlpha = true;
            break;
        }
    }
    for (size_t i = 0; i < pixels.size(); i += 4) {
        uint8_t a = hasAlpha ? pixels[i + 3] : ((hasMask && maskPixels[i] != 0) ? 0 : 255);
        pixels[i + 0] = static_cast<uint8_t>((pixels[i + 0] * a) / 255);
        pixels[i + 1] = static_cast<uint8_t>((pixels[i + 1] * a) / 255);
        pixels[i + 2] = static_cast<uint8_t>((pixels[i + 2] * a) / 255);
        pixels[i + 3] = a;
    }

    // SHIL_JUMBO (256x256) places legacy 32x32 / 48x48 icons in the top-left [0..48, 0..48] corner.
    // Detect and crop legacy icons tightly so FitRectCentered centers & scales them cleanly!
    int outW = w;
    int outH = h;
    const uint8_t* uploadPtr = pixels.data();
    UINT32 uploadPitch = static_cast<UINT32>(w * 4);
    std::vector<uint8_t> croppedPixels;

    if (sizeTier == 2 && w == 256 && h == 256) {
        int maxX = -1, maxY = -1;
        for (int y = 0; y < h; ++y) {
            const uint8_t* row = pixels.data() + static_cast<size_t>(y * w * 4);
            for (int x = 0; x < w; ++x) {
                if (row[x * 4 + 3] != 0) {
                    if (x > maxX) maxX = x;
                    if (y > maxY) maxY = y;
                }
            }
        }
        if (maxX >= 0 && maxX < 64 && maxY >= 0 && maxY < 64) {
            int cropDim = (maxX < 48 && maxY < 48) ? 48 : 64;
            croppedPixels.resize(static_cast<size_t>(cropDim * cropDim * 4));
            for (int y = 0; y < cropDim; ++y) {
                memcpy(croppedPixels.data() + static_cast<size_t>(y * cropDim * 4),
                       pixels.data() + static_cast<size_t>(y * w * 4),
                       static_cast<size_t>(cropDim * 4));
            }
            outW = cropDim;
            outH = cropDim;
            uploadPtr = croppedPixels.data();
            uploadPitch = static_cast<UINT32>(cropDim * 4);
        }
    }

    out.width = static_cast<uint32_t>(outW);
    out.height = static_cast<uint32_t>(outH);
    out.bgra.resize(static_cast<size_t>(outW) * outH * 4);
    for (int y = 0; y < outH; ++y) {
        memcpy(out.bgra.data() + static_cast<size_t>(y) * outW * 4, uploadPtr + static_cast<size_t>(y) * uploadPitch,
               static_cast<size_t>(outW) * 4);
    }
    return true;
}

} // namespace Explorer2
