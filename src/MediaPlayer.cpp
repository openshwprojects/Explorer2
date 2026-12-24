#include "MediaPlayer.h"
#include "FlvAsMp4.h"
#include "MediaExtensions.h"
#include "MediaSniff.h"
#include "OsCompat.h"
#include "PathUtils.h"
#include "PrefixedFileStream.h"
#include <shlwapi.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>
#include <cstring>
#include <string_view>
#include <vector>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfuuid.lib")

using Microsoft::WRL::ComPtr;

namespace Explorer2 {

class MediaEngineNotify final : public IMFMediaEngineNotify {
public:
    explicit MediaEngineNotify(IMFMediaEngine* engine, HWND hwnd)
        : m_engine(engine), m_hwnd(hwnd) {}

    void SetEngine(IMFMediaEngine* engine) { m_engine = engine; }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFMediaEngineNotify)) {
            *ppv = static_cast<IMFMediaEngineNotify*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG) AddRef() override {
        return InterlockedIncrement(&m_refCount);
    }

    STDMETHODIMP_(ULONG) Release() override {
        ULONG c = InterlockedDecrement(&m_refCount);
        if (c == 0) delete this;
        return c;
    }

    STDMETHODIMP EventNotify(DWORD event, DWORD_PTR param1, DWORD param2) override {
        (void)param1; (void)param2;
        if (event == MF_MEDIA_ENGINE_EVENT_LOADEDMETADATA || event == MF_MEDIA_ENGINE_EVENT_CANPLAY) {
            if (m_engine) {
                m_engine->Play();
            }
            if (m_hwnd) {
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
        } else if (event == MF_MEDIA_ENGINE_EVENT_FIRSTFRAMEREADY ||
                   event == MF_MEDIA_ENGINE_EVENT_TIMEUPDATE ||
                   event == MF_MEDIA_ENGINE_EVENT_ENDED ||
                   event == MF_MEDIA_ENGINE_EVENT_ERROR) {      // (the window then shows MediaPlayer::FailureText)
            if (m_hwnd) {
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
        }
        return S_OK;
    }

private:
    ULONG m_refCount = 1;
    IMFMediaEngine* m_engine = nullptr;
    HWND m_hwnd = nullptr;
};

// A Flash Video file on its way to the engine. Its tags are read on a thread of their own: that is a pass over the
// whole file, seconds for a long recording, and the window must not wait for it.
struct MediaPlayer::FlvPreparation {
    std::wstring path;
    std::atomic<bool> cancelled{ false };       // the player has moved on; the thread stops reading
    std::atomic<bool> done{ false };
    // (written by the thread before `done` is set, read by the player after)
    std::vector<uint8_t> mp4Header;             // empty: the file cannot be presented as MP4
    int videoCodec = -1;
    uint8_t h264Profile = 0;
};

namespace {

// Reads of a few bytes, each a little further on, through one buffer: the pass over the tags of an FLV file then
// reads the disk in order instead of asking for sixteen bytes a hundred thousand times
class ForwardFileReader {
public:
    explicit ForwardFileReader(const std::wstring& path)
        : m_file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                             OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr)), m_buffer(256u << 10) {
        LARGE_INTEGER size = {};
        if (m_file != INVALID_HANDLE_VALUE && GetFileSizeEx(m_file, &size)) m_size = static_cast<uint64_t>(size.QuadPart);
    }
    ~ForwardFileReader() { if (m_file != INVALID_HANDLE_VALUE) CloseHandle(m_file); }
    ForwardFileReader(const ForwardFileReader&) = delete;
    ForwardFileReader& operator=(const ForwardFileReader&) = delete;

    uint64_t Size() const { return m_size; }
    size_t ReadAt(uint64_t offset, uint8_t* into, size_t want) {
        size_t done = 0;
        while (done < want && m_file != INVALID_HANDLE_VALUE) {
            if (offset >= m_bufferAt && offset < m_bufferAt + m_bufferHolds) {
                const size_t part = static_cast<size_t>(std::min<uint64_t>(want - done, m_bufferAt + m_bufferHolds - offset));
                std::memcpy(into + done, m_buffer.data() + (offset - m_bufferAt), part);
                done += part;
                offset += part;
                continue;
            }
            LARGE_INTEGER pos;
            pos.QuadPart = static_cast<LONGLONG>(offset);
            DWORD got = 0;
            if (!SetFilePointerEx(m_file, pos, nullptr, FILE_BEGIN) ||
                !ReadFile(m_file, m_buffer.data(), static_cast<DWORD>(m_buffer.size()), &got, nullptr) || got == 0) break;
            m_bufferAt = offset;
            m_bufferHolds = got;
        }
        return done;
    }

private:
    HANDLE m_file;
    uint64_t m_size = 0;
    std::vector<uint8_t> m_buffer;
    uint64_t m_bufferAt = 0;
    size_t m_bufferHolds = 0;
};

bool StartsAsFlv(const std::wstring& path) {
    ForwardFileReader file(path);
    uint8_t head[9] = {};
    return file.ReadAt(0, head, sizeof(head)) == sizeof(head) && FlvAsMp4::LooksLikeFlv(head, sizeof(head));
}

} // namespace

MediaPlayer::MediaPlayer() = default;

MediaPlayer::~MediaPlayer() {
    Shutdown();
}

bool MediaPlayer::Initialize(HWND notifyHwnd) {
    m_notifyHwnd = notifyHwnd;
    if (!m_mfInitialized && IsMediaFoundationAvailable()) {
        if (SUCCEEDED(MFStartup(MF_VERSION))) {
            m_mfInitialized = true;
        }
    }
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_wicFactory));
    RecreateEngine();
    return m_engine != nullptr;
}

void MediaPlayer::RecreateEngine() {
    if (m_engine) {
        m_engine->Shutdown();
        m_engine.Reset();
        m_engineEx.Reset();
    }

    ComPtr<IMFMediaEngineClassFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_MFMediaEngineClassFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) || !factory) {
        return;
    }

    ComPtr<IMFAttributes> attrs;
    MFCreateAttributes(&attrs, 3);
    auto* notify = new MediaEngineNotify(nullptr, m_notifyHwnd);
    attrs->SetUnknown(MF_MEDIA_ENGINE_CALLBACK, notify);
    attrs->SetUINT32(MF_MEDIA_ENGINE_VIDEO_OUTPUT_FORMAT, DXGI_FORMAT_B8G8R8A8_UNORM);

    if (SUCCEEDED(factory->CreateInstance(0, attrs.Get(), &m_engine)) && m_engine) {
        notify->SetEngine(m_engine.Get());
        m_engine.As(&m_engineEx);
        m_engine->SetLoop(TRUE);
        ApplyVolume();
    }
    notify->Release();
}

void MediaPlayer::SetVolume(double volume) {
    if (std::isnan(volume)) return;
    m_volume = std::clamp(volume, 0.0, 1.0);
    ApplyVolume();
}

void MediaPlayer::SetMuted(bool muted) {
    m_muted = muted;
    ApplyVolume();
}

void MediaPlayer::ApplyVolume() {
#ifdef _WIN32
    // (The Linux build has no media engine behind this class, and its IMFMediaEngine has no volume calls)
    if (!m_engine) return;
    m_engine->SetVolume(m_volume);
    m_engine->SetMuted(m_muted ? TRUE : FALSE);
#endif
}

void MediaPlayer::Shutdown() {
    CloseMedia();
    DiscardDeviceResources();
    if (m_engine) {
        m_engine->Shutdown();
        m_engine.Reset();
        m_engineEx.Reset();
    }
    m_wicFactory.Reset();
    if (m_mfInitialized) {
        MFShutdown();
        m_mfInitialized = false;
    }
}

void MediaPlayer::DiscardDeviceResources() {
    if (m_d2dBitmap) {
        m_d2dBitmap->Release();
        m_d2dBitmap = nullptr;
    }
    m_wicBitmap.Reset();
    m_videoW = 0;
    m_videoH = 0;
}

void MediaPlayer::CloseMedia() {
    m_currentPath.clear();
    m_unknownToWindows = false;
    m_refusedH264Profile = 0;
    m_flvProblem = 0;
    if (m_flvPreparation) {
        m_flvPreparation->cancelled = true;
        m_flvPreparation.reset();
    }
    if (m_conversion) {
        m_conversion->stop = true;
        m_conversion.reset();
    }
    m_conversionOver = m_conversionCancelled = m_conversionNoSpace = m_playingCopy = false;
    m_conversionError.clear();
    if (m_engine) {
        m_engine->Pause();
        m_engine->SetSource(nullptr);
    }
    if (m_activeByteStream) {
        m_activeByteStream->Close();
        m_activeByteStream.Reset();
    }
    DiscardDeviceResources();
}

bool MediaPlayer::OpenAndPlay(const std::wstring& path) {
    if (path.empty()) return false;
    if (m_currentPath == path && m_engine) {
        return true;
    }

    CloseMedia();
    if (!m_engine) {
        RecreateEngine();
        if (!m_engine) return false;
    }

    m_currentPath = path;

#ifdef _WIN32
    if (IsUnknownToWindows(PathUtils::GetExtensionLower(path))) {
        m_unknownToWindows = true;
        return true;
    }
    // Flash Video, whatever the file is called: Windows has no reader for it, but its H.264 and AAC frames can be
    // shown to it as an MP4 file (FlvAsMp4.h). The frames are indexed on another thread; ContinueOpening goes on.
    if (m_engineEx && StartsAsFlv(path)) {
        m_flvPreparation = std::make_shared<FlvPreparation>();
        m_flvPreparation->path = path;
        std::thread([job = m_flvPreparation] {
            ForwardFileReader file(job->path);
            FlvAsMp4::Index index;
            const auto readAt = [&](uint64_t offset, uint8_t* into, size_t want) -> size_t {
                return job->cancelled ? 0 : file.ReadAt(offset, into, want);
            };
            if (FlvAsMp4::ReadIndex(readAt, file.Size(), index) && !job->cancelled) {
                job->videoCodec = index.videoCodec;
                if (FlvAsMp4::CanBePresentedAsMp4(index)) {
                    job->h264Profile = index.avcConfig[1];
                    FlvAsMp4::BuildMp4Header(index, file.Size(), job->mp4Header);
                }
            }
            job->done = true;
        }).detach();
        return true;
    }
#endif

    GiveToEngine(path);
    return true;
}

void MediaPlayer::GiveToEngine(const std::wstring& path) {
    // H.264 video the Windows decoder does not take (10-bit, 4:2:2, 4:4:4) is not handed over: the decoder does not
    // turn it down, it stops answering, and the window with it (MediaSniff.h)
    const uint8_t h264Profile = H264ProfileOfFile(path);
    if (MediaSniff::IsH264ProfileWindowsCannotDecode(h264Profile)) {
        m_refusedH264Profile = h264Profile;
        return;
    }

    // ZERO-LOCK IN-MEMORY STREAMING FOR FILES <= 128 MB:
    // Read bytes into an in-memory IStream and close the disk file handle immediately!
    HANDLE hFile = CreateFileW(
        path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_SEQUENTIAL_SCAN,
        nullptr);

    bool loadedFromMemory = false;
    if (hFile != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER fsz = {};
        if (GetFileSizeEx(hFile, &fsz) && fsz.QuadPart > 0 && fsz.QuadPart <= (128LL * 1024 * 1024) && m_engineEx) {
            std::vector<uint8_t> bytes(static_cast<size_t>(fsz.QuadPart));
            DWORD readBytes = 0;
            BOOL ok = ReadFile(hFile, bytes.data(), static_cast<DWORD>(bytes.size()), &readBytes, nullptr);
            CloseHandle(hFile); // Disk handle closed immediately!
            hFile = INVALID_HANDLE_VALUE;

            if (ok && readBytes > 0) {
                ComPtr<IStream> memStream;
                memStream.Attach(SHCreateMemStream(bytes.data(), readBytes));
                if (memStream) {
                    if (SUCCEEDED(MFCreateMFByteStreamOnStream(memStream.Get(), &m_activeByteStream)) && m_activeByteStream) {
                        BSTR bstrUrl = SysAllocString(path.c_str());
                        if (SUCCEEDED(m_engineEx->SetSourceFromByteStream(m_activeByteStream.Get(), bstrUrl))) {
                            loadedFromMemory = true;
                        }
                        SysFreeString(bstrUrl);
                    }
                }
            }
        }
        if (hFile != INVALID_HANDLE_VALUE) {
            CloseHandle(hFile);
        }
    }

    ApplyVolume();
    if (!loadedFromMemory) {
        BSTR bstrUrl = SysAllocString(path.c_str());
        m_engine->SetSource(bstrUrl);
        SysFreeString(bstrUrl);
        m_engine->Load();
    }
    // (No Load() after SetSourceFromByteStream: it makes the engine resolve the address again and open the file
    // on disk, which it then holds open, so the bytes in memory would go unused)
    m_engine->Play();
}

bool MediaPlayer::CanConvert() const {
    return !m_conversion && !m_conversionOver && HasMedia() && MediaConvert::ConverterFound() && Failed();
}

bool MediaPlayer::StartConversion() {
    if (!CanConvert()) return false;
    m_conversionCancelled = false;
    return BeginConversion(true);
}

bool MediaPlayer::BeginConversion(bool allowCopy) {
    m_conversionPercentShown = -1;
    m_conversion = MediaConvert::Start(m_currentPath, allowCopy);
    if (!m_conversion) m_conversionOver = true;
    return m_conversion != nullptr;
}

void MediaPlayer::CancelConversion() {
    if (!m_conversion) return;
    m_conversion->stop = true;
    m_conversion.reset();
    m_conversionCancelled = true;
}

float MediaPlayer::ConversionFraction() const {
    const int permille = m_conversion ? m_conversion->permille.load() : -1;
    return permille < 0 ? -1.0f : static_cast<float>(permille) / 1000.0f;
}

std::wstring MediaPlayer::ConversionText(bool polish) const {
    std::wstring text = polish ? L"Konwertowanie do odtworzenia (ffmpeg)\x2026" : L"Converting it for playback (ffmpeg)\x2026";
    const float done = ConversionFraction();
    if (done >= 0.0f) text += L" " + std::to_wstring(static_cast<int>(done * 100.0f)) + L"%";
    return text;
}

bool MediaPlayer::ContinueConversion() {
    if (!m_conversion->finished) {
        const int percent = m_conversion->permille / 10;
        if (percent == m_conversionPercentShown) return false;
        m_conversionPercentShown = percent;
        return true;
    }
    const std::shared_ptr<MediaConvert::Job> job = std::move(m_conversion);
    m_conversion.reset();
    m_conversionOver = true;
    if (job->output.empty()) {
        m_conversionError = job->error;
        m_conversionNoSpace = job->notEnoughSpace;
        return true;
    }
    // A new engine: the old one still holds the error of the original
    if (m_activeByteStream) {
        m_activeByteStream->Close();
        m_activeByteStream.Reset();
    }
    DiscardDeviceResources();
    RecreateEngine();
    if (!m_engine) return true;
    m_unknownToWindows = false;
    m_refusedH264Profile = 0;
    m_flvProblem = 0;
    m_playingCopy = job->copiedVideo;
    GiveToEngine(job->output);
    return true;
}

bool MediaPlayer::ContinueOpening() {
#ifdef _WIN32
    if (m_conversion) return ContinueConversion();
    if (m_playingCopy && Failed()) {
        // Repacking the video was not enough: now it is converted
        m_playingCopy = false;
        BeginConversion(false);
        return true;
    }
    if (!m_flvPreparation || !m_flvPreparation->done) return false;
    const std::shared_ptr<FlvPreparation> job = std::move(m_flvPreparation);
    m_flvPreparation.reset();
    if (job->mp4Header.empty()) {
        m_flvProblem = (job->videoCodec > 0 && job->videoCodec != 7) ? job->videoCodec : -1;
        return true;
    }
    if (MediaSniff::IsH264ProfileWindowsCannotDecode(job->h264Profile)) {
        m_refusedH264Profile = job->h264Profile;
        return true;
    }
    // The MP4 header from memory, then the file itself. The address only tells Windows which reader to take.
    bool given = false;
    ComPtr<IStream> stream;
    stream.Attach(PrefixedFileStream::Create(std::move(job->mp4Header), job->path));
    if (stream && m_engineEx && SUCCEEDED(MFCreateMFByteStreamOnStream(stream.Get(), &m_activeByteStream)) && m_activeByteStream) {
        BSTR address = SysAllocString((job->path + L".mp4").c_str());
        given = SUCCEEDED(m_engineEx->SetSourceFromByteStream(m_activeByteStream.Get(), address));
        SysFreeString(address);
    }
    if (!given) {
        m_flvProblem = -1;
        return true;
    }
    ApplyVolume();
    m_engine->Play();
    return true;
#else
    return false;
#endif
}

bool MediaPlayer::EngineError(uint32_t& errorKind, uint32_t& errorResult) const {
    errorKind = 0;
    errorResult = 0;
#ifdef _WIN32
    if (!m_engine || m_currentPath.empty()) return false;
    ComPtr<IMFMediaError> error;
    if (FAILED(m_engine->GetError(&error)) || !error) return false;
    errorKind = error->GetErrorCode();
    errorResult = static_cast<uint32_t>(error->GetExtendedErrorCode());
    return errorKind != MF_MEDIA_ENGINE_ERR_NOERROR;
#else
    return false;
#endif
}

bool MediaPlayer::Failed() const {
    if (m_unknownToWindows || m_refusedH264Profile != 0 || m_flvProblem != 0) return true;
    uint32_t kind = 0, result = 0;
    return EngineError(kind, result);
}

std::wstring MediaPlayer::DescribeEngineError(uint32_t errorKind, uint32_t errorResult, bool polish) {
    switch (errorResult) {
    case 0xC00D5212u:   // MF_E_TOPO_CODEC_NOT_FOUND
        return polish ? L"Windows nie ma dekodera dla obrazu lub dźwięku tego pliku (brak kodeka w systemie)."
                      : L"Windows has no decoder for the video or the sound of this file (the codec is not installed).";
    case 0xC00D36C4u:   // MF_E_UNSUPPORTED_BYTESTREAM_TYPE
        return polish ? L"Windows nie obsługuje tego rodzaju pliku multimedialnego."
                      : L"Windows does not read this kind of media file.";
    case 0xC00D36B4u:   // MF_E_INVALIDMEDIATYPE
    case 0xC004F011u:   // (the MPEG-1 / MPEG-2 decoder is there but refuses to run on this edition of Windows)
        return polish ? L"Dekoder tego obrazu (MPEG-1 / MPEG-2) nie jest dostępny w tym systemie Windows."
                      : L"The decoder for this video (MPEG-1 / MPEG-2) is not available on this Windows.";
    default:
        break;
    }
    wchar_t code[24];
    swprintf_s(code, L"0x%08X", errorResult);
    if (errorKind == 3) {   // MF_MEDIA_ENGINE_ERR_DECODE
        return (polish ? std::wstring(L"Nie udało się zdekodować pliku; może być uszkodzony (błąd ")
                       : std::wstring(L"The file could not be decoded; it may be damaged (error ")) + code + L").";
    }
    return (polish ? std::wstring(L"Windows nie może odtworzyć tego pliku (błąd ")
                   : std::wstring(L"Windows cannot play this file (error ")) + code + L").";
}

std::wstring MediaPlayer::FailureText(bool polish) const {
    std::wstring text = PlaybackFailureText(polish);
    if (m_conversionNoSpace) {
        text += polish ? L" Za mało miejsca na dysku tymczasowym, aby go przekonwertować."
                       : L" There is not enough space on the temporary drive to convert it.";
    } else if (!m_conversionError.empty()) {
        text += (polish ? L" Konwersja też się nie udała: " : L" Converting it failed too: ") + m_conversionError;
    }
    return text;
}

std::wstring MediaPlayer::PlaybackFailureText(bool polish) const {
    if (m_unknownToWindows) return DescribeEngineError(4, 0xC00D36C4u, polish);     // (says: not this kind of file)
    if (m_refusedH264Profile != 0) {
        const std::wstring profile = MediaSniff::H264ProfileName(m_refusedH264Profile);
        return (polish ? L"Obraz H.264 w profilu " : L"H.264 video of the profile ") + profile +
               (polish ? L": dekoder Windows obsługuje tylko obraz 8-bitowy 4:2:0." : L": the Windows decoder takes 8-bit 4:2:0 video only.");
    }
    if (m_flvProblem > 0) {
        const std::wstring codec = FlvAsMp4::VideoCodecName(m_flvProblem);
        return (polish ? L"Flash Video z obrazem " : L"Flash Video with ") + codec +
               (polish ? L": Windows nie ma do niego dekodera." : L" video: Windows has no decoder for it.");
    }
    if (m_flvProblem != 0) {
        return polish ? L"Flash Video bez obrazu H.264: tego pliku nie da się tu odtworzyć."
                      : L"Flash Video without H.264 video: this file cannot be played here.";
    }
    uint32_t kind = 0, result = 0;
    if (!EngineError(kind, result)) return {};
    return DescribeEngineError(kind, result, polish);
}

uint8_t MediaPlayer::H264ProfileOfFile(const std::wstring& path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return 0;
    const auto readAt = [&](uint64_t offset, uint8_t* into, size_t want) -> size_t {
        LARGE_INTEGER pos;
        pos.QuadPart = static_cast<LONGLONG>(offset);
        if (!SetFilePointerEx(file, pos, nullptr, FILE_BEGIN)) return 0;
        size_t total = 0;
        while (total < want) {
            DWORD got = 0;
            const DWORD chunk = static_cast<DWORD>(std::min<size_t>(want - total, 1u << 20));
            if (!ReadFile(file, into + total, chunk, &got, nullptr) || got == 0) break;
            total += got;
        }
        return total;
    };

    uint8_t profile = 0;
    uint8_t head[16] = {};
    if (readAt(0, head, sizeof(head)) == sizeof(head)) {
        static const char* const kFirstBoxes[] = { "ftyp", "moov", "mdat", "free", "wide", "skip" };
        bool mp4Family = false;
        for (const char* box : kFirstBoxes) mp4Family = mp4Family || std::memcmp(head + 4, box, 4) == 0;
        if (head[0] == 0x1A && head[1] == 0x45 && head[2] == 0xDF && head[3] == 0xA3) {
            // Matroska: the tracks are described before the first cluster of media data
            std::vector<uint8_t> buf(4u << 20);
            profile = MediaSniff::H264ProfileInMatroskaHead(buf.data(), readAt(0, buf.data(), buf.size()));
        } else if (mp4Family) {
            // Box by box to 'moov', which lies before or after the media data
            uint64_t pos = 0;
            for (int guard = 0; guard < 4096; ++guard) {
                uint8_t box[16];
                if (readAt(pos, box, 16) < 8) break;
                uint64_t boxSize = (uint64_t(box[0]) << 24) | (uint64_t(box[1]) << 16) | (uint64_t(box[2]) << 8) | box[3];
                uint64_t headerSize = 8;
                if (boxSize == 1) {
                    boxSize = 0;
                    for (int k = 0; k < 8; ++k) boxSize = (boxSize << 8) | box[8 + k];
                    headerSize = 16;
                }
                if (std::memcmp(box + 4, "moov", 4) == 0) {
                    const uint64_t cap = 64u << 20;     // (also what is read of a box that gives no size)
                    const uint64_t want = (boxSize > headerSize) ? std::min<uint64_t>(boxSize - headerSize, cap) : cap;
                    std::vector<uint8_t> moov(static_cast<size_t>(want));
                    profile = MediaSniff::H264ProfileInMp4Boxes(moov.data(), readAt(pos + headerSize, moov.data(), moov.size()));
                    break;
                }
                if (boxSize < headerSize) break;        // 0: the last box of the file, and it was not 'moov'
                pos += boxSize;
            }
        }
    }
    CloseHandle(file);
    return profile;
}

int MediaPlayer::ProbeFiles(const std::wstring& listFile, const std::wstring& resultFile, bool convert) {
#ifndef _WIN32
    (void)listFile; (void)resultFile; (void)convert;
    return 2;       // (no media engine behind this class there)
#else
    std::vector<uint8_t> listBytes;
    if (!PathUtils::ReadFileBytes(listFile, 16u << 20, listBytes)) return 2;
    std::vector<std::wstring> paths;
    {
        const std::wstring all = PathUtils::Utf8ToWide(std::string(listBytes.begin(), listBytes.end()));
        size_t at = 0;
        while (at < all.size()) {
            size_t end = all.find(L'\n', at);
            if (end == std::wstring::npos) end = all.size();
            std::wstring line = PathUtils::Trim(std::wstring_view(all).substr(at, end - at));
            if (!line.empty() && line[0] == 0xFEFF) line.erase(0, 1);
            if (!line.empty()) paths.push_back(std::move(line));
            at = end + 1;
        }
    }
    HANDLE out = CreateFileW(resultFile.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) return 2;
    const auto write = [&](const std::wstring& line) {
        const std::string utf8 = PathUtils::WideToUtf8(line + L"\r\n");
        DWORD written = 0;
        WriteFile(out, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
        FlushFileBuffers(out);      // a file that hangs the player is then the one after the last line
    };

    MediaPlayer player;
    player.Initialize(nullptr);
    player.SetMuted(true);
    if (convert && !MediaConvert::FindConverter()) write(L"(no ffmpeg.exe found)");
    int failed = 0;
    for (const std::wstring& path : paths) {
        write(L"B\t" + path);
        player.OpenAndPlay(path);
        std::wstring verdict = L"NOANSWER";
        std::wstring how;                       // "" or how the converted copy came about
        ULONGLONG start = GetTickCount64();
        while (GetTickCount64() - start < 12000) {
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            player.ContinueOpening();
            if (convert && player.CanConvert()) player.StartConversion();
            if (player.Converting() || (player.m_playingCopy && player.Failed())) {
                start = GetTickCount64();       // (a conversion takes as long as it takes)
                how = L"\tconverted";
                Sleep(20);
                continue;
            }
            if (player.Failed()) {
                uint32_t kind = 0, result = 0;
                player.EngineError(kind, result);
                wchar_t code[40];
                swprintf_s(code, L"%u/0x%08X", kind, result);
                const bool refused = player.m_unknownToWindows || player.m_refusedH264Profile != 0 || player.m_flvProblem != 0;
                verdict = std::wstring(L"FAILS\t") + (refused ? L"refused" : code) + L"\t" + player.FailureText(false);
                break;
            }
            // Plays: the clock runs, and a film has a picture of a known size
            DWORD w = 0, h = 0;
            const bool video = player.HasVideo() && player.m_engine && SUCCEEDED(player.m_engine->GetNativeVideoSize(&w, &h)) && w > 0;
            if (player.GetCurrentTimeSec() > 0.25 && (video || !player.HasVideo())) {
                wchar_t info[96];
                swprintf_s(info, L"%s\t%ux%u\t%.2f s", video ? L"video" : L"audio", w, h, player.GetDurationSec());
                verdict = std::wstring(L"PLAYS\t") + info + (player.m_playingCopy ? L"\trepacked" : how);
                break;
            }
            Sleep(40);
        }
        if (verdict.rfind(L"PLAYS", 0) != 0) ++failed;
        write(L"E\t" + verdict);
        player.CloseMedia();
    }
    player.Shutdown();
    MediaConvert::CleanUp();
    write(L"D\t" + std::to_wstring(paths.size()) + L" files, " + std::to_wstring(failed) + L" not playing");
    CloseHandle(out);
    return 0;
#endif
}

void MediaPlayer::TogglePlayPause() {
    if (!m_engine || Failed()) return;
    if (m_engine->IsPaused()) {
        m_engine->Play();
    } else {
        m_engine->Pause();
    }
}

bool MediaPlayer::IsPlaying() const {
    return m_engine && !Failed() && !m_engine->IsPaused() && !m_engine->IsEnded();
}

bool MediaPlayer::HasVideo() const {
    return m_engine && (m_engine->HasVideo() != FALSE);
}

double MediaPlayer::GetCurrentTimeSec() const {
    return m_engine ? m_engine->GetCurrentTime() : 0.0;
}

double MediaPlayer::GetDurationSec() const {
    if (!m_engine) return 0.0;
    double d = m_engine->GetDuration();
    return std::isnan(d) || std::isinf(d) ? 0.0 : d;
}

void MediaPlayer::SeekToSeconds(double sec) {
    if (!m_engine) return;
    double dur = GetDurationSec();
    if (dur > 0.0) {
        sec = std::clamp(sec, 0.0, dur);
        m_engine->SetCurrentTime(sec);
    }
}

ID2D1Bitmap* MediaPlayer::GetCurrentVideoFrame(ID2D1RenderTarget* rt, uint32_t& outW, uint32_t& outH) {
    outW = m_videoW;
    outH = m_videoH;
    if (!rt || !m_engine || !m_wicFactory || !m_engine->HasVideo()) {
        return nullptr;
    }

    DWORD nw = 0, nh = 0;
    if (FAILED(m_engine->GetNativeVideoSize(&nw, &nh)) || nw == 0 || nh == 0) {
        return m_d2dBitmap;
    }

    // Cap decode transfer buffer at 1920x1080 for smooth 60fps CPU->GPU copy
    uint32_t targetW = nw;
    uint32_t targetH = nh;
    if (targetW > 1920) {
        targetH = std::max(1u, (targetH * 1920) / targetW);
        targetW = 1920;
    }

    if (targetW != m_videoW || targetH != m_videoH || !m_wicBitmap || !m_d2dBitmap) {
        DiscardDeviceResources();
        m_videoW = targetW;
        m_videoH = targetH;
        m_wicFactory->CreateBitmap(targetW, targetH, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &m_wicBitmap);
        D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        rt->CreateBitmap(D2D1::SizeU(targetW, targetH), nullptr, 0, &props, &m_d2dBitmap);
    }

    LONGLONG pts = 0;
    if (m_engine->OnVideoStreamTick(&pts) == S_OK && m_wicBitmap && m_d2dBitmap) {
        RECT dstRect = { 0, 0, static_cast<LONG>(m_videoW), static_cast<LONG>(m_videoH) };
        MFARGB bg = { 0, 0, 0, 255 };
        if (SUCCEEDED(m_engine->TransferVideoFrame(m_wicBitmap.Get(), nullptr, &dstRect, &bg))) {
            ComPtr<IWICBitmapLock> lock;
            WICRect lockRect = { 0, 0, static_cast<INT>(m_videoW), static_cast<INT>(m_videoH) };
            if (SUCCEEDED(m_wicBitmap->Lock(&lockRect, WICBitmapLockRead, &lock)) && lock) {
                UINT cbBufferSize = 0;
                UINT cbStride = 0;
                BYTE* pv = nullptr;
                if (SUCCEEDED(lock->GetStride(&cbStride)) &&
                    SUCCEEDED(lock->GetDataPointer(&cbBufferSize, &pv)) && pv) {
                    D2D1_RECT_U destU = D2D1::RectU(0, 0, m_videoW, m_videoH);
                    m_d2dBitmap->CopyFromMemory(&destU, pv, cbStride);
                }
            }
        }
    }

    outW = nw;
    outH = nh;
    return m_d2dBitmap;
}

} // namespace Explorer2
