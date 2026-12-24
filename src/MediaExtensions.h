#pragma once
// MediaExtensions.h — which files go to the built-in player (MediaPlayer, Media Foundation), by extension.
//
// An extension is listed only when every file of that kind that was tried plays with what Windows 10 brings:
// MP4 / QuickTime / 3GPP (H.264 or MPEG-4 video), Matroska / WebM (H.264, VP8, VP9), AVI and DivX, ASF (WMV),
// and Blu-ray / AVCHD transport streams with H.264. What a listed container holds still decides: HEVC, AV1,
// MPEG-2 or ProRes inside need a decoder Windows does not bring, and the player then says so (MediaPlayer::Failed).
// Flash Video (.flv) is listed although Windows has no reader for it: the player shows Windows its H.264 and AAC
// frames as an MP4 file (FlvAsMp4.h); an FLV file with Sorenson or VP6 video gets the "cannot be played" card.
//
// Not listed, on purpose:
//   .rm .rmvb .mxf .ogv .mpg .mpeg .vob .wtv        Windows has no reader or no decoder for them: such a file
//                                                   would open the player only to say that it cannot be played
//   .ts .mts .asf .mod .amr                         also another format here (TypeScript, Minetest schematic,
//                                                   motion capture skeleton, tracker module, speech codec file)
//
// Films Windows cannot play become playable where ffmpeg.exe is installed (MediaConvert.h). Only then are the
// extensions of the first group listed too: without it they keep opening in the program the system has for them.
#include <atomic>
#include <string>

namespace Explorer2 {

namespace MediaExtensionDetail {

template <size_t N>
inline bool Listed(const wchar_t* const (&list)[N], const std::wstring& extLower) {
    for (const wchar_t* e : list) {
        if (extLower == e) return true;
    }
    return false;
}

} // namespace MediaExtensionDetail

// Whether films can be converted for the player (set once ffmpeg.exe has been found)
inline std::atomic<bool>& MediaConverterPresent() {
    static std::atomic<bool> present{ false };
    return present;
}

// Films that play only after a conversion, whatever is in them
inline bool IsConvertibleVideoExtension(const std::wstring& extLower) {
    static constexpr const wchar_t* kConvertible[] = {
        L".rm", L".rmvb", L".mxf", L".ogv", L".ogm", L".mpg", L".mpeg", L".mpe", L".m1v", L".m2v", L".vob", L".wtv", L".dv",
    };
    return MediaExtensionDetail::Listed(kConvertible, extLower);
}

// Those of them Windows has no reader for at all. They are never handed to its media engine, which does not turn
// all of them down: it takes a raw .dv file for sound, plays minutes of noise, and crashes when that is closed.
inline bool IsUnknownToWindows(const std::wstring& extLower) {
    static constexpr const wchar_t* kUnknown[] = { L".rm", L".rmvb", L".mxf", L".ogv", L".ogm", L".dv" };
    return MediaExtensionDetail::Listed(kUnknown, extLower);
}

inline bool IsVideoExtension(const std::wstring& extLower) {
    static constexpr const wchar_t* kVideo[] = {
        L".mp4", L".m4v", L".mov", L".qt", L".f4v", L".3gp", L".3gpp", L".3g2", L".3gp2",
        L".mkv", L".webm", L".avi", L".divx", L".wmv", L".m2ts", L".flv",
    };
    return MediaExtensionDetail::Listed(kVideo, extLower) ||
           (MediaConverterPresent().load(std::memory_order_relaxed) && IsConvertibleVideoExtension(extLower));
}

inline bool IsAudioExtension(const std::wstring& extLower) {
    static constexpr const wchar_t* kAudio[] = {
        L".mp3", L".mp2", L".wav", L".flac", L".ogg", L".oga", L".opus", L".m4a", L".aac", L".ac3",
        L".wma", L".mka", L".weba",
    };
    return MediaExtensionDetail::Listed(kAudio, extLower);
}

} // namespace Explorer2
