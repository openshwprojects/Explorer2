#include "FileContentPane.h"
#include "FormatSupport.h"
#include "CommandIds.h"
#include "PathUtils.h"
#include "ThemeColors.h"
#include "FileEngine.h"
#include "FtpClient.h"
#include "RepoBrowser.h"
#include "ReaderGuard.h"
#include "ThreadUtils.h"
#include "JsonDom.h"
#include "formats/common/AiModelDispatch.h"
#include <shellapi.h>
#include <bcrypt.h>
#include <wincodec.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <map>
#include <mutex>
#include <system_error>

#pragma comment(lib, "bcrypt.lib")

namespace Explorer2 {
#include "formats/common/UnrealPackageCommon.h"

// A colour of the light design, or its counterpart in the dark theme (ThemeColors.h)
static D2D1_COLOR_F FcpColor(uint32_t rgb, float a = 1.0f) {
    return PathUtils::ColorFromRgb(ThemedPaneRgb(rgb), a);
}

static bool IsAiModelExtension(const std::wstring& ext) {
    return AiModels::IsSupportedAiModelExt(ext);
}

static void ParseSdParametersString(const std::wstring& rawParams, ImageMetadataSummary& out) {
    if (rawParams.empty()) return;
    out.hasAiMeta = true;
    if (out.generator.empty()) out.generator = L"Stable Diffusion / Fooocus";

    size_t negPos = rawParams.find(L"Negative prompt:");
    size_t stepsPos = rawParams.find(L"Steps:");
    if (stepsPos == std::wstring::npos) {
        stepsPos = rawParams.find(L"\nSteps:");
        if (stepsPos != std::wstring::npos) ++stepsPos;
    }

    if (negPos != std::wstring::npos) {
        out.positivePrompt = PathUtils::Trim(rawParams.substr(0, negPos));
        size_t negStart = negPos + 16;
        size_t negEnd = (stepsPos != std::wstring::npos && stepsPos > negStart) ? stepsPos : rawParams.size();
        out.negativePrompt = PathUtils::Trim(rawParams.substr(negStart, negEnd - negStart));
    } else if (stepsPos != std::wstring::npos) {
        out.positivePrompt = PathUtils::Trim(rawParams.substr(0, stepsPos));
    } else {
        out.positivePrompt = PathUtils::Trim(rawParams);
    }

    if (stepsPos != std::wstring::npos) {
        std::wstring tail = rawParams.substr(stepsPos);
        auto extractField = [&](const wchar_t* key) -> std::wstring {
            size_t p = tail.find(key);
            if (p == std::wstring::npos) return L"";
            p += wcslen(key);
            while (p < tail.size() && (tail[p] == L' ' || tail[p] == L'\t')) ++p;
            size_t end = tail.find_first_of(L",\r\n", p);
            if (end == std::wstring::npos) end = tail.size();
            return PathUtils::Trim(tail.substr(p, end - p));
        };
        out.steps    = extractField(L"Steps:");
        out.sampler  = extractField(L"Sampler:");
        out.cfgScale = extractField(L"CFG scale:");
        if (out.cfgScale.empty()) out.cfgScale = extractField(L"Guidance Scale:");
        out.seed     = extractField(L"Seed:");
        out.modelName = extractField(L"Model:");
        if (out.modelName.empty()) out.modelName = extractField(L"Base Model:");
    }
}

static void ParseComfyUiJsonPrompt(const std::wstring& jsonText, ImageMetadataSummary& out) {
    if (jsonText.empty()) return;
    Json::Value root;
    const std::string utf8 = PathUtils::WideToUtf8(jsonText);
    if (!Json::ParseDocument(utf8, root) || !root.IsObject()) return;

    out.hasAiMeta = true;
    out.generator = L"ComfyUI";

    const Json::Value* graph = &root;
    if (const Json::Value* inner = root.Find("prompt"); inner && inner->IsObject()) {
        graph = inner;
    }

    auto resolveNodeText = [&](const Json::Value* ref) -> std::wstring {
        if (!ref) return {};
        if (ref->IsString()) return PathUtils::Trim(PathUtils::Utf8ToWide(ref->strVal));
        if (ref->IsArray() && !ref->arrVal.empty() && ref->arrVal[0].IsString()) {
            if (const Json::Value* target = graph->Find(ref->arrVal[0].strVal); target && target->IsObject()) {
                if (const Json::Value* inp = target->Find("inputs"); inp && inp->IsObject()) {
                    for (const char* k : { "text", "text_g", "text_l", "prompt", "positive" }) {
                        if (const Json::Value* tv = inp->Find(k); tv && tv->IsString() && !tv->strVal.empty()) {
                            return PathUtils::Trim(PathUtils::Utf8ToWide(tv->strVal));
                        }
                    }
                }
            }
        }
        return {};
    };

    auto numOrStr = [](const Json::Value* v) -> std::wstring {
        if (!v) return {};
        if (v->IsNumber() || v->IsString()) return PathUtils::Trim(PathUtils::Utf8ToWide(v->strVal));
        return {};
    };

    // First pass: follow KSampler / SamplerCustom positive & negative links for exact prompt role attribution
    for (const auto& [nodeId, node] : graph->objVal) {
        (void)nodeId;
        if (!node.IsObject()) continue;
        const std::string cls = node.GetString("class_type");
        const Json::Value* inputs = node.Find("inputs");
        if (!inputs || !inputs->IsObject()) continue;

        if (out.seed.empty()) out.seed = numOrStr(inputs->Find("seed"));
        if (out.seed.empty()) out.seed = numOrStr(inputs->Find("noise_seed"));
        if (out.steps.empty()) out.steps = numOrStr(inputs->Find("steps"));
        if (out.cfgScale.empty()) out.cfgScale = numOrStr(inputs->Find("cfg"));
        if (out.cfgScale.empty()) out.cfgScale = numOrStr(inputs->Find("guidance"));
        if (out.sampler.empty()) out.sampler = numOrStr(inputs->Find("sampler_name"));
        if (out.modelName.empty()) out.modelName = numOrStr(inputs->Find("ckpt_name"));
        if (out.modelName.empty()) out.modelName = numOrStr(inputs->Find("unet_name"));

        if (cls.find("Sampler") != std::string::npos || inputs->Find("positive") || inputs->Find("negative")) {
            if (out.positivePrompt.empty()) out.positivePrompt = resolveNodeText(inputs->Find("positive"));
            if (out.negativePrompt.empty()) out.negativePrompt = resolveNodeText(inputs->Find("negative"));
        }
    }

    // Fallback pass: scan CLIPTextEncode / prompt nodes in graph order
    for (const auto& [nodeId, node] : graph->objVal) {
        (void)nodeId;
        if (!node.IsObject()) continue;
        const Json::Value* inputs = node.Find("inputs");
        if (!inputs || !inputs->IsObject()) continue;
        for (const char* key : { "text", "text_g", "prompt" }) {
            const Json::Value* tv = inputs->Find(key);
            if (!tv || !tv->IsString()) continue;
            std::wstring val = PathUtils::Trim(PathUtils::Utf8ToWide(tv->strVal));
            if (val.size() >= 2) {
                if (out.positivePrompt.empty()) out.positivePrompt = val;
                else if (out.negativePrompt.empty() && val != out.positivePrompt) out.negativePrompt = val;
            }
        }
    }
}

static ImageMetadataSummary InspectImageMetadata(const std::wstring& path) {
    ImageMetadataSummary res;
    res.inspected = true;
    if (path.empty()) return res;

    HANDLE hFile = CreateFileW(
        path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (hFile != INVALID_HANDLE_VALUE) {
        uint8_t sig[8] = {};
        DWORD got = 0;
        if (ReadFile(hFile, sig, 8, &got, nullptr) && got == 8 &&
            sig[0] == 0x89 && sig[1] == 'P' && sig[2] == 'N' && sig[3] == 'G')
        {
            // Walk PNG chunks for tEXt / iTXt
            for (int chunkIdx = 0; chunkIdx < 64; ++chunkIdx) {
                uint8_t hdr[8] = {};
                if (!ReadFile(hFile, hdr, 8, &got, nullptr) || got != 8) break;
                uint32_t len = (static_cast<uint32_t>(hdr[0]) << 24) |
                               (static_cast<uint32_t>(hdr[1]) << 16) |
                               (static_cast<uint32_t>(hdr[2]) << 8) |
                               static_cast<uint32_t>(hdr[3]);
                char type[5] = { static_cast<char>(hdr[4]), static_cast<char>(hdr[5]), static_cast<char>(hdr[6]), static_cast<char>(hdr[7]), '\0' };

                if (std::strcmp(type, "IEND") == 0 || std::strcmp(type, "IDAT") == 0) {
                    if (std::strcmp(type, "IEND") == 0) break;
                    // Skip IDAT payload + 4-byte CRC
                    LARGE_INTEGER skip = {};
                    skip.QuadPart = static_cast<LONGLONG>(len) + 4;
                    if (!SetFilePointerEx(hFile, skip, nullptr, FILE_CURRENT)) break;
                    continue;
                }

                if ((std::strcmp(type, "tEXt") == 0 || std::strcmp(type, "iTXt") == 0) && len > 0 && len <= (1024 * 1024)) {
                    std::vector<char> buf(len);
                    if (!ReadFile(hFile, buf.data(), len, &got, nullptr) || got != len) break;
                    LARGE_INTEGER crcSkip = {};
                    crcSkip.QuadPart = 4;
                    SetFilePointerEx(hFile, crcSkip, nullptr, FILE_CURRENT);

                    size_t nulPos = 0;
                    while (nulPos < buf.size() && buf[nulPos] != '\0') ++nulPos;
                    std::string key(buf.data(), nulPos);
                    size_t valStart = nulPos + 1;
                    if (std::strcmp(type, "iTXt") == 0 && valStart + 2 <= buf.size()) {
                        // iTXt: compression_flag (1), compression_method (1), language_tag (null-term), translated_keyword (null-term), text
                        valStart += 2;
                        while (valStart < buf.size() && buf[valStart] != '\0') ++valStart;
                        if (valStart < buf.size()) ++valStart;
                        while (valStart < buf.size() && buf[valStart] != '\0') ++valStart;
                        if (valStart < buf.size()) ++valStart;
                    }
                    if (valStart < buf.size()) {
                        std::wstring textVal = PathUtils::Utf8ToWide(std::string_view(buf.data() + valStart, buf.size() - valStart));
                        if (_stricmp(key.c_str(), "parameters") == 0 || _stricmp(key.c_str(), "Comment") == 0 || _stricmp(key.c_str(), "Description") == 0) {
                            if (textVal.find(L"{") == 0 && textVal.find(L"\"prompt\"") != std::wstring::npos) {
                                ParseComfyUiJsonPrompt(textVal, res);
                            } else {
                                ParseSdParametersString(textVal, res);
                            }
                        } else if (_stricmp(key.c_str(), "prompt") == 0) {
                            ParseComfyUiJsonPrompt(textVal, res);
                        }
                    }
                } else {
                    LARGE_INTEGER skip = {};
                    skip.QuadPart = static_cast<LONGLONG>(len) + 4;
                    if (!SetFilePointerEx(hFile, skip, nullptr, FILE_CURRENT)) break;
                }
            }
        }
        CloseHandle(hFile);
    }

    // Also query EXIF via WIC if JPEG/WebP/PNG
    IWICImagingFactory* wic = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) && wic) {
        HANDLE hRead = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hRead != INVALID_HANDLE_VALUE) {
            IWICStream* stream = nullptr;
            if (SUCCEEDED(wic->CreateStream(&stream)) && stream) {
                if (SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_READ))) {
                    IWICBitmapDecoder* decoder = nullptr;
                    if (SUCCEEDED(wic->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) && decoder) {
                        IWICBitmapFrameDecode* frame = nullptr;
                        if (SUCCEEDED(decoder->GetFrame(0, &frame)) && frame) {
                            IWICMetadataQueryReader* q = nullptr;
                            if (SUCCEEDED(frame->GetMetadataQueryReader(&q)) && q) {
                                auto getStrProp = [&](const wchar_t* query) -> std::wstring {
                                    PROPVARIANT pv;
                                    PropVariantInit(&pv);
                                    std::wstring out;
                                    if (SUCCEEDED(q->GetMetadataByName(query, &pv))) {
                                        if (pv.vt == VT_LPWSTR && pv.pwszVal) out = pv.pwszVal;
                                        else if (pv.vt == VT_LPSTR && pv.pszVal) out = PathUtils::Utf8ToWide(std::string_view(pv.pszVal, std::strlen(pv.pszVal)));
                                    }
                                    PropVariantClear(&pv);
                                    return PathUtils::Trim(out);
                                };
                                auto getRationalProp = [&](const wchar_t* query, bool asFraction) -> std::wstring {
                                    PROPVARIANT pv;
                                    PropVariantInit(&pv);
                                    std::wstring out;
                                    if (SUCCEEDED(q->GetMetadataByName(query, &pv))) {
                                        uint32_t num = 0, den = 0;
                                        if (pv.vt == VT_UI8) {
                                            num = static_cast<uint32_t>(pv.uhVal.QuadPart & 0xFFFFFFFFu);
                                            den = static_cast<uint32_t>((pv.uhVal.QuadPart >> 32) & 0xFFFFFFFFu);
                                        }
                                        if (den > 0 && num > 0) {
                                            wchar_t b[64] = {};
                                            if (asFraction && num < den) {
                                                swprintf_s(b, L"1/%u s", static_cast<unsigned>((den + num / 2) / num));
                                            } else {
                                                swprintf_s(b, L"%.1f", static_cast<double>(num) / static_cast<double>(den));
                                            }
                                            out = b;
                                        }
                                    }
                                    PropVariantClear(&pv);
                                    return out;
                                };
                                auto getUintProp = [&](const wchar_t* query) -> std::wstring {
                                    PROPVARIANT pv;
                                    PropVariantInit(&pv);
                                    std::wstring out;
                                    if (SUCCEEDED(q->GetMetadataByName(query, &pv))) {
                                        if (pv.vt == VT_UI2) out = std::to_wstring(pv.uiVal);
                                        else if (pv.vt == VT_UI4) out = std::to_wstring(pv.ulVal);
                                    }
                                    PropVariantClear(&pv);
                                    return out;
                                };

                                std::wstring make = getStrProp(L"/app1/ifd/{ushort=271}");
                                std::wstring model = getStrProp(L"/app1/ifd/{ushort=272}");
                                std::wstring dt = getStrProp(L"/app1/ifd/exif/{ushort=36867}");
                                std::wstring expTime = getRationalProp(L"/app1/ifd/exif/{ushort=33434}", true);
                                std::wstring fnum = getRationalProp(L"/app1/ifd/exif/{ushort=33437}", false);
                                std::wstring iso = getUintProp(L"/app1/ifd/exif/{ushort=34855}");
                                std::wstring focal = getRationalProp(L"/app1/ifd/exif/{ushort=37386}", false);

                                std::vector<std::wstring> parts;
                                if (!model.empty()) {
                                    if (!make.empty() && model.find(make) == std::wstring::npos) parts.push_back(make + L" " + model);
                                    else parts.push_back(model);
                                } else if (!make.empty()) {
                                    parts.push_back(make);
                                }
                                if (!focal.empty()) parts.push_back(focal + L"mm");
                                if (!fnum.empty()) parts.push_back(L"f/" + fnum);
                                if (!expTime.empty()) parts.push_back(expTime);
                                if (!iso.empty()) parts.push_back(L"ISO " + iso);
                                if (!dt.empty()) parts.push_back(dt);

                                if (!parts.empty()) {
                                    res.hasExif = true;
                                    for (size_t i = 0; i < parts.size(); ++i) {
                                        if (i > 0) res.exifSummary += L"  \x2022  ";
                                        res.exifSummary += parts[i];
                                    }
                                }
                                q->Release();
                            }
                            frame->Release();
                        }
                        decoder->Release();
                    }
                }
                stream->Release();
            }
            CloseHandle(hRead);
        }
        wic->Release();
    }

    return res;
}

namespace {

static std::wstring FormatModelParamCount(uint64_t n) {
    wchar_t buf[64] = {};
    if (n >= 1000000000ULL) {
        swprintf_s(buf, L"%.2fB (%llu)", static_cast<double>(n) / 1e9, static_cast<unsigned long long>(n));
    } else if (n >= 1000000ULL) {
        swprintf_s(buf, L"%.2fM (%llu)", static_cast<double>(n) / 1e6, static_cast<unsigned long long>(n));
    } else if (n >= 10000ULL) {
        swprintf_s(buf, L"%.1fK (%llu)", static_cast<double>(n) / 1e3, static_cast<unsigned long long>(n));
    } else {
        swprintf_s(buf, L"%llu", static_cast<unsigned long long>(n));
    }
    return buf;
}

} // namespace

AiModelInfoSummary FileContentPane::InspectAiModelFile(const std::wstring& path, const std::wstring& ext) try {
    return AiModels::InspectAiModelFileToSummary<AiModelInfoSummary>(path, ext);
} E2_READER_CATCH(L"AI model reader", path, { return AiModelInfoSummary{}; })

static bool ComputeFileHashes(const std::wstring& path, std::wstring& outSummary, std::wstring& outSha256Hex) {
    HANDLE hFile = CreateFileW(
        path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    // Windows BCrypt SHA-256
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    std::vector<uint8_t> hashObj;
    if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 && hAlg) {
        DWORD objLen = 0, cbData = 0;
        if (BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objLen), sizeof(objLen), &cbData, 0) == 0 && objLen > 0) {
            hashObj.resize(objLen);
            BCryptCreateHash(hAlg, &hHash, hashObj.data(), objLen, nullptr, 0, 0);
        }
    }

    uint32_t crc = 0;
    uint64_t fnv64 = 14695981039346656037ULL;
    std::vector<uint8_t> buf(256 * 1024);
    DWORD got = 0;
    uint64_t totalRead = 0;
    const uint64_t kMaxSyncBytes = 512ULL * 1024 * 1024; // cap synchronous UI hash at 512 MB
    LARGE_INTEGER fileSize = {};
    GetFileSizeEx(hFile, &fileSize);
    bool readFailed = false;

    while (true) {
        if (!ReadFile(hFile, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr)) {
            readFailed = true;
            break;
        }
        if (got == 0) break;
        crc = Checksum::Crc32(buf.data(), got, crc);
        for (DWORD i = 0; i < got; ++i) {
            fnv64 ^= static_cast<uint64_t>(buf[i]);
            fnv64 *= 1099511628211ULL;
        }
        if (hHash) {
            BCryptHashData(hHash, buf.data(), got, 0);
        }
        totalRead += got;
        if (totalRead >= kMaxSyncBytes) break;
    }
    CloseHandle(hFile);
    // Digests of part of the file (size cap, read error) must not pass for the file's digests
    const bool partial = readFailed || totalRead < static_cast<uint64_t>(std::max<LONGLONG>(0, fileSize.QuadPart));

    uint8_t sha256[32] = {};
    bool hasSha = false;
    if (hHash) {
        if (BCryptFinishHash(hHash, sha256, 32, 0) == 0) hasSha = true;
        BCryptDestroyHash(hHash);
    }
    if (hAlg) {
        BCryptCloseAlgorithmProvider(hAlg, 0);
    }

    wchar_t crcBuf[32] = {};
    swprintf_s(crcBuf, L"%08X", crc);
    wchar_t fnvBuf[32] = {};
    swprintf_s(fnvBuf, L"%016llX", static_cast<unsigned long long>(fnv64));

    outSha256Hex.clear();
    if (hasSha) {
        for (int i = 0; i < 32; ++i) {
            wchar_t hb[4] = {};
            swprintf_s(hb, L"%02x", sha256[i]);
            outSha256Hex += hb;
        }
    }

    outSummary = std::wstring(L"CRC32: ") + crcBuf + L"   \x2022   Hash64: " + fnvBuf;
    if (!outSha256Hex.empty()) {
        outSummary += L"   \x2022   SHA-256: " + outSha256Hex;
    }
    if (partial) {
        outSummary = L"PARTIAL \x2014 first " + std::to_wstring(totalRead / (1024 * 1024)) + L" MB of " +
                     std::to_wstring(static_cast<uint64_t>(fileSize.QuadPart) / (1024 * 1024)) + L" MB" +
                     (readFailed ? L" (read error)" : L"") + L": " + outSummary;
        outSha256Hex.clear(); // the caller copies the full SHA-256 when there is one; here there is not
    }
    return true;
}

// ---------------------------------------------------------------------------------------------------------
// Reading previews on a worker thread (see FileContentPane::OnPreviewLoaded)
// ---------------------------------------------------------------------------------------------------------

namespace {
// A preview read within this long is shown as if it had been read on the window's thread, so that no note
// flashes up for it. The window waits this long only when the worker was free.
constexpr DWORD kPreviewQuickMs = 50;
// For the same reason the note (a moving mark, and what is being read) appears only after this long
constexpr ULONGLONG kWaitNoteDelayMs = 300;
}

struct FileContentPane::PreviewJob {
    uint64_t generation = 0;
    PreviewJobKind kind = PreviewJobKind::None;
    std::wstring path;          // the file or folder to read; Fetch: the FTP address, or the archive
    std::wstring innerPath;     // Fetch out of an archive: the entry
    std::wstring ext;           // AiModel: the file's extension
    uint32_t page = 0;          // PdfPage
};

struct FileContentPane::PreviewResult {
    uint64_t generation = 0;
    PreviewJobKind kind = PreviewJobKind::None;
    std::wstring path;
    bool ok = false;
    std::wstring localPath;                     // Fetch: the downloaded or unpacked copy
    PdfDocumentSummary pdf;
    PdfViewer::PagePicture page;
    ArchiveSummaryInfo archive;
    std::vector<ArchiveItemEntry> archiveRoot;
    ParsedOfficeDocument office;
    ParsedEdaBoard eda;
    AiModelInfoSummary aiModel;
    std::vector<DirPreviewEntry> folderItems;
    size_t folderCount = 0;
    size_t fileCount = 0;
    uint64_t folderBytes = 0;
};

// The worker thread holds this too, so it never points at a pane that is gone
struct FileContentPane::PreviewWorker {
    std::mutex mutex;                           // guards everything but the atomics
    std::condition_variable wake;               // to the worker: a job, a stop, or its job given up
    std::condition_variable finished;           // to the pane: the worker has finished a job
    std::atomic<bool> stop{ false };
    std::atomic<uint64_t> wanted{ 0 };          // the job the pane waits for; work on any other is given up
    bool busy = false;
    bool hasJob = false;
    PreviewJob job;                             // the newest job not started yet
    std::unique_ptr<PreviewResult> result;      // the result the pane waits for, until it takes it
    HWND notify = nullptr;
    DWORD delayMs = 0;                          // tests: a pause before each job
    uint64_t jobsFinished = 0;
    uint64_t jobsRead = 0;
};

void FileContentPane::PreviewWorkerLoop(std::shared_ptr<PreviewWorker> w) {
    // Some readers use COM (Windows' imaging components). This thread has no window, so it joins the
    // multithreaded apartment.
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (;;) {
        PreviewJob job;
        {
            std::unique_lock<std::mutex> lock(w->mutex);
            w->wake.wait(lock, [&]() { return w->stop.load() || w->hasJob; });
            if (w->stop.load()) break;
            job = std::move(w->job);
            w->job = PreviewJob();
            w->hasJob = false;
            w->busy = true;
            if (w->delayMs > 0) {
                const uint64_t waitFor = job.generation;
                w->wake.wait_for(lock, std::chrono::milliseconds(w->delayMs),
                    [&]() { return w->stop.load() || w->wanted.load() != waitFor; });
            }
        }

        const uint64_t gen = job.generation;
        const std::function<bool()> stillWanted = [&w, gen]() { return !w->stop.load() && w->wanted.load() == gen; };
        auto result = std::make_unique<PreviewResult>();
        result->generation = gen;
        result->kind = job.kind;
        result->path = job.path;
        const bool read = stillWanted();
        if (read) {
            try {
                RunPreviewJob(job, *result, stillWanted);
            } catch (...) {
                result->ok = false;     // the readers catch what they throw; this is for running out of memory
            }
        }

        bool post = false;
        HWND notify = nullptr;
        {
            std::lock_guard<std::mutex> lock(w->mutex);
            w->busy = false;
            ++w->jobsFinished;
            if (read) ++w->jobsRead;
            if (stillWanted()) {
                w->result = std::move(result);
                post = true;
                notify = w->notify;
            }
            w->finished.notify_all();
        }
        result.reset();     // read for nothing: another file was selected meanwhile
        if (post && notify) PostMessageW(notify, WM_APP_PREVIEW_READY, 0, 0);
    }
    if (SUCCEEDED(com)) CoUninitialize();
}

void FileContentPane::RunPreviewJob(const PreviewJob& job, PreviewResult& out, const std::function<bool()>& keepGoing) {
    switch (job.kind) {
    case PreviewJobKind::Fetch:
        if (FtpClient::IsFtpPath(job.path)) {
            out.ok = FtpClient::DownloadFtpFileToTempCache(job.path, out.localPath, keepGoing);
        } else if (RepoBrowser::IsRepoUrl(job.path)) {
            out.ok = RepoBrowser::FetchFileToTemp(job.path, out.localPath);
        } else {
            out.ok = ArchiveExplorer::ExtractSingleEntryToTempFile(job.path, job.innerPath, out.localPath);
        }
        out.ok = out.ok && !out.localPath.empty();
        break;
    case PreviewJobKind::Pdf:
        out.ok = PdfViewer::InspectPdfFile(job.path, out.pdf);
        // A document the reader turned down is shown as unreadable, picture or not
        if (out.pdf.valid && keepGoing()) {
            PdfViewer::RenderPagePicture(job.path, 0, out.page);
        }
        break;
    case PreviewJobKind::PdfPage:
        PdfViewer::RenderPagePicture(job.path, job.page, out.page);
        out.ok = !out.page.bgra.empty();
        break;
    case PreviewJobKind::Archive:
        out.ok = ArchiveExplorer::EnumerateArchiveFolder(job.path, L"", out.archiveRoot, &out.archive);
        break;
    case PreviewJobKind::Office:
        out.ok = SpreadsheetDocViewer::InspectOfficeFile(job.path, out.office);
        break;
    case PreviewJobKind::Eda:
        out.ok = EdaViewer::InspectEdaFile(job.path, out.eda);
        break;
    case PreviewJobKind::AiModel:
        out.aiModel = InspectAiModelFile(job.path, job.ext);
        out.ok = out.aiModel.valid;
        break;
    case PreviewJobKind::Folder:
        ListFolderForPreview(job.path, out, keepGoing);
        out.ok = true;
        break;
    default:
        break;
    }
}

void FileContentPane::ListFolderForPreview(const std::wstring& folderPath, PreviewResult& out, const std::function<bool()>& keepGoing) {
    if (RepoBrowser::IsRepoUrl(folderPath)) {
        // A repository folder: RepoBrowser's listing, waited for while it is read (this runs on a worker thread)
        std::vector<FileEntry> entries;
        RepoBrowser::ListState st = RepoBrowser::GetListing(folderPath, true, Lang::EN, entries);
        for (int waited = 0; st == RepoBrowser::ListState::Loading && waited < 600 && keepGoing(); ++waited) {
            Sleep(100);
            st = RepoBrowser::GetListing(folderPath, true, Lang::EN, entries);
        }
        for (const auto& e : entries) {
            if (e.isDirectory) {
                ++out.folderCount;
            } else {
                ++out.fileCount;
                out.folderBytes += e.size;
            }
            if (out.folderItems.size() < 2500) {
                DirPreviewEntry item;
                item.name = e.name;
                item.fullPath = e.fullPath;
                item.isDirectory = e.isDirectory;
                item.size = e.size;
                if (!e.isDirectory) {
                    item.ext = e.ext;
                    item.isImage = e.isImage;
                    item.sizeStr = e.sizeStr;
                }
                item.dateStr = e.dateStr;
                out.folderItems.push_back(std::move(item));
            }
        }
        return;
    }
    std::wstring searchPattern = PathUtils::EnsureTrailingSlash(folderPath) + L"*";
    WIN32_FIND_DATAW fd = {};
    HANDLE hFind = FindFirstFileExW(
        searchPattern.c_str(),
        FindExInfoBasic,
        &fd,
        FindExSearchNameMatch,
        nullptr,
        FIND_FIRST_EX_LARGE_FETCH);
    if (hFind == INVALID_HANDLE_VALUE) {
        std::wstring arcFile, innerDir;
        if (ArchiveExplorer::SplitVirtualArchivePath(folderPath, arcFile, innerDir)) {
            std::vector<ArchiveItemEntry> arcChildren;
            if (ArchiveExplorer::EnumerateArchiveFolder(arcFile, innerDir, arcChildren)) {
                for (const auto& ac : arcChildren) {
                    if (ac.isDirectory) {
                        ++out.folderCount;
                    } else {
                        ++out.fileCount;
                        out.folderBytes += ac.uncompressedSize;
                    }
                    if (out.folderItems.size() < 2500) {
                        DirPreviewEntry item;
                        item.name = ac.name;
                        item.fullPath = PathUtils::EnsureTrailingSlash(folderPath) + ac.name;
                        item.isDirectory = ac.isDirectory;
                        item.size = ac.uncompressedSize;
                        if (!ac.isDirectory) {
                            item.ext = PathUtils::GetExtension(ac.name);
                            item.isImage = IsImageExtension(item.ext);
                            item.sizeStr = FileEngine::FormatSizeKB(ac.uncompressedSize);
                        }
                        out.folderItems.push_back(std::move(item));
                    }
                }
            }
        }
        return;
    }

    size_t seen = 0;
    do {
        if ((++seen & 255) == 0 && !keepGoing()) break;     // another file or folder was selected meanwhile
        if (fd.cFileName[0] == L'.') {
            if (fd.cFileName[1] == L'\0' || (fd.cFileName[1] == L'.' && fd.cFileName[2] == L'\0')) {
                continue;
            }
        }
        bool isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        uint64_t sz = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
        if (isDir) {
            ++out.folderCount;
        } else {
            ++out.fileCount;
            out.folderBytes += sz;
        }

        if (out.folderItems.size() < 2500) {
            DirPreviewEntry item;
            item.name = fd.cFileName;
            item.fullPath = PathUtils::EnsureTrailingSlash(folderPath) + item.name;
            item.isDirectory = isDir;
            item.size = sz;
            if (!isDir) {
                item.ext = PathUtils::GetExtension(item.name);
                item.isImage = IsImageExtension(item.ext);
                item.sizeStr = FileEngine::FormatSizeKB(sz);
            }
            item.dateStr = FileEngine::FormatFileTime(fd.ftLastWriteTime);
            out.folderItems.push_back(std::move(item));
        }
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);

    std::sort(out.folderItems.begin(), out.folderItems.end(),
        [](const DirPreviewEntry& a, const DirPreviewEntry& b) {
            if (a.isDirectory != b.isDirectory) return a.isDirectory > b.isDirectory;
            return CompareStringOrdinal(a.name.c_str(), -1, b.name.c_str(), -1, TRUE) == CSTR_LESS_THAN;
        });
}

bool FileContentPane::EnsurePreviewWorker() {
    if (m_workerThread.joinable()) return true;
    if (!m_worker) m_worker = std::make_shared<PreviewWorker>();
    {
        std::lock_guard<std::mutex> lock(m_worker->mutex);
        m_worker->notify = m_parentHwnd;
        m_worker->stop.store(false);
    }
    try {
        m_workerThread = std::thread(&FileContentPane::PreviewWorkerLoop, m_worker);
    } catch (const std::system_error&) {
        return false;
    }
    return true;
}

void FileContentPane::StartPreviewJob(PreviewJob&& job) {
    job.generation = ++m_previewGeneration;
    const uint64_t gen = job.generation;
    m_previewWanted = gen;
    m_previewWantedKind = job.kind;
    m_previewWantedPath = job.path;
    m_previewStartTick = GetTickCount64();

    if (!EnsurePreviewWorker()) {
        // No thread to be had: read it here, as it used to be
        PreviewResult result;
        result.generation = gen;
        result.kind = job.kind;
        result.path = job.path;
        try {
            RunPreviewJob(job, result, []() { return true; });
        } catch (...) {
            result.ok = false;
        }
        m_previewWanted = 0;
        m_previewWantedKind = PreviewJobKind::None;
        m_previewWantedPath.clear();
        ShowPreviewResult(result);
        return;
    }

    std::unique_ptr<PreviewResult> stale;
    bool workerFree = false;
    {
        std::lock_guard<std::mutex> lock(m_worker->mutex);
        m_worker->job = std::move(job);
        m_worker->hasJob = true;
        m_worker->wanted.store(gen);
        m_worker->delayMs = m_previewDelayForTesting;
        stale = std::move(m_worker->result);
        workerFree = !m_worker->busy;
        m_worker->wake.notify_all();
    }
    stale.reset();

    if (workerFree) {
        bool ready = false;
        {
            std::unique_lock<std::mutex> lock(m_worker->mutex);
            ready = m_worker->finished.wait_for(lock, std::chrono::milliseconds(kPreviewQuickMs), [&]() {
                return (m_worker->result && m_worker->result->generation == gen) || (!m_worker->busy && !m_worker->hasJob);
            });
        }
        if (ready) OnPreviewLoaded();
    }
}

bool FileContentPane::OnPreviewLoaded() {
    if (!m_worker) return false;
    std::unique_ptr<PreviewResult> result;
    {
        std::lock_guard<std::mutex> lock(m_worker->mutex);
        result = std::move(m_worker->result);
    }
    if (!result || m_previewWanted == 0 || result->generation != m_previewWanted) return false;
    m_previewWanted = 0;
    m_previewWantedKind = PreviewJobKind::None;
    m_previewWantedPath.clear();
    m_worker->wanted.store(0);
    ShowPreviewResult(*result);
    return true;
}

void FileContentPane::StopWaitingForPreview() {
    if (m_previewWanted == 0) return;
    m_previewWanted = 0;
    m_previewWantedKind = PreviewJobKind::None;
    m_previewWantedPath.clear();
    if (!m_worker) return;
    std::unique_ptr<PreviewResult> stale;
    {
        std::lock_guard<std::mutex> lock(m_worker->mutex);
        m_worker->hasJob = false;
        m_worker->job = PreviewJob();
        m_worker->wanted.store(0);
        stale = std::move(m_worker->result);
        m_worker->wake.notify_all();    // a job the worker is pausing over (tests) ends at once
    }
}

void FileContentPane::StopPreviewWorker() {
    StopWaitingForPreview();
    m_fetching = false;
    if (m_worker) {
        std::lock_guard<std::mutex> lock(m_worker->mutex);
        m_worker->stop.store(true);
        m_worker->hasJob = false;
        m_worker->wake.notify_all();
    }
    // A job being read is finished first: a download stops at once (it asks whether to go on), a file
    // being read takes as long as it takes, which is never longer than it used to hold the window up.
    // Waiting here also means that no PDF page is drawn after this, so the PDF library can be let go of
    // (PdfViewer::ReleaseRenderer).
    JoinServingCom(m_workerThread);
    if (m_worker) {
        std::unique_ptr<PreviewResult> stale;
        {
            std::lock_guard<std::mutex> lock(m_worker->mutex);
            stale = std::move(m_worker->result);
        }
    }
}

bool FileContentPane::IsWaitingFor(PreviewJobKind kind, const std::wstring& path) const {
    return m_previewWanted != 0 && m_previewWantedKind == kind && m_previewWantedPath == path;
}

void FileContentPane::RequestPreview(PreviewJobKind kind, const std::wstring& path, bool alreadyShown) {
    if (alreadyShown) {
        // Nothing to read. A page of this document that is being drawn is still wanted; anything else is not.
        if (!IsWaitingFor(PreviewJobKind::PdfPage, path)) StopWaitingForPreview();
        return;
    }
    if (IsWaitingFor(kind, path)) return;      // on its way already

    // What the viewer holds is of another file: it goes now, so nothing of it can be clicked meanwhile
    switch (kind) {
    case PreviewJobKind::Pdf: m_pdf.Clear(); break;
    case PreviewJobKind::Archive: m_archive.Clear(); break;
    case PreviewJobKind::Office: m_office.Clear(); break;
    case PreviewJobKind::Eda: m_eda.Clear(); break;
    case PreviewJobKind::AiModel:
        m_aiModelPath.clear();
        m_aiModelInfo = AiModelInfoSummary();
        m_aiModelScrollY = 0.0f;
        break;
    default:
        break;
    }
    PreviewJob job;
    job.kind = kind;
    job.path = path;
    job.ext = m_currentEntry.ext;
    StartPreviewJob(std::move(job));
}

void FileContentPane::RequestPdfPage(uint32_t page) {
    PreviewJob job;
    job.kind = PreviewJobKind::PdfPage;
    job.path = m_pdf.LoadedPath();
    job.page = page;
    StartPreviewJob(std::move(job));
}

void FileContentPane::ForwardPdfPageRequest() {
    uint32_t page = 0;
    if (m_pdf.TakePageRequest(page)) RequestPdfPage(page);
}

void FileContentPane::TurnPdfPageForTesting(int direction) {
    if (m_pdf.TurnPage(direction)) ForwardPdfPageRequest();
}

void FileContentPane::ShowCurrentEntry() {
    m_fetching = false;
    m_fetchFailed = false;
    if (!m_currentEntry.isDirectory && !m_currentEntry.isDrive) {
        if (FtpClient::IsFtpPath(m_currentEntry.fullPath) || RepoBrowser::IsRepoUrl(m_currentEntry.fullPath)) {
            StartFetch(m_currentEntry.fullPath, std::wstring());
            return;
        }
        std::wstring arcFile, innerPath;
        if (ArchiveExplorer::SplitVirtualArchivePath(m_currentEntry.fullPath, arcFile, innerPath) && !innerPath.empty()) {
            StartFetch(arcFile, innerPath);
            return;
        }
    }
    ActivateResolvedViewer();
}

void FileContentPane::StartFetch(const std::wstring& source, const std::wstring& innerPath) {
    // The viewer is chosen once the copy is here (some are chosen by what the file holds)
    m_fetching = true;
    m_fetchFailed = false;
    m_resolvedKind = ResolvedContentKind::None;
    m_notepad.HideWindow();
    PreviewJob job;
    job.kind = PreviewJobKind::Fetch;
    job.path = source;
    job.innerPath = innerPath;
    StartPreviewJob(std::move(job));
}

void FileContentPane::ShowPreviewResult(PreviewResult& result) {
    ++m_resultsShown;
    switch (result.kind) {
    case PreviewJobKind::Fetch:
        m_fetching = false;
        if (result.ok) {
            m_currentEntry.fullPath = result.localPath;
        } else {
            m_fetchFailed = true;
        }
        ActivateResolvedViewer();
        break;
    case PreviewJobKind::Pdf:
        m_pdf.ShowLoadedDocument(result.path, std::move(result.pdf), std::move(result.page));
        break;
    case PreviewJobKind::PdfPage:
        m_pdf.ShowPagePicture(result.path, std::move(result.page));
        break;
    case PreviewJobKind::Archive:
        m_archive.ShowLoadedArchive(result.path, std::move(result.archive), std::move(result.archiveRoot));
        break;
    case PreviewJobKind::Office:
        m_office.ShowLoadedDocument(result.path, std::move(result.office));
        break;
    case PreviewJobKind::Eda:
        m_eda.ShowLoadedBoard(result.path, std::move(result.eda));
        break;
    case PreviewJobKind::AiModel:
        m_aiModelPath = result.path;
        m_aiModelInfo = std::move(result.aiModel);
        m_aiModelScrollY = 0.0f;
        break;
    case PreviewJobKind::Folder:
        m_dirPreviewPath = result.path;
        m_dirPreviewItems = std::move(result.folderItems);
        m_dirFolderCount = result.folderCount;
        m_dirFileCount = result.fileCount;
        m_dirTotalFileBytes = result.folderBytes;
        m_dirScrollY = 0.0f;
        m_dirSelectedIdx = -1;
        m_dirHoverIdx = -1;
        break;
    default:
        break;
    }
}

FileContentPane::PreviewTestState FileContentPane::GetPreviewStateForTesting() const {
    PreviewTestState s;
    s.kind = m_resolvedKind;
    s.loading = m_previewWanted != 0;
    s.fetching = m_fetching;
    s.fetchFailed = m_fetchFailed;
    s.currentPath = m_currentEntry.fullPath;
    s.pdfPath = m_pdf.LoadedPath();
    s.pdfPages = m_pdf.PageCount();
    s.pdfCurrentPage = m_pdf.CurrentPage();
    s.pdfPicturePage = m_pdf.PicturePage();
    s.pdfPictureWidth = m_pdf.PictureWidth();
    s.archivePath = m_archive.LoadedPath();
    s.archiveEntries = m_archive.EntryCount();
    s.officePath = m_office.LoadedPath();
    s.officeValid = m_office.HasValidDocument();
    s.edaPath = m_eda.LoadedPath();
    s.edaValid = m_eda.HasValidBoard();
    s.folderPath = m_dirPreviewPath;
    s.folderItems = m_dirPreviewItems.size();
    if (m_worker) {
        std::lock_guard<std::mutex> lock(m_worker->mutex);
        s.jobsFinished = m_worker->jobsFinished;
        s.jobsRead = m_worker->jobsRead;
    }
    s.resultsShown = m_resultsShown;
    return s;
}

void FileContentPane::DrawWaitNote(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, IDWriteTextFormat* fmtCenterSmall, bool pl) {
    // For a short while the body stays empty: a preview read within a moment must not flash a note up
    const ULONGLONG waited = GetTickCount64() - m_previewStartTick;
    if (waited < kWaitNoteDelayMs) return;

    const float cx = (m_bodyRect.left + m_bodyRect.right) * 0.5f;
    const float cy = m_bodyRect.top + std::min(120.0f, std::max(40.0f, (m_bodyRect.bottom - m_bodyRect.top) * 0.3f));
    // Eight dots in a ring; the bright one goes round once in 0.8 s (the window repaints every 100 ms while
    // something is being read)
    const int head = static_cast<int>((GetTickCount64() / 100) % 8);
    for (int i = 0; i < 8; ++i) {
        const float angle = static_cast<float>(i) * 0.7853982f - 1.5707963f;
        const int behind = (head - i + 8) % 8;
        brush->SetColor(FcpColor(0x0078D7, std::max(0.18f, 1.0f - static_cast<float>(behind) * 0.12f)));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + std::cos(angle) * 13.0f, cy + std::sin(angle) * 13.0f), 2.8f, 2.8f), brush);
    }

    std::wstring text;
    if (m_fetching) {
        text = FtpClient::IsFtpPath(m_currentEntry.fullPath)
            ? (pl ? L"Pobieranie pliku z serwera FTP\x2026" : L"Downloading the file from the FTP server\x2026")
            : RepoBrowser::IsRepoUrl(m_currentEntry.fullPath)
            ? (pl ? L"Pobieranie pliku z repozytorium\x2026" : L"Downloading the file from the repository\x2026")
            : (pl ? L"Rozpakowywanie pliku z archiwum\x2026" : L"Unpacking the file from the archive\x2026");
    } else if (m_previewWantedKind == PreviewJobKind::Folder) {
        text = pl ? L"Wczytywanie zawartości folderu\x2026" : L"Reading the folder\x2026";
    } else {
        text = pl ? L"Wczytywanie podglądu\x2026" : L"Loading the preview\x2026";
    }
    text += L"\n" + m_currentEntry.name;
    const ULONGLONG seconds = waited / 1000;
    if (seconds >= 2) text += L"   \x2022   " + std::to_wstring(seconds) + L" s";
    D2D1_RECT_F textR = D2D1::RectF(m_bodyRect.left + 16.0f, cy + 24.0f, m_bodyRect.right - 16.0f, cy + 72.0f);
    brush->SetColor(FcpColor(0x475569));
    rt->DrawTextW(text.c_str(), static_cast<UINT32>(text.size()), fmtCenterSmall, textR, brush);
}

FileContentPane::~FileContentPane() {
    Shutdown();
}

void FileContentPane::Initialize(
    HWND parentHwnd,
    HINSTANCE hInstance,
    ID2D1Factory* d2dFactory,
    IDWriteFactory* dwriteFactory)
{
    m_parentHwnd = parentHwnd;
    if (dwriteFactory) {
        if (!m_fmtSmallTrim) {
            PathUtils::CreateTrimmedTextFormat(dwriteFactory, L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL, 11.0f, &m_fmtSmallTrim);
        }
        if (!m_fmtBoldTrim) {
            PathUtils::CreateTrimmedTextFormat(dwriteFactory, L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 12.0f, &m_fmtBoldTrim);
        }
    }
    m_notepad.Initialize(parentHwnd, hInstance, dwriteFactory);
    m_hex.Initialize(parentHwnd, dwriteFactory);
    m_model3D.Initialize(parentHwnd, d2dFactory);
    m_eda.Initialize(parentHwnd, d2dFactory, dwriteFactory);
    m_office.Initialize(parentHwnd, dwriteFactory);
    m_archive.Initialize(parentHwnd, dwriteFactory);
    m_pdf.Initialize(parentHwnd);
    m_pdf.SetPagesDrawnByOwner(true);       // turned pages are drawn by the preview worker
}

void FileContentPane::Shutdown() {
    StopPreviewWorker();
    m_notepad.Shutdown();
    m_hex.Shutdown();
    m_model3D.Shutdown();
    m_eda.Shutdown();
    m_office.Shutdown();
    m_archive.Shutdown();
    m_pdf.Shutdown();
    if (m_fmtSmallTrim) {
        m_fmtSmallTrim->Release();
        m_fmtSmallTrim = nullptr;
    }
    if (m_fmtBoldTrim) {
        m_fmtBoldTrim->Release();
        m_fmtBoldTrim = nullptr;
    }
}

void FileContentPane::HideNativeControls() {
    m_notepad.HideWindow();
}

void FileContentPane::LoadDirectoryPreview(const std::wstring& folderPath, bool forceReload) {
    if (!forceReload && m_dirPreviewPath == folderPath && !folderPath.empty()) {
        StopWaitingForPreview();
        return;
    }
    if (!forceReload && IsWaitingFor(PreviewJobKind::Folder, folderPath)) return;
    m_dirPreviewPath.clear();
    m_dirPreviewItems.clear();
    m_dirFolderCount = 0;
    m_dirFileCount = 0;
    m_dirTotalFileBytes = 0;
    m_dirScrollY = 0.0f;
    m_dirSelectedIdx = -1;
    m_dirHoverIdx = -1;

    if (folderPath.empty() || IsVirtualFolder(folderPath)) {
        StopWaitingForPreview();
        m_dirPreviewPath = folderPath;
        return;
    }

    // A folder on a slow disk or a network share, or inside a large archive, can take a while to list
    PreviewJob job;
    job.kind = PreviewJobKind::Folder;
    job.path = folderPath;
    StartPreviewJob(std::move(job));
}

ResolvedContentKind FileContentPane::ResolveKindForCurrentEntry() const {
    if (!m_hasEntry || m_currentEntry.fullPath.empty()) {
        return ResolvedContentKind::None;
    }
    if (m_currentEntry.isDirectory || m_currentEntry.isDrive) {
        return ResolvedContentKind::DirectoryInfo;
    }

    if (m_userTabMode == FileContentTabMode::Notepad) {
        return ResolvedContentKind::NotepadEditor;
    }
    if (m_userTabMode == FileContentTabMode::Hex) {
        return ResolvedContentKind::HexInspector;
    }
    if (m_userTabMode == FileContentTabMode::Model3D) {
        return ResolvedContentKind::Model3DViewport;
    }
    if (m_userTabMode == FileContentTabMode::EdaPcb) {
        return ResolvedContentKind::EdaViewport;
    }
    if (m_userTabMode == FileContentTabMode::Office) {
        return ResolvedContentKind::OfficeDocument;
    }
    if (m_userTabMode == FileContentTabMode::Archive) {
        return ResolvedContentKind::ArchiveSubExplorer;
    }
    if (m_userTabMode == FileContentTabMode::Pdf) {
        return ResolvedContentKind::PdfDocument;
    }
    if (m_userTabMode == FileContentTabMode::AiModel) {
        return ResolvedContentKind::AiModelInspector;
    }

    // Auto detection based on file type & content
    const std::wstring& ext = m_currentEntry.ext;
    if (IsAiModelExtension(ext)) {
        return ResolvedContentKind::AiModelInspector;
    }
    if (PdfViewer::IsPdfExtension(ext)) {
        return ResolvedContentKind::PdfDocument;
    }
    if (ext == L".dxf") {
        if (Model3DViewer::IsLikely3DDxfFile(m_currentEntry.fullPath)) {
            return ResolvedContentKind::Model3DViewport;
        }
        return ResolvedContentKind::EdaViewport;
    }
    if (ext == L".raw" && !EdaViewer::IsLikelySpiceRawFile(m_currentEntry.fullPath)) {
        return ResolvedContentKind::HexInspector;
    }
    if (ext == L".def" && !EdaViewer::IsLikelyAsicDefFile(m_currentEntry.fullPath)) {
        return ResolvedContentKind::NotepadEditor;
    }
    if (ext == L".json" && !EdaViewer::IsLikelyEasyEdaJsonFile(m_currentEntry.fullPath)) {
        return ResolvedContentKind::NotepadEditor;
    }
    if (ext == L".lib" && !EdaViewer::IsLikelyLibertyOrEdaSdfFile(m_currentEntry.fullPath, ext)) {
        if (ArchiveExplorer::IsArchiveExtension(ext)) {
            return ResolvedContentKind::ArchiveSubExplorer;
        }
        return ResolvedContentKind::HexInspector;
    }
    if (ext == L".sdf" && !EdaViewer::IsLikelyLibertyOrEdaSdfFile(m_currentEntry.fullPath, ext)) {
        return ResolvedContentKind::Model3DViewport;
    }
    if (ext == L".tgz" && !EdaViewer::IsLikelyOdbPlusPlusTgz(m_currentEntry.fullPath)) {
        return ResolvedContentKind::ArchiveSubExplorer;
    }
    if (ext == L".ipc") {
        std::vector<uint8_t> hdr;
        if (PathUtils::ReadFileBytes(m_currentEntry.fullPath, 16, hdr) && hdr.size() >= 8 &&
            (std::memcmp(hdr.data(), "ARROW1", 6) == 0 ||
             (hdr[0] == 0xFF && hdr[1] == 0xFF && hdr[2] == 0xFF && hdr[3] == 0xFF))) {
            return ResolvedContentKind::OfficeDocument;
        }
    }
    if (EdaViewer::IsEdaExtension(ext)) {
        return ResolvedContentKind::EdaViewport;
    }
    if (ext == L".pdb") {
        std::vector<uint8_t> hdr;
        if (PathUtils::ReadFileBytes(m_currentEntry.fullPath, 32, hdr) &&
            hdr.size() >= 19 && std::memcmp(hdr.data(), "Microsoft C/C++ MSF", 19) == 0) {
            return ResolvedContentKind::OfficeDocument;
        }
        return ResolvedContentKind::Model3DViewport;
    }
    if (ext == L".fit") {
        std::vector<uint8_t> hdr;
        if (PathUtils::ReadFileBytes(m_currentEntry.fullPath, 16, hdr) &&
            hdr.size() >= 12 && std::memcmp(hdr.data() + 8, ".FIT", 4) == 0) {
            return ResolvedContentKind::OfficeDocument;
        }
        return ResolvedContentKind::ImagePreview;
    }
    if (ext == L".dat") {
        std::vector<uint8_t> hdr;
        if (PathUtils::ReadFileBytes(m_currentEntry.fullPath, 8, hdr) &&
            hdr.size() >= 4 && std::memcmp(hdr.data(), "regf", 4) == 0) {
            return ResolvedContentKind::OfficeDocument;
        }
    }
    if (ext == L".res") {
        std::vector<uint8_t> hdr;
        if (PathUtils::ReadFileBytes(m_currentEntry.fullPath, 32, hdr) && hdr.size() >= 4) {
            if (std::memcmp(hdr.data(), "RSRC", 4) == 0 || std::memcmp(hdr.data(), "RSCC", 4) == 0 ||
                std::memcmp(hdr.data(), "[gd_", 4) == 0) {
                return ResolvedContentKind::Model3DViewport;
            }
        }
        return ResolvedContentKind::HexInspector;
    }
    if (ext == L".mod") {
        std::vector<uint8_t> hdr;
        if (PathUtils::ReadFileBytes(m_currentEntry.fullPath, 16, hdr) && hdr.size() >= 8 &&
            (std::memcmp(hdr.data(), "MOD V1.", 7) == 0 || std::memcmp(hdr.data(), "ERF V1.", 7) == 0)) {
            return ResolvedContentKind::ArchiveSubExplorer;
        }
        return ResolvedContentKind::OfficeDocument;
    }
    if (ext == L".uasset" || ext == L".umap") {
        std::vector<uint8_t> hdr;
        if (PathUtils::ReadFileBytes(m_currentEntry.fullPath, 65536, hdr)) {
            auto uKind = Formats::ClassifyUnrealPackageMemory(hdr.data(), hdr.size());
            if (uKind == Formats::UnrealPackageAssetKind::StaticMesh3D) return ResolvedContentKind::Model3DViewport;
            if (uKind == Formats::UnrealPackageAssetKind::Texture2D)    return ResolvedContentKind::ImagePreview;
        }
        return ResolvedContentKind::OfficeDocument;
    }
    if (ext == L".shp" || ext == L".geojson") {
        if (Model3DViewer::IsLikely3DGeoOrDemFile(m_currentEntry.fullPath, ext)) {
            return ResolvedContentKind::Model3DViewport;
        }
        return ResolvedContentKind::OfficeDocument;
    }
    if ((ext == L".tif" || ext == L".tiff") &&
        Model3DViewer::IsLikely3DGeoOrDemFile(m_currentEntry.fullPath, ext)) {
        return ResolvedContentKind::Model3DViewport;
    }
    if (ext == L".tex") {
        std::vector<uint8_t> hdr;
        if (PathUtils::ReadFileBytes(m_currentEntry.fullPath, 8, hdr) && hdr.size() >= 4 &&
            (std::memcmp(hdr.data(), "TEX\0", 4) == 0 || std::memcmp(hdr.data(), "\0XET", 4) == 0)) {
            return ResolvedContentKind::ImagePreview;
        }
    }
    if (ext == L".wad") {
        std::vector<uint8_t> hdr;
        if (PathUtils::ReadFileBytes(m_currentEntry.fullPath, 8, hdr) && hdr.size() >= 4 &&
            (std::memcmp(hdr.data(), "WAD2", 4) == 0 || std::memcmp(hdr.data(), "WAD3", 4) == 0)) {
            return ResolvedContentKind::ImagePreview;
        }
        return ResolvedContentKind::ArchiveSubExplorer;
    }
    if (ext == L".nc") {
        std::vector<uint8_t> hdr;
        if (PathUtils::ReadFileBytes(m_currentEntry.fullPath, 560, hdr)) {
            if ((hdr.size() >= 4 && std::memcmp(hdr.data(), "CDF", 3) == 0 && (hdr[3] == 1 || hdr[3] == 2 || hdr[3] == 5)) ||
                (hdr.size() >= 8 && std::memcmp(hdr.data(), "\x89HDF\r\n\x1A\n", 8) == 0) ||
                (hdr.size() >= 520 && std::memcmp(hdr.data() + 512, "\x89HDF\r\n\x1A\n", 8) == 0)) {
                return ResolvedContentKind::OfficeDocument;
            }
        }
        return ResolvedContentKind::Model3DViewport;
    }
    if (ext == L".map" && !Model3DViewer::IsLikelyQuakeMapFile(m_currentEntry.fullPath)) {
        if (NotepadViewer::IsLikelyTextFile(m_currentEntry.fullPath, ext, m_currentEntry.size)) {
            return ResolvedContentKind::NotepadEditor;
        }
        return ResolvedContentKind::HexInspector;
    }
    if (Model3DViewer::Is3DModelExtension(ext)) {
        return ResolvedContentKind::Model3DViewport;
    }
    if (ArchiveExplorer::IsArchiveExtension(ext) || ArchiveExplorer::IsArchiveByContent(m_currentEntry.fullPath, ext)) {
        return ResolvedContentKind::ArchiveSubExplorer;
    }
    if (m_currentEntry.isImage) {
        return ResolvedContentKind::ImagePreview;
    }
    if (m_currentEntry.isVideo || m_currentEntry.isAudio) {
        return ResolvedContentKind::MediaPreview;
    }
    if (SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(ext)) {
        return ResolvedContentKind::OfficeDocument;
    }
    if (NotepadViewer::IsLikelyTextFile(m_currentEntry.fullPath, ext, m_currentEntry.size)) {
        return ResolvedContentKind::NotepadEditor;
    }
    return ResolvedContentKind::HexInspector;
}

void FileContentPane::ActivateResolvedViewer() {
    if (m_fetching || m_fetchFailed) {
        // The selected file is still on its way here, or could not be fetched: no viewer for it (yet)
        m_resolvedKind = ResolvedContentKind::None;
        m_notepad.HideWindow();
        return;
    }
    m_resolvedKind = ResolveKindForCurrentEntry();
    if (m_resolvedKind != ResolvedContentKind::NotepadEditor) {
        m_notepad.HideWindow();
    }

    if (!m_hasEntry) {
        StopWaitingForPreview();
        return;
    }

    if (m_currentEntry.isDirectory || m_currentEntry.isDrive) {
        LoadDirectoryPreview(m_currentEntry.fullPath, false);
        return;
    }

    // The readers that can take a while run on the worker (RequestPreview). The others read a little of the
    // file, or have a thread of their own (3D).
    const std::wstring loadPath = m_currentEntry.fullPath;
    switch (m_resolvedKind) {
    case ResolvedContentKind::NotepadEditor:
        StopWaitingForPreview();
        m_notepad.LoadFile(loadPath, false);
        break;
    case ResolvedContentKind::HexInspector:
        StopWaitingForPreview();
        m_hex.LoadFile(loadPath, false);
        break;
    case ResolvedContentKind::Model3DViewport:
        StopWaitingForPreview();
        m_model3D.LoadFile(loadPath, false);
        break;
    case ResolvedContentKind::EdaViewport:
        RequestPreview(PreviewJobKind::Eda, loadPath, m_eda.IsShowing(loadPath));
        break;
    case ResolvedContentKind::OfficeDocument:
        RequestPreview(PreviewJobKind::Office, loadPath, m_office.IsShowing(loadPath));
        break;
    case ResolvedContentKind::ArchiveSubExplorer:
        RequestPreview(PreviewJobKind::Archive, loadPath, m_archive.IsShowing(loadPath));
        break;
    case ResolvedContentKind::PdfDocument:
        if (m_pdf.IsShowing(loadPath) && m_pdf.IsWaitingForPagePicture() && !IsWaitingFor(PreviewJobKind::PdfPage, loadPath)) {
            // A page turned to just before another file was looked at was never drawn: it is drawn now
            RequestPdfPage(m_pdf.CurrentPage());
        } else {
            RequestPreview(PreviewJobKind::Pdf, loadPath, m_pdf.IsShowing(loadPath));
        }
        break;
    case ResolvedContentKind::AiModelInspector:
        RequestPreview(PreviewJobKind::AiModel, loadPath, !m_aiModelPath.empty() && m_aiModelPath == loadPath);
        break;
    case ResolvedContentKind::ImagePreview:
        StopWaitingForPreview();
        ShowPictureFacts(loadPath);
        break;
    default:
        StopWaitingForPreview();
        break;
    }
}

void FileContentPane::ShowPictureFacts(const std::wstring& path) {
    if (m_imgMetaPath == path) return;
    m_imgMetaPath = path;
    m_imgMeta = InspectImageMetadata(path);
    m_imgPage = 0;
    m_imgPages = 1;
}

uint32_t FileContentPane::ShownPicturePage(const std::wstring& path) const {
    return m_imgMetaPath == path ? m_imgPage : 0u;
}

// (A parent's listing learns a subfolder's new write time only once a handle on that subfolder closes, so the
// write-time check in SyncToSelection can miss a change that F5 must not)
void FileContentPane::ReloadShownFolder() {
    if (!m_hasEntry || m_resolvedKind != ResolvedContentKind::DirectoryInfo || m_dirPreviewPath.empty()) return;
    const std::wstring folder = m_dirPreviewPath;     // a copy: LoadDirectoryPreview clears m_dirPreviewPath first
    LoadDirectoryPreview(folder, true);
}

void FileContentPane::SyncToSelection(const FileEntry* entry, bool paneVisible) {
    if (!paneVisible) {
        HideNativeControls();
        return;
    }
    if (!entry) {
        m_hasEntry = false;
        m_currentEntry = {};
        m_inspectingChildOfFolder = false;
        m_resolvedKind = ResolvedContentKind::None;
        m_fetching = false;
        m_fetchFailed = false;
        StopWaitingForPreview();
        HideNativeControls();
        return;
    }

    bool changedPath = (!m_hasEntry || m_rootFolderEntry.fullPath != entry->fullPath);
    // A folder is listed again when it is selected anew, and when its write time has moved since it was listed
    // (something in it was added, deleted or renamed; F5 and the folder watcher's refresh bring the new time). The
    // pane used to keep the listing of the last time that folder was shown, with subfolders long deleted (forum #53).
    const bool isFolder = entry->isDirectory || entry->isDrive;
    const bool folderChanged = !changedPath && isFolder &&
        (m_rootFolderEntry.writeTime.dwLowDateTime != entry->writeTime.dwLowDateTime ||
         m_rootFolderEntry.writeTime.dwHighDateTime != entry->writeTime.dwHighDateTime);
    m_hasEntry = true;
    if (changedPath) {
        m_currentEntry = *entry;
        m_rootFolderEntry = *entry;
        m_inspectingChildOfFolder = false;
        m_userTabMode = FileContentTabMode::Auto;
        if (isFolder) m_dirPreviewPath.clear();
        // A file inside an archive (C:\path\test.zip\src\main.cpp) or on an FTP server (ftp://...) is
        // first copied to a local preview file, so that every viewer works on it
        ShowCurrentEntry();
        return;
    }
    if (folderChanged) {
        m_rootFolderEntry = *entry;
        if (!m_inspectingChildOfFolder) m_currentEntry = *entry;
        m_dirPreviewPath.clear();       // a folder opened inside the pane is listed again too
    }
    ActivateResolvedViewer();
}

void FileContentPane::Draw(
    ID2D1RenderTarget* rt,
    ID2D1SolidColorBrush* brush,
    IDWriteTextFormat* fmtRegular,
    IDWriteTextFormat* fmtSmall,
    IDWriteTextFormat* fmtBold,
    IDWriteTextFormat* fmtCenterSmall,
    ImageCache& imageCache,
    MediaPlayer& mediaPlayer,
    const D2D1_RECT_F& rect,
    bool draggingSplitter,
    Lang lang,
    D2D1_POINT_2F mousePt,
    D2D1_RECT_F& outMediaSeekBarRect)
{
    m_paneRect = rect;
    m_headerHits.clear();
    m_mediaVolumeArea = {};
    const bool pl = (lang == Lang::PL);

    if (rect.right <= rect.left + 40.0f || rect.bottom <= rect.top + 40.0f) {
        HideNativeControls();
        return;
    }

    // 1. Left Splitter Bar (5px draggable grip) + Pane Background
    float splitW = 5.0f;
    D2D1_RECT_F splitR = D2D1::RectF(rect.left, rect.top, rect.left + splitW, rect.bottom);
    D2D1_RECT_F innerR = D2D1::RectF(rect.left + splitW, rect.top, rect.right, rect.bottom);

    brush->SetColor(draggingSplitter ? FcpColor(0xCCE8FF) : FcpColor(0xF1F5F9));
    rt->FillRectangle(splitR, brush);
    brush->SetColor(draggingSplitter ? FcpColor(0x0078D7) : FcpColor(0xCBD5E1));
    rt->DrawLine(D2D1::Point2F(splitR.left + 0.5f, splitR.top), D2D1::Point2F(splitR.left + 0.5f, splitR.bottom), brush, 1.0f);
    rt->DrawLine(D2D1::Point2F(splitR.right - 0.5f, splitR.top), D2D1::Point2F(splitR.right - 0.5f, splitR.bottom), brush, 1.0f);
    float gripCy = (splitR.top + splitR.bottom) * 0.5f;
    float gripCx = (splitR.left + splitR.right) * 0.5f;
    brush->SetColor(FcpColor(0x64748B));
    for (int g = -2; g <= 2; ++g) {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(gripCx, gripCy + g * 5.0f), 1.2f, 1.2f), brush);
    }

    brush->SetColor(FcpColor(0xFFFFFF));
    rt->FillRectangle(innerR, brush);

    // 2. Top Header Bar (34px: File title on left + Mode Switcher Tabs [Auto] [Notatnik] [Hex] [3D] [X] on right)
    float hdrH = 34.0f;
    D2D1_RECT_F hdrR = D2D1::RectF(innerR.left, innerR.top, innerR.right, innerR.top + hdrH);
    brush->SetColor(FcpColor(0xEFF6FF));
    rt->FillRectangle(hdrR, brush);
    brush->SetColor(FcpColor(0x0078D7));
    rt->FillRectangle(D2D1::RectF(hdrR.left, hdrR.top, hdrR.right, hdrR.top + 2.5f), brush);
    brush->SetColor(FcpColor(0xCBD5E1));
    rt->DrawLine(D2D1::Point2F(hdrR.left, hdrR.bottom - 0.5f), D2D1::Point2F(hdrR.right, hdrR.bottom - 0.5f), brush, 1.0f);

    float rx = hdrR.right - 5.0f;
    auto drawTabPill = [&](int id, float w, const wchar_t* label, bool active, bool isClose = false) {
        rx -= w;
        D2D1_RECT_F br = D2D1::RectF(rx, hdrR.top + 6.0f, rx + w, hdrR.bottom - 5.0f);
        m_headerHits.push_back({ id, br });
        bool hov = (m_hoverHeaderBtn == id);
        if (isClose) {
            if (hov) {
                brush->SetColor(FcpColor(0xFEE2E2));
                rt->FillRoundedRectangle(D2D1::RoundedRect(br, 3.0f, 3.0f), brush);
            }
            brush->SetColor(hov ? FcpColor(0xDC2626) : FcpColor(0x475569));
        } else {
            brush->SetColor(active ? FcpColor(0x0078D7) : (hov ? FcpColor(0xDBEAFE) : FcpColor(0xFFFFFF)));
            rt->FillRoundedRectangle(D2D1::RoundedRect(br, 3.0f, 3.0f), brush);
            brush->SetColor(active ? FcpColor(0x005A9E) : FcpColor(0x93C5FD));
            rt->DrawRoundedRectangle(D2D1::RoundedRect(br, 3.0f, 3.0f), brush, 1.0f);
            brush->SetColor(active ? PathUtils::ColorFromRgb(0xFFFFFF) : FcpColor(0x1E3A8A));    // white on the blue fill in both themes
        }
        fmtSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        rt->DrawTextW(label, static_cast<UINT32>(wcslen(label)), fmtSmall, br, brush);
        fmtSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        rx -= 3.0f;
    };

    drawTabPill(HBTN_CLOSE_PANE, 22.0f, L"\x2715", false, true);
    if (m_hasEntry && !m_currentEntry.isDirectory && !m_currentEntry.isDrive) {
        drawTabPill(HBTN_CALC_HASH, pl ? 54.0f : 48.0f, pl ? L"# Suma" : L"# Hash", !m_hashFilePath.empty() && m_hashFilePath == m_currentEntry.fullPath);
        bool isAiExt = IsAiModelExtension(m_currentEntry.ext);
        if (isAiExt || m_resolvedKind == ResolvedContentKind::AiModelInspector) {
            drawTabPill(HBTN_TAB_AIMODEL, 64.0f, L"AI Model", m_resolvedKind == ResolvedContentKind::AiModelInspector);
        }
        bool isPdfExt = PdfViewer::IsPdfExtension(m_currentEntry.ext);
        if (isPdfExt || m_resolvedKind == ResolvedContentKind::PdfDocument) {
            const bool djvu = m_currentEntry.ext == L".djvu" || m_currentEntry.ext == L".djv";
            drawTabPill(HBTN_TAB_PDF, 42.0f, djvu ? L"DjVu" : L"PDF", m_resolvedKind == ResolvedContentKind::PdfDocument);
        }
        bool isArchiveExt = ArchiveExplorer::IsArchiveExtension(m_currentEntry.ext);
        if (isArchiveExt || m_resolvedKind == ResolvedContentKind::ArchiveSubExplorer) {
            drawTabPill(HBTN_TAB_ARCHIVE, pl ? 62.0f : 54.0f, pl ? L"Archiwum" : L"Archive", m_resolvedKind == ResolvedContentKind::ArchiveSubExplorer);
        }
        bool isOfficeExt = SpreadsheetDocViewer::IsSpreadsheetOrDocExtension(m_currentEntry.ext);
        if (isOfficeExt || m_resolvedKind == ResolvedContentKind::OfficeDocument) {
            drawTabPill(HBTN_TAB_OFFICE, pl ? 58.0f : 52.0f, pl ? L"Tabela/Doc" : L"Sheet/Doc", m_resolvedKind == ResolvedContentKind::OfficeDocument);
        }
        bool isEdaExt = EdaViewer::IsEdaExtension(m_currentEntry.ext);
        if (isEdaExt || m_resolvedKind == ResolvedContentKind::EdaViewport) {
            drawTabPill(HBTN_TAB_EDA, 52.0f, L"PCB/EDA", m_resolvedKind == ResolvedContentKind::EdaViewport);
        }
        bool is3DExt = Model3DViewer::Is3DModelExtension(m_currentEntry.ext);
        if (is3DExt || m_resolvedKind == ResolvedContentKind::Model3DViewport) {
            drawTabPill(HBTN_TAB_3D, 40.0f, L"3D", m_resolvedKind == ResolvedContentKind::Model3DViewport);
        }
        drawTabPill(HBTN_TAB_HEX,     44.0f, L"Hex", m_resolvedKind == ResolvedContentKind::HexInspector);
        drawTabPill(HBTN_TAB_NOTEPAD, pl ? 64.0f : 56.0f, pl ? L"Notatnik" : L"Text", m_resolvedKind == ResolvedContentKind::NotepadEditor);
        drawTabPill(HBTN_TAB_AUTO,    44.0f, L"Auto", m_userTabMode == FileContentTabMode::Auto);
        if (m_inspectingChildOfFolder) {
            bool fromArc = ArchiveExplorer::IsArchiveExtension(m_rootFolderEntry.ext);
            drawTabPill(HBTN_DIR_BACK_TO_FOLDER, pl ? 78.0f : 72.0f,
                fromArc ? (pl ? L"\x2190 Archiwum" : L"\x2190 Archive") : (pl ? L"\x2190 Folder" : L"\x2190 Folder"), false);
        }
    } else if (m_hasEntry && (m_currentEntry.isDirectory || m_currentEntry.isDrive)) {
        drawTabPill(HBTN_DIR_ENTER, pl ? 98.0f : 92.0f, pl ? L"Otwórz folder \x2794" : L"Open folder \x2794", false);
        if (m_inspectingChildOfFolder) {
            drawTabPill(HBTN_DIR_BACK_TO_FOLDER, pl ? 68.0f : 62.0f, pl ? L"\x2191 Wstecz" : L"\x2191 Back", false);
        }
    }

    std::wstring hdrTitle;
    if (!m_hasEntry) {
        hdrTitle = pl ? L"Podgląd zawartości pliku" : L"File Content Inspector";
    } else if (m_currentEntry.isDirectory || m_currentEntry.isDrive) {
        hdrTitle = L"\xD83D\xDCC1 " + m_currentEntry.name;
    } else {
        hdrTitle = L"\xD83D\xDCC4 " + m_currentEntry.name;
        if (!m_currentEntry.sizeStr.empty()) hdrTitle += L"  (" + m_currentEntry.sizeStr + L")";   // not known for a git file
    }
    IDWriteTextFormat* smallTrim = m_fmtSmallTrim ? m_fmtSmallTrim : fmtSmall;
    IDWriteTextFormat* boldTrim  = m_fmtBoldTrim ? m_fmtBoldTrim : fmtBold;

    D2D1_RECT_F titleR = D2D1::RectF(hdrR.left + 8.0f, hdrR.top + 2.0f, std::max(hdrR.left + 20.0f, rx - 4.0f), hdrR.bottom);
    brush->SetColor(FcpColor(0x0F172A));
    // Cut at the first mode button: a long name used to be drawn over the buttons
    PathUtils::DrawSingleLineClipped(rt, hdrTitle, boldTrim, titleR, brush, m_lineScratch);

    m_bodyRect = D2D1::RectF(innerR.left, hdrR.bottom, innerR.right, innerR.bottom);

    // Optional Checksum Banner (CRC32 + Hash64 + SHA-256) when computed for the current file
    if (m_hasEntry && !m_currentEntry.isDirectory && !m_hashSummary.empty() && m_hashFilePath == m_currentEntry.fullPath) {
        D2D1_RECT_F hashBar = D2D1::RectF(m_bodyRect.left, m_bodyRect.top, m_bodyRect.right, m_bodyRect.top + 24.0f);
        m_bodyRect.top += 24.0f;
        brush->SetColor(FcpColor(0xF0FDF4));
        rt->FillRectangle(hashBar, brush);
        brush->SetColor(FcpColor(0x86EFAC));
        rt->DrawLine(D2D1::Point2F(hashBar.left, hashBar.bottom - 0.5f), D2D1::Point2F(hashBar.right, hashBar.bottom - 0.5f), brush, 1.0f);
        brush->SetColor(FcpColor(0x166534));
        D2D1_RECT_F hTxt = D2D1::RectF(hashBar.left + 8.0f, hashBar.top + 2.0f, hashBar.right - 8.0f, hashBar.bottom - 2.0f);
        PathUtils::DrawSingleLineClipped(rt, m_hashSummary, smallTrim, hTxt, brush, m_lineScratch);
    }

    // 3. Dispatch Body Rendering to the active specialized viewer
    if (m_resolvedKind != ResolvedContentKind::NotepadEditor) {
        m_notepad.HideWindow();
    }

    if (m_fetchFailed) {
        const std::wstring failMsg = FtpClient::IsFtpPath(m_currentEntry.fullPath)
            ? (pl ? L"Nie udało się pobrać tego pliku z serwera FTP." : L"Could not download this file from the FTP server.")
            : RepoBrowser::IsRepoUrl(m_currentEntry.fullPath)
            ? (pl ? L"Nie udało się pobrać tego pliku z repozytorium." : L"Could not download this file from the repository.")
            : (pl ? L"Nie udało się rozpakować tego pliku z archiwum." : L"Could not unpack this file from the archive.");
        D2D1_RECT_F failR = D2D1::RectF(m_bodyRect.left + 20.0f, m_bodyRect.top + 40.0f, m_bodyRect.right - 20.0f, m_bodyRect.bottom - 40.0f);
        brush->SetColor(FcpColor(0x64748B));
        rt->DrawTextW(failMsg.c_str(), static_cast<UINT32>(failMsg.size()), fmtCenterSmall, failR, brush);
        return;
    }
    if (BodyShowsWaitNote()) {
        DrawWaitNote(rt, brush, fmtCenterSmall, pl);
        return;
    }

    switch (m_resolvedKind) {
    case ResolvedContentKind::None: {
        std::wstring emptyMsg = pl
            ? L"Zaznacz dowolny plik lub folder na liście po lewej stronie,\naby zobaczyć jego zawartość (Notatnik, Hex, 3D, podgląd folderu lub multimedia)."
            : L"Select any file or folder in the list on the left\nto view its content (Notepad, Hex, 3D, Folder Sub-Explorer, or Media).";
        D2D1_RECT_F msgR = D2D1::RectF(m_bodyRect.left + 20.0f, m_bodyRect.top + 40.0f, m_bodyRect.right - 20.0f, m_bodyRect.bottom - 40.0f);
        brush->SetColor(FcpColor(0x64748B));
        rt->DrawTextW(emptyMsg.c_str(), static_cast<UINT32>(emptyMsg.size()), fmtCenterSmall, msgR, brush);
        break;
    }

    case ResolvedContentKind::DirectoryInfo: {
        // Folder Summary Banner (30px) + Column Header (22px) + Scrollable Folder Content List
        float bannerH = 30.0f;
        float colHdrH = 22.0f;
        D2D1_RECT_F bannerR = D2D1::RectF(m_bodyRect.left, m_bodyRect.top, m_bodyRect.right, m_bodyRect.top + bannerH);
        brush->SetColor(FcpColor(0xF8FAFC));
        rt->FillRectangle(bannerR, brush);
        brush->SetColor(FcpColor(0xE2E8F0));
        rt->DrawLine(D2D1::Point2F(bannerR.left, bannerR.bottom - 0.5f), D2D1::Point2F(bannerR.right, bannerR.bottom - 0.5f), brush, 1.0f);

        wchar_t sumBuf[256] = {};
        std::wstring bytesStr = PathUtils::FormatByteSize(m_dirTotalFileBytes);
        if (RepoBrowser::IsRepoUrl(m_dirPreviewPath) && RepoBrowser::GuessKind(m_dirPreviewPath) == RepoBrowser::Kind::Git) {
            bytesStr = pl ? L"nieznany (git)" : L"not known (git)";     // a blobless clone does not know file sizes
        }
        swprintf_s(sumBuf,
            pl ? L"Zawartość: %zu folderów, %zu plików   \x2022   Rozmiar plików: %s   (2\xD7klik = otwórz)"
               : L"Contents: %zu folders, %zu files   \x2022   Files size: %s   (double-click = open)",
            m_dirFolderCount, m_dirFileCount, bytesStr.c_str());
        brush->SetColor(FcpColor(0x334155));
        PathUtils::DrawSingleLineClipped(rt, sumBuf, smallTrim,
            D2D1::RectF(bannerR.left + 10.0f, bannerR.top, bannerR.right - 10.0f, bannerR.bottom), brush, m_lineScratch);

        D2D1_RECT_F colR = D2D1::RectF(m_bodyRect.left, bannerR.bottom, m_bodyRect.right, bannerR.bottom + colHdrH);
        brush->SetColor(FcpColor(0xF1F5F9));
        rt->FillRectangle(colR, brush);
        brush->SetColor(FcpColor(0xCBD5E1));
        rt->DrawLine(D2D1::Point2F(colR.left, colR.bottom - 0.5f), D2D1::Point2F(colR.right, colR.bottom - 0.5f), brush, 1.0f);

        float scrollW = 12.0f;
        float listRight = m_bodyRect.right - scrollW;
        float sizeColW = 78.0f;
        float dateColW = 108.0f;
        float nameColRight = std::max(colR.left + 80.0f, listRight - sizeColW - dateColW);

        brush->SetColor(FcpColor(0x475569));
        PathUtils::DrawSingleLineClipped(rt, pl ? L"Nazwa" : L"Name", boldTrim,
            D2D1::RectF(colR.left + 10.0f, colR.top, nameColRight - 4.0f, colR.bottom), brush, m_lineScratch);
        if (nameColRight + dateColW <= listRight) {
            PathUtils::DrawSingleLineClipped(rt, pl ? L"Data modyfikacji" : L"Date modified", boldTrim,
                D2D1::RectF(nameColRight + 4.0f, colR.top, nameColRight + dateColW - 4.0f, colR.bottom), brush, m_lineScratch);
        }
        boldTrim->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
        PathUtils::DrawSingleLineClipped(rt, pl ? L"Rozmiar" : L"Size", boldTrim,
            D2D1::RectF(listRight - sizeColW, colR.top, listRight - 8.0f, colR.bottom), brush, m_lineScratch);
        boldTrim->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);

        m_dirListRect = D2D1::RectF(m_bodyRect.left, colR.bottom, listRight, m_bodyRect.bottom);
        float rowH = 22.0f;
        float listH = std::max(1.0f, m_dirListRect.bottom - m_dirListRect.top);
        float totalContentH = static_cast<float>(m_dirPreviewItems.size()) * rowH;
        float maxScroll = std::max(0.0f, totalContentH - listH);
        m_dirScrollY = std::clamp(m_dirScrollY, 0.0f, maxScroll);

        if (m_dirPreviewItems.empty()) {
            const wchar_t* emptyDirLbl = pl ? L"(Ten folder jest pusty)" : L"(This folder is empty)";
            brush->SetColor(FcpColor(0x94A3B8));
            rt->DrawTextW(emptyDirLbl, static_cast<UINT32>(wcslen(emptyDirLbl)), fmtCenterSmall, m_dirListRect, brush);
        } else {
            rt->PushAxisAlignedClip(m_dirListRect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            int firstIdx = std::max(0, static_cast<int>(m_dirScrollY / rowH));
            int lastIdx = std::min(static_cast<int>(m_dirPreviewItems.size()) - 1,
                                   static_cast<int>((m_dirScrollY + listH) / rowH) + 1);
            for (int i = firstIdx; i <= lastIdx; ++i) {
                const auto& item = m_dirPreviewItems[i];
                float ry = m_dirListRect.top + i * rowH - m_dirScrollY;
                D2D1_RECT_F rowR = D2D1::RectF(m_dirListRect.left, ry, m_dirListRect.right, ry + rowH);

                if (i == m_dirSelectedIdx) {
                    brush->SetColor(FcpColor(0xCCE8FF));
                    rt->FillRectangle(rowR, brush);
                    brush->SetColor(FcpColor(0x0078D7));
                    rt->DrawRectangle(D2D1::RectF(rowR.left + 0.5f, rowR.top + 0.5f, rowR.right - 0.5f, rowR.bottom - 0.5f), brush, 1.0f);
                } else if (i == m_dirHoverIdx) {
                    brush->SetColor(FcpColor(0xE5F3FF));
                    rt->FillRectangle(rowR, brush);
                } else if (i % 2 == 1) {
                    brush->SetColor(FcpColor(0xF8FAFC));
                    rt->FillRectangle(rowR, brush);
                }

                // Draw small folder or file badge
                D2D1_RECT_F icoR = D2D1::RectF(rowR.left + 8.0f, rowR.top + 4.0f, rowR.left + 21.0f, rowR.bottom - 4.0f);
                if (item.isDirectory) {
                    brush->SetColor(FcpColor(0xF59E0B));
                    rt->FillRoundedRectangle(D2D1::RoundedRect(icoR, 2.0f, 2.0f), brush);
                } else {
                    brush->SetColor(item.isImage ? FcpColor(0x10B981) : FcpColor(0x3B82F6));
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(icoR, 1.5f, 1.5f), brush, 1.2f);
                }

                brush->SetColor(FcpColor(0x0F172A));
                PathUtils::DrawSingleLineClipped(rt, item.name, fmtRegular,
                    D2D1::RectF(rowR.left + 26.0f, rowR.top, nameColRight - 4.0f, rowR.bottom), brush, m_lineScratch);

                if (nameColRight + dateColW <= listRight) {
                    brush->SetColor(FcpColor(0x64748B));
                    PathUtils::DrawSingleLineClipped(rt, item.dateStr, smallTrim,
                        D2D1::RectF(nameColRight + 4.0f, rowR.top, nameColRight + dateColW - 4.0f, rowR.bottom), brush, m_lineScratch);
                }

                if (!item.isDirectory && !item.sizeStr.empty()) {
                    brush->SetColor(FcpColor(0x475569));
                    smallTrim->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                    PathUtils::DrawSingleLineClipped(rt, item.sizeStr, smallTrim,
                        D2D1::RectF(listRight - sizeColW, rowR.top, listRight - 8.0f, rowR.bottom), brush, m_lineScratch);
                    smallTrim->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                }
            }
            rt->PopAxisAlignedClip();
        }

        // Scrollbar for Folder Content View
        m_dirScrollTrackRect = D2D1::RectF(listRight, colR.bottom, m_bodyRect.right, m_bodyRect.bottom);
        brush->SetColor(FcpColor(0xF1F5F9));
        rt->FillRectangle(m_dirScrollTrackRect, brush);
        if (totalContentH > listH) {
            float thumbH = std::max(24.0f, listH * (listH / totalContentH));
            float frac = (maxScroll > 0.0f) ? (m_dirScrollY / maxScroll) : 0.0f;
            float thumbTop = m_dirScrollTrackRect.top + frac * (listH - thumbH);
            m_dirScrollThumbRect = D2D1::RectF(m_dirScrollTrackRect.left + 2.0f, thumbTop, m_dirScrollTrackRect.right - 2.0f, thumbTop + thumbH);
            brush->SetColor(m_dirDraggingScroll ? FcpColor(0x0078D7) : FcpColor(0x94A3B8));
            rt->FillRoundedRectangle(D2D1::RoundedRect(m_dirScrollThumbRect, 3.0f, 3.0f), brush);
        } else {
            m_dirScrollThumbRect = {};
        }
        break;
    }

    case ResolvedContentKind::NotepadEditor:
        m_notepad.Draw(rt, brush, fmtRegular, fmtSmall, fmtBold, m_bodyRect, lang, mousePt);
        break;

    case ResolvedContentKind::HexInspector:
        m_hex.Draw(rt, brush, fmtRegular, fmtSmall, fmtBold, m_bodyRect, lang, mousePt);
        break;

    case ResolvedContentKind::Model3DViewport:
        m_model3D.Draw(rt, brush, fmtRegular, fmtSmall, fmtBold, m_bodyRect, lang, mousePt);
        break;

    case ResolvedContentKind::EdaViewport:
        m_eda.Draw(rt, brush, fmtRegular, fmtSmall, fmtBold, m_bodyRect, lang, mousePt);
        break;

    case ResolvedContentKind::OfficeDocument:
        m_office.Draw(rt, brush, fmtRegular, fmtSmall, fmtBold, m_bodyRect, lang, mousePt);
        break;

    case ResolvedContentKind::ArchiveSubExplorer:
        m_archive.Draw(rt, brush, fmtRegular, fmtSmall, fmtBold, m_bodyRect, lang, mousePt);
        break;

    case ResolvedContentKind::PdfDocument:
        m_pdf.Draw(rt, brush, fmtRegular, fmtSmall, fmtBold, m_bodyRect, lang, mousePt);
        break;

    case ResolvedContentKind::AiModelInspector: {
        D2D1_RECT_F cardR = D2D1::RectF(m_bodyRect.left + 12.0f, m_bodyRect.top + 12.0f, m_bodyRect.right - 12.0f, m_bodyRect.bottom - 12.0f);
        brush->SetColor(FcpColor(0xF8FAFC));
        rt->FillRoundedRectangle(D2D1::RoundedRect(cardR, 6.0f, 6.0f), brush);
        brush->SetColor(FcpColor(0xCBD5E1));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(cardR, 6.0f, 6.0f), brush, 1.0f);

        if (!m_aiModelInfo.valid) {
            m_aiModelScrollTrackRect = {};
            m_aiModelScrollThumbRect = {};
            std::wstring errMsg = pl
                ? L"Nie udało się odczytać nagłówka modelu AI (.safetensors / .gguf / .onnx)."
                : L"Could not parse AI model header (.safetensors / .gguf / .onnx).";
            brush->SetColor(FcpColor(0x64748B));
            rt->DrawTextW(errMsg.c_str(), static_cast<UINT32>(errMsg.size()), fmtCenterSmall, cardR, brush);
            break;
        }

        constexpr float aiSbW = 12.0f;
        float contentRight = std::max(cardR.left + 40.0f, cardR.right - aiSbW);
        D2D1_RECT_F cardContentR = D2D1::RectF(cardR.left, cardR.top + 1.0f, contentRight, cardR.bottom - 1.0f);
        m_aiModelScrollTrackRect = D2D1::RectF(contentRight, cardR.top + 2.0f, cardR.right - 1.0f, cardR.bottom - 2.0f);

        float totalAiH = 10.0f + 30.0f + 52.0f + static_cast<float>(m_aiModelInfo.kvRows.size()) * 22.0f + 12.0f;
        if (!m_aiModelInfo.tensors.empty()) {
            totalAiH += 10.0f + 22.0f + 23.0f + static_cast<float>(m_aiModelInfo.tensors.size()) * 20.0f;
        }
        float cardViewH = std::max(1.0f, cardR.bottom - cardR.top);
        m_aiModelMaxScrollY = std::max(0.0f, totalAiH - cardViewH);
        m_aiModelScrollY = std::clamp(m_aiModelScrollY, 0.0f, m_aiModelMaxScrollY);

        rt->PushAxisAlignedClip(cardContentR, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        float y = cardR.top + 10.0f - m_aiModelScrollY;
        float lx = cardR.left + 14.0f;
        float rxCard = contentRight - 10.0f;

        // Top badge + Copy Metadata button
        std::wstring title = L"\xD83E\xDDE0 " + m_aiModelInfo.formatName +
            (m_aiModelInfo.modelTitle.empty() ? L"" : (L"  \x2014  " + m_aiModelInfo.modelTitle));
        brush->SetColor(FcpColor(0x0F172A));
        PathUtils::DrawSingleLineClipped(rt, title, boldTrim, D2D1::RectF(lx, y, rxCard - 130.0f, y + 24.0f), brush, m_lineScratch);

        D2D1_RECT_F copyMetaBtn = D2D1::RectF(rxCard - 124.0f, y, rxCard, y + 24.0f);
        if (copyMetaBtn.bottom >= cardContentR.top && copyMetaBtn.top <= cardContentR.bottom) {
            m_headerHits.push_back({ HBTN_COPY_MODEL_META, copyMetaBtn });
        }
        bool hovCopyMeta = (m_hoverHeaderBtn == HBTN_COPY_MODEL_META);
        brush->SetColor(hovCopyMeta ? FcpColor(0xDBEAFE) : FcpColor(0xEFF6FF));
        rt->FillRoundedRectangle(D2D1::RoundedRect(copyMetaBtn, 3.5f, 3.5f), brush);
        brush->SetColor(FcpColor(0x3B82F6));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(copyMetaBtn, 3.5f, 3.5f), brush, 1.0f);
        brush->SetColor(FcpColor(0x1D4ED8));
        const wchar_t* cpLbl = pl ? L"\xD83D\xDCCB Kopiuj info" : L"\xD83D\xDCCB Copy Meta";
        fmtSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        rt->DrawTextW(cpLbl, static_cast<UINT32>(wcslen(cpLbl)), fmtSmall, copyMetaBtn, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        fmtSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        y += 30.0f;

        // Summary metrics strip
        std::wstring metrics = (pl ? L"Tensory: " : L"Tensors: ") + std::to_wstring(m_aiModelInfo.tensorCount);
        if (m_aiModelInfo.totalParameters > 0) {
            metrics += (pl ? L"   \x2022   Parametry: " : L"   \x2022   Total Params: ") +
                       FormatModelParamCount(m_aiModelInfo.totalParameters);
        }
        if (!m_aiModelInfo.arch.empty()) metrics += (pl ? L"   \x2022   Architektura: " : L"   \x2022   Arch: ") + m_aiModelInfo.arch;
        if (!m_aiModelInfo.baseModel.empty()) metrics += (pl ? L"   \x2022   Baza: " : L"   \x2022   Base: ") + m_aiModelInfo.baseModel;
        if (!m_aiModelInfo.contextLength.empty()) metrics += (pl ? L"   \x2022   Kontekst: " : L"   \x2022   Ctx: ") + m_aiModelInfo.contextLength;
        if (!m_aiModelInfo.precisionSummary.empty()) metrics += (pl ? L"   \x2022   Precyzja: " : L"   \x2022   Precision: ") + m_aiModelInfo.precisionSummary;
        if (!m_aiModelInfo.networkDimAlpha.empty()) metrics += L"   \x2022   " + m_aiModelInfo.networkDimAlpha;

        D2D1_RECT_F sumBox = D2D1::RectF(lx, y, rxCard, y + 44.0f);
        brush->SetColor(FcpColor(0xEFF6FF));
        rt->FillRoundedRectangle(D2D1::RoundedRect(sumBox, 4.0f, 4.0f), brush);
        brush->SetColor(FcpColor(0xBFDBFE));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(sumBox, 4.0f, 4.0f), brush, 1.0f);
        brush->SetColor(FcpColor(0x1E3A8A));
        DWRITE_WORD_WRAPPING prevWrap = smallTrim->GetWordWrapping();
        smallTrim->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        rt->DrawTextW(metrics.c_str(), static_cast<UINT32>(metrics.size()), smallTrim,
            D2D1::RectF(sumBox.left + 8.0f, sumBox.top + 2.0f, sumBox.right - 8.0f, sumBox.bottom - 2.0f),
            brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        smallTrim->SetWordWrapping(prevWrap);
        y += 52.0f;

        // Key-Value Metadata rows
        for (size_t i = 0; i < m_aiModelInfo.kvRows.size(); ++i) {
            if (y + 22.0f >= cardR.top && y <= cardR.bottom) {
                D2D1_RECT_F rowR = D2D1::RectF(lx, y, rxCard, y + 22.0f);
                if (i % 2 == 0) {
                    brush->SetColor(FcpColor(0xFFFFFF));
                    rt->FillRectangle(rowR, brush);
                }
                float keyW = std::min(190.0f, (rxCard - lx) * 0.42f);
                brush->SetColor(FcpColor(0x475569));
                PathUtils::DrawSingleLineClipped(rt, m_aiModelInfo.kvRows[i].first, boldTrim,
                    D2D1::RectF(lx + 6.0f, y + 1.0f, lx + keyW, y + 21.0f), brush, m_lineScratch);
                brush->SetColor(FcpColor(0x0F172A));
                PathUtils::DrawSingleLineClipped(rt, m_aiModelInfo.kvRows[i].second, smallTrim,
                    D2D1::RectF(lx + keyW + 8.0f, y + 1.0f, rxCard - 6.0f, y + 21.0f), brush, m_lineScratch);
            }
            y += 22.0f;
        }

        // Tensor Table (Name, DType, Shape, Params / Size)
        if (!m_aiModelInfo.tensors.empty()) {
            y += 10.0f;
            std::wstring tblTitle = (pl ? L"Tabela tensorów (" : L"Tensor Table (") +
                std::to_wstring(m_aiModelInfo.tensors.size()) +
                (m_aiModelInfo.tensorCount > m_aiModelInfo.tensors.size()
                    ? (L" / " + std::to_wstring(m_aiModelInfo.tensorCount))
                    : L"") + L")";
            if (y + 24.0f >= cardR.top && y <= cardR.bottom) {
                brush->SetColor(FcpColor(0x1E293B));
                PathUtils::DrawSingleLineClipped(rt, tblTitle, boldTrim,
                    D2D1::RectF(lx, y, rxCard, y + 20.0f), brush, m_lineScratch);
            }
            y += 22.0f;

            const float totalW = std::max(160.0f, rxCard - lx);
            const float cNameW  = totalW * 0.40f;
            const float cTypeW  = totalW * 0.14f;
            const float cShapeW = totalW * 0.23f;
            const float xName  = lx;
            const float xType  = xName + cNameW;
            const float xShape = xType + cTypeW;
            const float xSize  = xShape + cShapeW;

            if (y + 24.0f >= cardR.top && y <= cardR.bottom) {
                D2D1_RECT_F hdrR = D2D1::RectF(lx, y, rxCard, y + 22.0f);
                brush->SetColor(FcpColor(0xE2E8F0));
                rt->FillRoundedRectangle(D2D1::RoundedRect(hdrR, 3.0f, 3.0f), brush);
                brush->SetColor(FcpColor(0x334155));
                const wchar_t* hName  = pl ? L"Nazwa" : L"Name";
                const wchar_t* hDType = L"DType";
                const wchar_t* hShape = pl ? L"Kształt" : L"Shape";
                const wchar_t* hSize  = pl ? L"Parametry / Rozmiar" : L"Params / Size";
                PathUtils::DrawSingleLineClipped(rt, hName,  boldTrim, D2D1::RectF(xName + 6.0f,  y + 1.0f, xType - 4.0f,  y + 21.0f), brush, m_lineScratch);
                PathUtils::DrawSingleLineClipped(rt, hDType, boldTrim, D2D1::RectF(xType + 4.0f,  y + 1.0f, xShape - 4.0f, y + 21.0f), brush, m_lineScratch);
                PathUtils::DrawSingleLineClipped(rt, hShape, boldTrim, D2D1::RectF(xShape + 4.0f, y + 1.0f, xSize - 4.0f,  y + 21.0f), brush, m_lineScratch);
                PathUtils::DrawSingleLineClipped(rt, hSize,  boldTrim, D2D1::RectF(xSize + 4.0f,  y + 1.0f, rxCard - 6.0f, y + 21.0f), brush, m_lineScratch);
            }
            y += 23.0f;

            for (size_t i = 0; i < m_aiModelInfo.tensors.size(); ++i) {
                if (y + 21.0f >= cardR.top && y <= cardR.bottom) {
                    const auto& te = m_aiModelInfo.tensors[i];
                    D2D1_RECT_F trR = D2D1::RectF(lx, y, rxCard, y + 20.0f);
                    if (i % 2 == 0) {
                        brush->SetColor(FcpColor(0xFFFFFF));
                        rt->FillRectangle(trR, brush);
                    }
                    std::wstring psCell;
                    if (te.paramCount > 0 || te.byteSize > 0) {
                        psCell = std::to_wstring(te.paramCount);
                        if (te.byteSize > 0) {
                            psCell += L" (" + PathUtils::FormatByteSize(te.byteSize) + L")";
                        }
                    } else {
                        psCell = L"dynamic";
                    }
                    brush->SetColor(FcpColor(0x0F172A));
                    PathUtils::DrawSingleLineClipped(rt, te.name,  smallTrim, D2D1::RectF(xName + 6.0f,  y, xType - 4.0f,  y + 20.0f), brush, m_lineScratch);
                    brush->SetColor(FcpColor(0x1D4ED8));
                    PathUtils::DrawSingleLineClipped(rt, te.dtype, smallTrim, D2D1::RectF(xType + 4.0f,  y, xShape - 4.0f, y + 20.0f), brush, m_lineScratch);
                    brush->SetColor(FcpColor(0x334155));
                    PathUtils::DrawSingleLineClipped(rt, te.shape, smallTrim, D2D1::RectF(xShape + 4.0f, y, xSize - 4.0f,  y + 20.0f), brush, m_lineScratch);
                    brush->SetColor(FcpColor(0x475569));
                    PathUtils::DrawSingleLineClipped(rt, psCell,   smallTrim, D2D1::RectF(xSize + 4.0f,  y, rxCard - 6.0f, y + 20.0f), brush, m_lineScratch);
                }
                y += 20.0f;
            }
        }
        rt->PopAxisAlignedClip();

        // Scrollbar for AI Model Inspector
        brush->SetColor(FcpColor(0xF1F5F9));
        rt->FillRectangle(m_aiModelScrollTrackRect, brush);
        brush->SetColor(FcpColor(0xE2E8F0));
        rt->DrawLine(D2D1::Point2F(m_aiModelScrollTrackRect.left, m_aiModelScrollTrackRect.top),
                     D2D1::Point2F(m_aiModelScrollTrackRect.left, m_aiModelScrollTrackRect.bottom), brush, 0.8f);
        if (m_aiModelMaxScrollY > 0.0f && m_aiModelScrollTrackRect.bottom > m_aiModelScrollTrackRect.top + 8.0f) {
            float trackH = m_aiModelScrollTrackRect.bottom - m_aiModelScrollTrackRect.top;
            float thumbH = std::clamp(trackH * (cardViewH / std::max(1.0f, totalAiH)), 24.0f, trackH);
            float frac = m_aiModelScrollY / m_aiModelMaxScrollY;
            float thumbTop = m_aiModelScrollTrackRect.top + frac * (trackH - thumbH);
            m_aiModelScrollThumbRect = D2D1::RectF(m_aiModelScrollTrackRect.left + 2.0f, thumbTop, m_aiModelScrollTrackRect.right - 2.0f, thumbTop + thumbH);
            brush->SetColor(m_aiModelDraggingScroll ? FcpColor(0x0078D7) : FcpColor(0x94A3B8));
            rt->FillRoundedRectangle(D2D1::RoundedRect(m_aiModelScrollThumbRect, 3.0f, 3.0f), brush);
        } else {
            m_aiModelScrollThumbRect = {};
        }
        break;
    }

    case ResolvedContentKind::ImagePreview: {
        ShowPictureFacts(m_currentEntry.fullPath);
        bool hasRichMeta = (m_imgMeta.hasAiMeta || m_imgMeta.hasExif);
        float botPanelH = m_imgMeta.hasAiMeta ? 132.0f : (m_imgMeta.hasExif ? 68.0f : 42.0f);
        if (m_bodyRect.bottom - m_bodyRect.top < 240.0f) botPanelH = 42.0f;

        D2D1_RECT_F imgArea = D2D1::RectF(m_bodyRect.left + 12.0f, m_bodyRect.top + 12.0f, m_bodyRect.right - 12.0f, std::max(m_bodyRect.top + 40.0f, m_bodyRect.bottom - botPanelH - 8.0f));
        const auto pagePath = [&](uint32_t page) { return ImageCache::PagePath(m_currentEntry.fullPath, page); };
        FullImageMeta meta = imageCache.GetOrQueueFullImage(rt, pagePath(m_imgPage),
            m_imgPage > 0 ? pagePath(m_imgPage - 1) : L"", m_imgPage + 1 < m_imgPages ? pagePath(m_imgPage + 1) : L"");
        if (meta.pages > 0) m_imgPages = meta.pages;
        ID2D1Bitmap* bmp = meta.bitmap;
        if (!bmp && m_imgPage == 0) bmp = imageCache.GetOrQueueThumbnail(rt, m_currentEntry.fullPath);
        if (bmp) {
            D2D1_SIZE_F sz = bmp->GetSize();
            D2D1_RECT_F dr = PathUtils::FitRectCentered(imgArea, sz.width, sz.height);
            rt->DrawBitmap(bmp, dr);
        }

        D2D1_RECT_F botBar = D2D1::RectF(m_bodyRect.left, m_bodyRect.bottom - botPanelH, m_bodyRect.right, m_bodyRect.bottom);
        brush->SetColor(FcpColor(0xF8FAFC));
        rt->FillRectangle(botBar, brush);
        brush->SetColor(FcpColor(0xCBD5E1));
        rt->DrawLine(D2D1::Point2F(botBar.left, botBar.top), D2D1::Point2F(botBar.right, botBar.top), brush, 1.0f);

        D2D1_RECT_F toolBtn = D2D1::RectF(botBar.left + 10.0f, botBar.top + 6.0f, std::min(botBar.right - 10.0f, botBar.left + 168.0f), botBar.top + 32.0f);
        m_headerHits.push_back({ HBTN_IMG_TOOLS, toolBtn });
        bool hovTool = (m_hoverHeaderBtn == HBTN_IMG_TOOLS);
        brush->SetColor(hovTool ? FcpColor(0xDBEAFE) : FcpColor(0xEFF6FF));
        rt->FillRoundedRectangle(D2D1::RoundedRect(toolBtn, 3.5f, 3.5f), brush);
        brush->SetColor(hovTool ? FcpColor(0x0067B8) : FcpColor(0x93C5FD));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(toolBtn, 3.5f, 3.5f), brush, 1.0f);
        brush->SetColor(FcpColor(0x1D4ED8));
        const wchar_t* toolLbl = pl ? L"\xD83D\xDCD0 Narzędzia obrazu \x25BE" : L"\xD83D\xDCD0 Image Tools \x25BE";
        fmtSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        rt->DrawTextW(toolLbl, static_cast<UINT32>(wcslen(toolLbl)), fmtSmall, toolBtn, brush);
        fmtSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);

        float nextBtnX = toolBtn.right + 6.0f;
        if (m_imgPages > 1) {
            const auto drawPageBtn = [&](int id, float w, const std::wstring& label, bool usable) {
                if (nextBtnX + w > botBar.right - 8.0f) return;
                const D2D1_RECT_F br = D2D1::RectF(nextBtnX, toolBtn.top, nextBtnX + w, toolBtn.bottom);
                nextBtnX += w + 4.0f;
                if (usable) m_headerHits.push_back({ id, br });
                const bool hov = usable && m_hoverHeaderBtn == id;
                brush->SetColor(hov ? FcpColor(0xDBEAFE) : FcpColor(0xFFFFFF));
                rt->FillRoundedRectangle(D2D1::RoundedRect(br, 3.5f, 3.5f), brush);
                brush->SetColor(hov ? FcpColor(0x0067B8) : FcpColor(0xCBD5E1));
                rt->DrawRoundedRectangle(D2D1::RoundedRect(br, 3.5f, 3.5f), brush, 1.0f);
                brush->SetColor(usable ? FcpColor(0x1E293B) : FcpColor(0x94A3B8));
                fmtSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                rt->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()), fmtSmall, br, brush);
                fmtSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            };
            drawPageBtn(HBTN_PAGE_PREV, 84.0f, L"\x25C0  " + std::to_wstring(m_imgPage + 1) + L" / " + std::to_wstring(m_imgPages), m_imgPage > 0);
            drawPageBtn(HBTN_PAGE_NEXT, 30.0f, L"\x25B6", m_imgPage + 1 < m_imgPages);
        }
        if (m_imgMeta.hasAiMeta) {
            auto drawAiCopyBtn = [&](int id, float w, const wchar_t* lbl) {
                if (nextBtnX + w > botBar.right - 8.0f) return;
                D2D1_RECT_F br = D2D1::RectF(nextBtnX, botBar.top + 6.0f, nextBtnX + w, botBar.top + 32.0f);
                m_headerHits.push_back({ id, br });
                bool hov = (m_hoverHeaderBtn == id);
                brush->SetColor(hov ? FcpColor(0xDCFCE7) : FcpColor(0xF0FDF4));
                rt->FillRoundedRectangle(D2D1::RoundedRect(br, 3.5f, 3.5f), brush);
                brush->SetColor(hov ? FcpColor(0x16A34A) : FcpColor(0x86EFAC));
                rt->DrawRoundedRectangle(D2D1::RoundedRect(br, 3.5f, 3.5f), brush, 1.0f);
                brush->SetColor(FcpColor(0x166534));
                fmtSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                rt->DrawTextW(lbl, static_cast<UINT32>(wcslen(lbl)), fmtSmall, br, brush);
                fmtSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                nextBtnX += w + 5.0f;
            };
            if (!m_imgMeta.positivePrompt.empty()) {
                drawAiCopyBtn(HBTN_COPY_PROMPT, pl ? 104.0f : 98.0f, pl ? L"\xD83D\xDCCB Kopiuj Prompt" : L"\xD83D\xDCCB Copy Prompt");
            }
            if (!m_imgMeta.negativePrompt.empty()) {
                drawAiCopyBtn(HBTN_COPY_NEG_PROMPT, pl ? 92.0f : 86.0f, pl ? L"\xD83D\xDCCB Negatywny" : L"\xD83D\xDCCB Copy Neg");
            }
            if (!m_imgMeta.seed.empty()) {
                drawAiCopyBtn(HBTN_COPY_SEED, 78.0f, L"\xD83C\xDFB2 Seed");
            }
        }

        if (meta.origWidth > 0 && meta.origHeight > 0) {
            wchar_t dimBuf[96] = {};
            swprintf_s(dimBuf, L"%u \xD7 %u px  \x2022  %s", meta.origWidth, meta.origHeight, m_currentEntry.sizeStr.c_str());
            D2D1_RECT_F dimR = D2D1::RectF(nextBtnX + 4.0f, toolBtn.top, botBar.right - 10.0f, toolBtn.bottom);
            if (dimR.right > dimR.left + 40.0f) {
                brush->SetColor(FcpColor(0x475569));
                PathUtils::DrawSingleLineClipped(rt, dimBuf, smallTrim, dimR, brush, m_lineScratch);
            }
        }

        if (botPanelH > 50.0f && hasRichMeta) {
            float metaTop = botBar.top + 36.0f;
            if (m_imgMeta.hasAiMeta) {
                std::wstring paramLine = L"\x2728 " + m_imgMeta.generator;
                if (!m_imgMeta.modelName.empty()) paramLine += L"  \x2022  Model: " + m_imgMeta.modelName;
                if (!m_imgMeta.seed.empty()) paramLine += L"  \x2022  Seed: " + m_imgMeta.seed;
                if (!m_imgMeta.steps.empty()) paramLine += L"  \x2022  Steps: " + m_imgMeta.steps;
                if (!m_imgMeta.cfgScale.empty()) paramLine += L"  \x2022  CFG: " + m_imgMeta.cfgScale;
                if (!m_imgMeta.sampler.empty()) paramLine += L"  \x2022  " + m_imgMeta.sampler;

                brush->SetColor(FcpColor(0x0369A1));
                PathUtils::DrawSingleLineClipped(rt, paramLine, boldTrim,
                    D2D1::RectF(botBar.left + 10.0f, metaTop, botBar.right - 10.0f, metaTop + 19.0f), brush, m_lineScratch);

                std::wstring promptDisp = (pl ? L"Prompt: " : L"Prompt: ") + m_imgMeta.positivePrompt;
                if (!m_imgMeta.negativePrompt.empty()) {
                    promptDisp += (pl ? L"\nNegatywny: " : L"\nNegative: ") + m_imgMeta.negativePrompt;
                }
                brush->SetColor(FcpColor(0x1E293B));
                DWRITE_WORD_WRAPPING prevWrap = smallTrim->GetWordWrapping();
                DWRITE_PARAGRAPH_ALIGNMENT prevPara = smallTrim->GetParagraphAlignment();
                smallTrim->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                smallTrim->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                rt->DrawTextW(promptDisp.c_str(), static_cast<UINT32>(promptDisp.size()), smallTrim,
                    D2D1::RectF(botBar.left + 10.0f, metaTop + 20.0f, botBar.right - 10.0f, botBar.bottom - 4.0f),
                    brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                smallTrim->SetParagraphAlignment(prevPara);
                smallTrim->SetWordWrapping(prevWrap);
            } else if (m_imgMeta.hasExif) {
                std::wstring exifLine = L"\xD83D\xDCF7 EXIF:  " + m_imgMeta.exifSummary;
                brush->SetColor(FcpColor(0x1E293B));
                PathUtils::DrawSingleLineClipped(rt, exifLine, smallTrim,
                    D2D1::RectF(botBar.left + 10.0f, metaTop, botBar.right - 10.0f, botBar.bottom - 4.0f), brush, m_lineScratch);
            }
        }
        break;
    }

    case ResolvedContentKind::MediaPreview: {
        D2D1_RECT_F imgArea = D2D1::RectF(m_bodyRect.left + 12.0f, m_bodyRect.top + 12.0f, m_bodyRect.right - 12.0f, std::max(m_bodyRect.top + 40.0f, m_bodyRect.bottom - 56.0f));
        if (mediaPlayer.HasMedia() && (mediaPlayer.Failed() || mediaPlayer.Converting())) {
            // Not playable here: the plate says why, and a button opens the file in the system's own player. Where
            // ffmpeg is installed a second button, above it, converts the file; the plate then shows the progress.
            const bool polish = (lang == Lang::PL);
            const bool converting = mediaPlayer.Converting();
            const bool canConvert = !converting && mediaPlayer.CanConvert();
            if (canConvert) imgArea.bottom = std::max(imgArea.top + 40.0f, imgArea.bottom - 32.0f);
            brush->SetColor(PathUtils::ColorFromRgb(0x1E293B));
            rt->FillRoundedRectangle(D2D1::RoundedRect(imgArea, 6.0f, 6.0f), brush);
            brush->SetColor(PathUtils::ColorFromRgb(0xF8FAFC));
            const std::wstring why = converting
                ? m_currentEntry.name + L"\n\n" + mediaPlayer.ConversionText(polish)
                : L"\x26A0  " + m_currentEntry.name + L"\n\n" +
                  (polish ? L"Nie można odtworzyć. " : L"Cannot be played. ") + mediaPlayer.FailureText(polish);
            rt->DrawTextW(why.c_str(), static_cast<UINT32>(why.size()), fmtCenterSmall,
                          D2D1::RectF(imgArea.left + 10.0f, imgArea.top, imgArea.right - 10.0f, imgArea.bottom), brush);

            if (converting) {
                const D2D1_RECT_F bar = D2D1::RectF(imgArea.left + 16.0f, imgArea.bottom - 16.0f, imgArea.right - 16.0f, imgArea.bottom - 11.0f);
                brush->SetColor(PathUtils::ColorFromRgb(0x475569));
                rt->FillRectangle(bar, brush);
                const float done = std::clamp(mediaPlayer.ConversionFraction(), 0.0f, 1.0f);
                brush->SetColor(PathUtils::ColorFromRgb(0x0078D7));
                rt->FillRectangle(D2D1::RectF(bar.left, bar.top, bar.left + (bar.right - bar.left) * done, bar.bottom), brush);
            }

            const auto button = [&](int id, const wchar_t* label, float bottom) {
                const D2D1_RECT_F r = D2D1::RectF(m_bodyRect.left + 14.0f, bottom - 26.0f,
                                                  std::min(m_bodyRect.right - 14.0f, m_bodyRect.left + 264.0f), bottom);
                m_headerHits.push_back({ id, r });
                brush->SetColor(FcpColor(0x0078D7));
                rt->FillRoundedRectangle(D2D1::RoundedRect(r, 3.0f, 3.0f), brush);
                brush->SetColor(FcpColor(0xFFFFFF));
                const DWRITE_PARAGRAPH_ALIGNMENT before = fmtCenterSmall->GetParagraphAlignment();
                fmtCenterSmall->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                rt->DrawTextW(label, static_cast<UINT32>(wcslen(label)), fmtCenterSmall, r, brush);
                fmtCenterSmall->SetParagraphAlignment(before);
            };
            if (canConvert) button(HBTN_MEDIA_CONVERT, polish ? L"Przekonwertuj i odtwórz" : L"Convert and play", m_bodyRect.bottom - 48.0f);
            if (converting) button(HBTN_MEDIA_CONVERT_CANCEL, polish ? L"Anuluj" : L"Cancel", m_bodyRect.bottom - 16.0f);
            else button(HBTN_MEDIA_OPEN_EXTERNAL, polish ? L"Otwórz w programie domyślnym" : L"Open in the default program", m_bodyRect.bottom - 16.0f);
        } else if (mediaPlayer.HasMedia()) {
            if (m_currentEntry.isVideo && mediaPlayer.HasVideo()) {
                uint32_t vw = 0, vh = 0;
                ID2D1Bitmap* vbmp = mediaPlayer.GetCurrentVideoFrame(rt, vw, vh);
                if (!vbmp) vbmp = imageCache.GetOrQueueThumbnail(rt, m_currentEntry.fullPath);
                if (vbmp) {
                    D2D1_SIZE_F sz = vbmp->GetSize();
                    D2D1_RECT_F dr = PathUtils::FitRectCentered(imgArea, sz.width, sz.height);
                    rt->DrawBitmap(vbmp, dr);
                }
            } else {
                // A dark plate with a light caption in both themes (not FcpColor: both would be swapped)
                brush->SetColor(PathUtils::ColorFromRgb(0x1E293B));
                rt->FillRoundedRectangle(D2D1::RoundedRect(imgArea, 6.0f, 6.0f), brush);
                brush->SetColor(PathUtils::ColorFromRgb(0xF8FAFC));
                std::wstring noteLbl = L"\x266B  " + m_currentEntry.name;
                rt->DrawTextW(noteLbl.c_str(), static_cast<UINT32>(noteLbl.size()), fmtCenterSmall, imgArea, brush);
            }

            D2D1_RECT_F playBtn = D2D1::RectF(m_bodyRect.left + 14.0f, m_bodyRect.bottom - 42.0f, m_bodyRect.left + 44.0f, m_bodyRect.bottom - 16.0f);
            m_headerHits.push_back({ HBTN_MEDIA_PLAY_PAUSE, playBtn });
            brush->SetColor(FcpColor(0x0078D7));
            rt->FillRoundedRectangle(D2D1::RoundedRect(playBtn, 3.0f, 3.0f), brush);
            brush->SetColor(FcpColor(0xFFFFFF));
            fmtSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            rt->DrawTextW(mediaPlayer.IsPlaying() ? L"\x23F8" : L"\x25B6", 1, fmtSmall, playBtn, brush);
            fmtSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);

            double pos = mediaPlayer.GetCurrentTimeSec();
            double dur = mediaPlayer.GetDurationSec();
            float frac = (dur > 0.05) ? static_cast<float>(std::clamp(pos / dur, 0.0, 1.0)) : 0.0f;
            // The right end of the row is left to the volume control (speaker and slider; the speaker alone in a
            // narrow pane), drawn by the owner of the player
            const float bodyW = m_bodyRect.right - m_bodyRect.left;
            const float volumeW = (bodyW >= 330.0f) ? 104.0f : ((bodyW >= 210.0f) ? 30.0f : 0.0f);
            if (volumeW > 0.0f) {
                m_mediaVolumeArea = D2D1::RectF(m_bodyRect.right - 12.0f - volumeW, playBtn.top, m_bodyRect.right - 12.0f, playBtn.bottom);
            }
            outMediaSeekBarRect = D2D1::RectF(playBtn.right + 10.0f, playBtn.top + 4.0f,
                                              m_bodyRect.right - 14.0f - (volumeW > 0.0f ? volumeW + 8.0f : 0.0f), playBtn.bottom - 4.0f);
            float ty = (outMediaSeekBarRect.top + outMediaSeekBarRect.bottom) * 0.5f;
            brush->SetColor(FcpColor(0xCBD5E1));
            rt->FillRectangle(D2D1::RectF(outMediaSeekBarRect.left, ty - 2.0f, outMediaSeekBarRect.right, ty + 2.0f), brush);
            float fx = outMediaSeekBarRect.left + frac * std::max(0.0f, outMediaSeekBarRect.right - outMediaSeekBarRect.left);
            brush->SetColor(FcpColor(0x0078D7));
            rt->FillRectangle(D2D1::RectF(outMediaSeekBarRect.left, ty - 2.0f, fx, ty + 2.0f), brush);
        }
        break;
    }
    }
}

bool FileContentPane::OnMouseDown(
    float x,
    float y,
    bool rightButton,
    Lang lang,
    bool* outCloseRequested,
    int* outTriggerCmdId,
    std::wstring* outStatusToast)
{
    if (outCloseRequested) *outCloseRequested = false;
    if (outTriggerCmdId) *outTriggerCmdId = 0;

    if (!PathUtils::PtInRectF(x, y, m_paneRect)) {
        return false;
    }

    if (!rightButton) {
        for (const auto& hit : m_headerHits) {
            if (PathUtils::PtInRectF(x, y, hit.rect)) {
                switch (hit.id) {
                case HBTN_CLOSE_PANE:
                    if (outCloseRequested) *outCloseRequested = true;
                    return true;
                case HBTN_TAB_AUTO:
                    m_userTabMode = FileContentTabMode::Auto;
                    ActivateResolvedViewer();
                    return true;
                case HBTN_TAB_NOTEPAD:
                    m_userTabMode = FileContentTabMode::Notepad;
                    ActivateResolvedViewer();
                    return true;
                case HBTN_TAB_HEX:
                    m_userTabMode = FileContentTabMode::Hex;
                    ActivateResolvedViewer();
                    return true;
                case HBTN_TAB_3D:
                    m_userTabMode = FileContentTabMode::Model3D;
                    ActivateResolvedViewer();
                    return true;
                case HBTN_TAB_EDA:
                    m_userTabMode = FileContentTabMode::EdaPcb;
                    ActivateResolvedViewer();
                    return true;
                case HBTN_TAB_OFFICE:
                    m_userTabMode = FileContentTabMode::Office;
                    ActivateResolvedViewer();
                    return true;
                case HBTN_TAB_ARCHIVE:
                    m_userTabMode = FileContentTabMode::Archive;
                    ActivateResolvedViewer();
                    return true;
                case HBTN_TAB_PDF:
                    m_userTabMode = FileContentTabMode::Pdf;
                    ActivateResolvedViewer();
                    return true;
                case HBTN_TAB_AIMODEL:
                    m_userTabMode = FileContentTabMode::AiModel;
                    ActivateResolvedViewer();
                    return true;
                case HBTN_CALC_HASH:
                    if (!m_currentEntry.fullPath.empty()) {
                        if (ComputeFileHashes(m_currentEntry.fullPath, m_hashSummary, m_sha256Hex)) {
                            m_hashFilePath = m_currentEntry.fullPath;
                            const std::wstring& toCopy = m_sha256Hex.empty() ? m_hashSummary : m_sha256Hex;
                            if (!toCopy.empty()) PathUtils::CopyWideToClipboard(m_parentHwnd, toCopy);
                            if (outStatusToast) {
                                *outStatusToast = (lang == Lang::PL ? L"\x2713 Obliczono i skopiowano SHA-256 / CRC32: " : L"\x2713 Calculated & copied SHA-256 / CRC32: ") +
                                    (m_sha256Hex.empty() ? m_hashSummary : m_sha256Hex.substr(0, 24) + L"...");
                            }
                        }
                    }
                    return true;
                case HBTN_COPY_PROMPT:
                    if (!m_imgMeta.positivePrompt.empty()) PathUtils::CopyWideToClipboard(m_parentHwnd, m_imgMeta.positivePrompt);
                    if (outStatusToast) *outStatusToast = (lang == Lang::PL ? L"\x2713 Skopiowano pozytywny prompt AI do schowka" : L"\x2713 Copied AI positive prompt to clipboard");
                    return true;
                case HBTN_COPY_NEG_PROMPT:
                    if (!m_imgMeta.negativePrompt.empty()) PathUtils::CopyWideToClipboard(m_parentHwnd, m_imgMeta.negativePrompt);
                    if (outStatusToast) *outStatusToast = (lang == Lang::PL ? L"\x2713 Skopiowano negatywny prompt AI do schowka" : L"\x2713 Copied AI negative prompt to clipboard");
                    return true;
                case HBTN_COPY_SEED:
                    if (!m_imgMeta.seed.empty()) PathUtils::CopyWideToClipboard(m_parentHwnd, m_imgMeta.seed);
                    if (outStatusToast) *outStatusToast = (lang == Lang::PL ? L"\x2713 Skopiowano Seed: " : L"\x2713 Copied Seed: ") + m_imgMeta.seed;
                    return true;
                case HBTN_COPY_MODEL_META: {
                    std::wstring dump = m_aiModelInfo.formatName + L" - " + m_currentEntry.name + L"\r\n";
                    dump += L"Tensors: " + std::to_wstring(m_aiModelInfo.tensorCount) + L"\r\n";
                    if (m_aiModelInfo.totalParameters > 0) {
                        dump += L"Total Parameters: " + FormatModelParamCount(m_aiModelInfo.totalParameters) + L"\r\n";
                    }
                    if (!m_aiModelInfo.precisionSummary.empty()) dump += L"Precision: " + m_aiModelInfo.precisionSummary + L"\r\n";
                    for (const auto& kv : m_aiModelInfo.kvRows) {
                        dump += kv.first + L": " + kv.second + L"\r\n";
                    }
                    if (!m_aiModelInfo.tensors.empty()) {
                        dump += L"\r\n[Tensors]\r\n";
                        const size_t lim = std::min<size_t>(m_aiModelInfo.tensors.size(), 128);
                        for (size_t i = 0; i < lim; ++i) {
                            const auto& te = m_aiModelInfo.tensors[i];
                            dump += te.name + L"\t" + te.dtype + L"\t" + te.shape + L"\t" +
                                    std::to_wstring(te.paramCount) + L" (" + PathUtils::FormatByteSize(te.byteSize) + L")\r\n";
                        }
                    }
                    if (!dump.empty()) PathUtils::CopyWideToClipboard(m_parentHwnd, dump);
                    if (outStatusToast) *outStatusToast = (lang == Lang::PL ? L"\x2713 Skopiowano metadane modelu AI do schowka" : L"\x2713 Copied AI model metadata to clipboard");
                    return true;
                }
                case HBTN_PAGE_PREV:
                    if (m_imgPage > 0) --m_imgPage;
                    return true;
                case HBTN_PAGE_NEXT:
                    if (m_imgPage + 1 < m_imgPages) ++m_imgPage;
                    return true;
                case HBTN_IMG_TOOLS:
                    if (outTriggerCmdId) *outTriggerCmdId = CMD_IMG_TOOL_MENU;
                    return true;
                case HBTN_MEDIA_PLAY_PAUSE:
                    if (outTriggerCmdId) *outTriggerCmdId = CMD_MEDIA_PLAY_PAUSE;
                    return true;
                case HBTN_MEDIA_OPEN_EXTERNAL:
                    if (outTriggerCmdId) *outTriggerCmdId = CMD_MEDIA_OPEN_EXTERNAL;
                    return true;
                case HBTN_MEDIA_CONVERT:
                    if (outTriggerCmdId) *outTriggerCmdId = CMD_MEDIA_CONVERT;
                    return true;
                case HBTN_MEDIA_CONVERT_CANCEL:
                    if (outTriggerCmdId) *outTriggerCmdId = CMD_MEDIA_CONVERT_CANCEL;
                    return true;
                case HBTN_DIR_ENTER:
                    if (!m_currentEntry.fullPath.empty()) {
                        m_pendingNavigatePath = m_currentEntry.fullPath;
                    }
                    return true;
                case HBTN_DIR_BACK_TO_FOLDER:
                    m_currentEntry = m_rootFolderEntry;
                    m_inspectingChildOfFolder = false;
                    m_userTabMode = FileContentTabMode::Auto;
                    ShowCurrentEntry();
                    return true;
                }
            }
        }
    }

    // While the preview is being read (or could not be fetched) there is no viewer to click in
    if (BodyShowsWaitNote() || m_fetchFailed) {
        return true;
    }

    switch (m_resolvedKind) {
    case ResolvedContentKind::DirectoryInfo: {
        if (!rightButton && PathUtils::PtInRectF(x, y, m_dirScrollTrackRect)) {
            if (PathUtils::PtInRectF(x, y, m_dirScrollThumbRect)) {
                m_dirDraggingScroll = true;
                m_dirScrollDragOffset = y - m_dirScrollThumbRect.top;
            } else {
                float rowH = 22.0f;
                float listH = std::max(1.0f, m_dirListRect.bottom - m_dirListRect.top);
                float maxScroll = std::max(0.0f, static_cast<float>(m_dirPreviewItems.size()) * rowH - listH);
                float frac = std::clamp((y - m_dirScrollTrackRect.top) / listH, 0.0f, 1.0f);
                m_dirScrollY = frac * maxScroll;
            }
            return true;
        }
        if (!rightButton && PathUtils::PtInRectF(x, y, m_dirListRect)) {
            float rowH = 22.0f;
            int idx = static_cast<int>((y - m_dirListRect.top + m_dirScrollY) / rowH);
            if (idx >= 0 && idx < static_cast<int>(m_dirPreviewItems.size())) {
                ULONGLONG now = GetTickCount64();
                bool isDbl = (idx == m_dirLastClickIdx && (now - m_dirLastClickTick) <= GetDoubleClickTime());
                m_dirSelectedIdx = idx;
                m_dirLastClickIdx = idx;
                m_dirLastClickTick = now;

                if (isDbl) {
                    m_dirLastClickIdx = -1;
                    const auto& item = m_dirPreviewItems[idx];
                    if (item.isDirectory) {
                        // Enter subfolder inside the right preview pane (and user can also click [Otwórz folder ->] to navigate main explorer)
                        m_currentEntry.name = item.name;
                        m_currentEntry.fullPath = item.fullPath;
                        m_currentEntry.isDirectory = true;
                        m_inspectingChildOfFolder = true;
                        ShowCurrentEntry();
                    } else {
                        // Preview the file right inside the File Content Pane (with [<- Folder] button to return!)
                        FileEntry childEntry = {};
                        childEntry.name = item.name;
                        childEntry.displayName = item.name;
                        childEntry.fullPath = item.fullPath;     // inside an archive: unpacked by ShowCurrentEntry
                        childEntry.ext = item.ext;
                        childEntry.size = item.size;
                        childEntry.sizeStr = item.sizeStr;
                        childEntry.dateStr = item.dateStr;
                        childEntry.isDirectory = false;
                        childEntry.isImage = item.isImage;
                        childEntry.isVideo = IsVideoExtension(item.ext);
                        childEntry.isAudio = IsAudioExtension(item.ext);
                        m_currentEntry = std::move(childEntry);
                        m_inspectingChildOfFolder = true;
                        m_userTabMode = FileContentTabMode::Auto;
                        ShowCurrentEntry();
                    }
                }
            }
            return true;
        }
        break;
    }
    case ResolvedContentKind::NotepadEditor:
        if (!rightButton && m_notepad.OnMouseDown(x, y, lang, outStatusToast)) return true;
        break;
    case ResolvedContentKind::HexInspector:
        if (!rightButton && m_hex.OnMouseDown(x, y, lang, outStatusToast)) return true;
        break;
    case ResolvedContentKind::Model3DViewport:
        if (m_model3D.OnMouseDown(x, y, rightButton, lang, outStatusToast)) return true;
        break;
    case ResolvedContentKind::EdaViewport:
        if (m_eda.OnMouseDown(x, y, rightButton, lang, outStatusToast)) return true;
        break;
    case ResolvedContentKind::OfficeDocument:
        if (m_office.OnMouseDown(x, y, rightButton, lang, outStatusToast)) return true;
        break;
    case ResolvedContentKind::PdfDocument:
        if (m_pdf.OnMouseDown(x, y, rightButton, lang, outStatusToast)) {
            ForwardPdfPageRequest();
            return true;
        }
        break;
    case ResolvedContentKind::ArchiveSubExplorer: {
        if (m_archive.OnMouseDown(x, y, rightButton, lang, outStatusToast)) {
            std::wstring navArc = m_archive.TakePendingNavigateArchivePath();
            if (!navArc.empty()) {
                m_pendingNavigatePath = navArc;
            }
            ArchiveExplorer::PreviewEntryRequest entryReq;
            if (m_archive.TakePendingPreviewEntry(entryReq)) {
                // Shown once the worker has unpacked it (StartFetch)
                FileEntry childEntry = {};
                childEntry.name = entryReq.name;
                childEntry.displayName = childEntry.name;
                std::wstring innerWin = entryReq.innerPath;
                std::replace(innerWin.begin(), innerWin.end(), L'/', L'\\');
                childEntry.fullPath = PathUtils::EnsureTrailingSlash(entryReq.archivePath) + innerWin;
                childEntry.ext = PathUtils::GetExtension(entryReq.name);
                childEntry.size = entryReq.size;
                childEntry.sizeStr = FileEngine::FormatSizeKB(entryReq.size);
                childEntry.isDirectory = false;
                childEntry.isImage = IsImageExtension(childEntry.ext);
                childEntry.isVideo = IsVideoExtension(childEntry.ext);
                childEntry.isAudio = IsAudioExtension(childEntry.ext);
                m_currentEntry = std::move(childEntry);
                m_inspectingChildOfFolder = true;
                m_userTabMode = FileContentTabMode::Auto;
                StartFetch(entryReq.archivePath, entryReq.innerPath);
            }
            return true;
        }
        break;
    }
    case ResolvedContentKind::AiModelInspector: {
        if (!rightButton && m_aiModelMaxScrollY > 0.0f && PathUtils::PtInRectF(x, y, m_aiModelScrollTrackRect)) {
            float trackH = std::max(1.0f, m_aiModelScrollTrackRect.bottom - m_aiModelScrollTrackRect.top);
            float thumbH = std::max(24.0f, m_aiModelScrollThumbRect.bottom - m_aiModelScrollThumbRect.top);
            if (PathUtils::PtInRectF(x, y, m_aiModelScrollThumbRect)) {
                m_aiModelDraggingScroll = true;
                m_aiModelScrollDragOffset = y - m_aiModelScrollThumbRect.top;
            } else {
                float usable = std::max(1.0f, trackH - thumbH);
                float frac = std::clamp((y - thumbH * 0.5f - m_aiModelScrollTrackRect.top) / usable, 0.0f, 1.0f);
                m_aiModelScrollY = frac * m_aiModelMaxScrollY;
                m_aiModelDraggingScroll = true;
                m_aiModelScrollDragOffset = thumbH * 0.5f;
            }
            return true;
        }
        break;
    }
    default:
        break;
    }

    return true;
}

bool FileContentPane::OnMouseMove(float x, float y, WPARAM keyFlags) {
    bool changed = false;
    int newHov = 0;
    for (const auto& hit : m_headerHits) {
        if (PathUtils::PtInRectF(x, y, hit.rect)) {
            newHov = hit.id;
            break;
        }
    }
    if (newHov != m_hoverHeaderBtn) {
        m_hoverHeaderBtn = newHov;
        changed = true;
    }
    if (BodyShowsWaitNote() || m_fetchFailed) {
        return changed;
    }

    switch (m_resolvedKind) {
    case ResolvedContentKind::DirectoryInfo: {
        if (m_dirDraggingScroll) {
            float rowH = 22.0f;
            float listH = std::max(1.0f, m_dirListRect.bottom - m_dirListRect.top);
            float maxScroll = std::max(0.0f, static_cast<float>(m_dirPreviewItems.size()) * rowH - listH);
            float thumbH = m_dirScrollThumbRect.bottom - m_dirScrollThumbRect.top;
            float usable = std::max(1.0f, listH - thumbH);
            float frac = std::clamp((y - m_dirScrollDragOffset - m_dirScrollTrackRect.top) / usable, 0.0f, 1.0f);
            m_dirScrollY = frac * maxScroll;
            return true;
        }
        int newRowHov = -1;
        if (PathUtils::PtInRectF(x, y, m_dirListRect)) {
            int idx = static_cast<int>((y - m_dirListRect.top + m_dirScrollY) / 22.0f);
            if (idx >= 0 && idx < static_cast<int>(m_dirPreviewItems.size())) {
                newRowHov = idx;
            }
        }
        if (newRowHov != m_dirHoverIdx) {
            m_dirHoverIdx = newRowHov;
            changed = true;
        }
        break;
    }
    case ResolvedContentKind::NotepadEditor:
        if (m_notepad.OnMouseMove(x, y)) changed = true;
        break;
    case ResolvedContentKind::HexInspector:
        if (m_hex.OnMouseMove(x, y)) changed = true;
        break;
    case ResolvedContentKind::Model3DViewport:
        if (m_model3D.OnMouseMove(x, y, keyFlags)) changed = true;
        break;
    case ResolvedContentKind::EdaViewport:
        if (m_eda.OnMouseMove(x, y, keyFlags)) changed = true;
        break;
    case ResolvedContentKind::OfficeDocument:
        if (m_office.OnMouseMove(x, y)) changed = true;
        break;
    case ResolvedContentKind::PdfDocument:
        if (m_pdf.OnMouseMove(x, y, keyFlags)) changed = true;
        break;
    case ResolvedContentKind::ArchiveSubExplorer:
        if (m_archive.OnMouseMove(x, y)) changed = true;
        break;
    case ResolvedContentKind::AiModelInspector:
        if (m_aiModelDraggingScroll) {
            float trackH = std::max(1.0f, m_aiModelScrollTrackRect.bottom - m_aiModelScrollTrackRect.top);
            float thumbH = std::max(24.0f, m_aiModelScrollThumbRect.bottom - m_aiModelScrollThumbRect.top);
            float usable = std::max(1.0f, trackH - thumbH);
            float frac = std::clamp((y - m_aiModelScrollDragOffset - m_aiModelScrollTrackRect.top) / usable, 0.0f, 1.0f);
            m_aiModelScrollY = frac * m_aiModelMaxScrollY;
            return true;
        }
        break;
    default:
        break;
    }
    return changed;
}

bool FileContentPane::OnMouseUp() {
    bool changed = false;
    if (m_dirDraggingScroll) {
        m_dirDraggingScroll = false;
        changed = true;
    }
    if (m_aiModelDraggingScroll) {
        m_aiModelDraggingScroll = false;
        changed = true;
    }
    if (m_notepad.OnMouseUp()) changed = true;
    if (m_hex.OnMouseUp()) changed = true;
    if (m_model3D.OnMouseUp()) changed = true;
    if (m_eda.OnMouseUp()) changed = true;
    if (m_office.OnMouseUp()) changed = true;
    if (m_pdf.OnMouseUp()) changed = true;
    if (m_archive.OnMouseUp()) changed = true;
    return changed;
}

bool FileContentPane::OnMouseWheel(short delta, float x, float y) {
    if (!PathUtils::PtInRectF(x, y, m_paneRect)) return false;
    if (BodyShowsWaitNote() || m_fetchFailed) return true;
    if (m_resolvedKind == ResolvedContentKind::DirectoryInfo) {
        int notches = delta / WHEEL_DELTA;
        if (notches == 0) notches = (delta > 0) ? 1 : -1;
        float rowH = 22.0f;
        float listH = std::max(1.0f, m_dirListRect.bottom - m_dirListRect.top);
        float maxScroll = std::max(0.0f, static_cast<float>(m_dirPreviewItems.size()) * rowH - listH);
        m_dirScrollY = std::clamp(m_dirScrollY - notches * rowH * 3.0f, 0.0f, maxScroll);
        return true;
    }
    if (m_resolvedKind == ResolvedContentKind::NotepadEditor) {
        return m_notepad.OnMouseWheel(delta, x, y);
    }
    if (m_resolvedKind == ResolvedContentKind::HexInspector) {
        return m_hex.OnMouseWheel(delta, x, y);
    }
    if (m_resolvedKind == ResolvedContentKind::Model3DViewport) {
        return m_model3D.OnMouseWheel(delta, x, y);
    }
    if (m_resolvedKind == ResolvedContentKind::EdaViewport) {
        return m_eda.OnMouseWheel(delta, x, y);
    }
    if (m_resolvedKind == ResolvedContentKind::OfficeDocument) {
        return m_office.OnMouseWheel(delta, x, y);
    }
    if (m_resolvedKind == ResolvedContentKind::PdfDocument) {
        const bool handled = m_pdf.OnMouseWheel(delta, x, y);
        ForwardPdfPageRequest();
        return handled;
    }
    if (m_resolvedKind == ResolvedContentKind::ArchiveSubExplorer) {
        return m_archive.OnMouseWheel(delta, x, y);
    }
    if (m_resolvedKind == ResolvedContentKind::AiModelInspector) {
        int notches = delta / WHEEL_DELTA;
        if (notches == 0) notches = (delta > 0) ? 1 : -1;
        m_aiModelScrollY = std::clamp(m_aiModelScrollY - notches * 44.0f, 0.0f, m_aiModelMaxScrollY);
        return true;
    }
    return false;
}

bool FileContentPane::OnMouseHWheel(short delta, float x, float y) {
    if (!PathUtils::PtInRectF(x, y, m_paneRect)) return false;
    if (BodyShowsWaitNote() || m_fetchFailed) return true;
    if (m_resolvedKind == ResolvedContentKind::OfficeDocument) {
        return m_office.OnMouseHWheel(delta, x, y);
    }
    return false;
}

bool FileContentPane::WantsHorizontalResizeCursor(float x, float y) const {
    if (!PathUtils::PtInRectF(x, y, m_paneRect) && m_resolvedKind != ResolvedContentKind::OfficeDocument) {
        return false;
    }
    if (BodyShowsWaitNote() || m_fetchFailed) return false;
    if (m_resolvedKind == ResolvedContentKind::OfficeDocument) {
        return m_office.WantsHorizontalResizeCursor(x, y);
    }
    return false;
}

} // namespace Explorer2
