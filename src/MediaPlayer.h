#pragma once
#include "MediaConvert.h"
#include "Types.h"
#include <d2d1.h>
#include <wincodec.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfmediaengine.h>
#include <wrl/client.h>
#include <memory>
#include <string>

namespace Explorer2 {

class MediaPlayer {
public:
    MediaPlayer();
    ~MediaPlayer();

    bool Initialize(HWND notifyHwnd);
    void Shutdown();
    void DiscardDeviceResources();

    // Loads and starts playing a video or audio file (zero disk lock for files <= 128MB!). True also for a file
    // that turns out not to play: Failed() tells, as soon as Windows has found out.
    bool OpenAndPlay(const std::wstring& path);
    void CloseMedia();
    // A Flash Video file is made ready on another thread (FlvAsMp4.h: all its frames are indexed first); this hands
    // it to the engine once that is done. Called from the window's media timer. True when the state changed.
    bool ContinueOpening();

    void TogglePlayPause();
    bool IsPlaying() const;
    bool HasMedia() const { return !m_currentPath.empty(); }
    bool HasVideo() const;
    const std::wstring& GetCurrentPath() const { return m_currentPath; }

    // The file that was opened cannot be played, and why, in words for the user. A file whose video Windows has no
    // decoder for, or no reader, fails here instead of showing an empty player.
    bool Failed() const;
    std::wstring FailureText(bool polish) const;

    // A film that failed can be converted when ffmpeg.exe is there (MediaConvert.h); the converted copy then plays in
    // its place, still under the path of the original. ContinueOpening() follows the conversion. CloseMedia() ends it.
    bool CanConvert() const;
    bool WantsConversion() const { return !m_conversionCancelled && CanConvert(); }     // nobody has said no yet
    bool StartConversion();
    void CancelConversion();
    bool Converting() const { return m_conversion != nullptr; }
    float ConversionFraction() const;                   // 0..1, negative while it is not known
    std::wstring ConversionText(bool polish) const;

    // The same for an error the engine reports (MF_MEDIA_ENGINE_ERR and its HRESULT)
    static std::wstring DescribeEngineError(uint32_t errorKind, uint32_t errorResult, bool polish);
    // profile_idc of the H.264 video of an MP4 family or Matroska file; 0 when it has none or cannot be told
    static uint8_t H264ProfileOfFile(const std::wstring& path);
    // `Explorer2.exe --probe-media <listFile> <resultFile>`: opens every file of the list with this player and
    // writes what became of it (plays / fails and why / no answer), one line per file. Returns the process exit code.
    // `convert` (--probe-media-convert): a file that fails is converted with ffmpeg and tried again.
    static int ProbeFiles(const std::wstring& listFile, const std::wstring& resultFile, bool convert);

    double GetCurrentTimeSec() const;
    double GetDurationSec() const;
    void SeekToSeconds(double sec);

    // Playback volume (0.0 .. 1.0) and mute. Kept by the player, not by the file: the next file plays as loud.
    void SetVolume(double volume);
    double GetVolume() const { return m_volume; }
    void SetMuted(bool muted);
    bool IsMuted() const { return m_muted; }

    // Updates and returns the current video frame as a Direct2D bitmap
    ID2D1Bitmap* GetCurrentVideoFrame(ID2D1RenderTarget* rt, uint32_t& outW, uint32_t& outH);

private:
    void RecreateEngine();
    void ApplyVolume();
    // Hands a file on disk to the engine: from memory when it is small enough
    void GiveToEngine(const std::wstring& file);
    bool BeginConversion(bool allowCopy);
    bool ContinueConversion();
    std::wstring PlaybackFailureText(bool polish) const;    // without what became of a conversion
    // The error the engine holds for the file it has now; false while it has none
    bool EngineError(uint32_t& errorKind, uint32_t& errorResult) const;

    double m_volume = 1.0;
    bool m_muted = false;
    HWND m_notifyHwnd = nullptr;
    bool m_mfInitialized = false;
    std::wstring m_currentPath;
    bool m_unknownToWindows = false;    // the file was not given to the engine: Windows has no reader for its kind
    uint8_t m_refusedH264Profile = 0;   // the file was not given to the engine: its H.264 profile would hang it
    // A Flash Video file that cannot be played: the FLV CodecID of its video (Windows has no decoder for it), or
    // -1 when it holds no H.264 video at all; 0 while there is nothing to say
    int m_flvProblem = 0;
    struct FlvPreparation;
    std::shared_ptr<FlvPreparation> m_flvPreparation;   // the file being indexed, until ContinueOpening takes it

    std::shared_ptr<MediaConvert::Job> m_conversion;    // running, until ContinueOpening takes its result
    int m_conversionPercentShown = -1;
    bool m_conversionOver = false;                      // it was tried: there is no second time for this file
    bool m_conversionCancelled = false;
    bool m_playingCopy = false;                         // what plays has the original's own video, only repacked
    bool m_conversionNoSpace = false;
    std::wstring m_conversionError;                     // what ffmpeg said when it failed

    Microsoft::WRL::ComPtr<IMFMediaEngine> m_engine;
    Microsoft::WRL::ComPtr<IMFMediaEngineEx> m_engineEx;
    Microsoft::WRL::ComPtr<IMFByteStream> m_activeByteStream;
    Microsoft::WRL::ComPtr<IWICImagingFactory> m_wicFactory;
    Microsoft::WRL::ComPtr<IWICBitmap> m_wicBitmap;
    ID2D1Bitmap* m_d2dBitmap = nullptr;
    uint32_t m_videoW = 0;
    uint32_t m_videoH = 0;
};

} // namespace Explorer2
