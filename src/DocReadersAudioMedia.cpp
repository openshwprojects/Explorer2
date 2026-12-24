// DocReadersAudioMedia.cpp — Audio, Trackers, DAWs, Chiptunes, Video Timelines, Subtitles, E-Books & iWork Readers
// Compiled in its own translation unit so DocReaders.cpp stays fast and low-memory on MSVC and Linux GCC.
#include "DocReaders.h"
#include "FormatSupport.h"
#include "ReaderGuard.h"
#include "PathUtils.h"
#include "ZipDeflate.h"
#include "FaxDecoder.h"
#include "Ole2Compound.h"
#ifdef _WIN32
#include <wincrypt.h>
#endif
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iomanip>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace Explorer2 {

#include "formats/common/FormatLoaderDispatch.h"
#include "formats/common/GpsTrackMap.h"
#include "formats/common/DocFormatCommon.h"
#include "formats/audio/CueSheet.h"
#include "formats/audio/PlaylistM3u.h"
#include "formats/audio/PlaylistPls.h"
#include "formats/audio/MidiFile.h"
#include "formats/audio/Mp3Audio.h"   // first: its ID3v2 tag parser also reads WAV / AIFF "id3 " chunks and FLAC prefixes
#include "formats/audio/WavAudio.h"
#include "formats/audio/FlacAudio.h"
#include "formats/audio/AiffAudio.h"
#include "formats/audio/OggVorbisAudio.h"
#include "formats/audio/OpusAudio.h"
#include "formats/audio/SpeexAudio.h"
#include "formats/audio/TrackerMod.h"
#include "formats/audio/TrackerXm.h"
#include "formats/audio/TrackerS3m.h"
#include "formats/audio/TrackerIt.h"
#include "formats/audio/SoundFontSf2.h"
#include "formats/audio/SoundFontSfz.h"
#include "formats/audio/MuseScoreMscz.h"
#include "formats/audio/AbletonAls.h"
#include "formats/audio/FlStudioFlp.h"
#include "formats/audio/GuitarProTab.h"
#include "formats/audio/ReaperRpp.h"
#include "formats/audio/ChiptuneSid.h"
#include "formats/audio/ChiptuneNsf.h"
#include "formats/audio/ChiptuneSpc.h"
#include "formats/audio/ChiptuneVgm.h"
#include "formats/audio/MusicXmlScore.h"
#include "formats/audio/MonkeysAudioApe.h"
#include "formats/audio/DsdStreamDsf.h"
#include "formats/audio/TrueAudioTta.h"
#include "formats/audio/AmrAudio.h"
#include "formats/docs/EmailEml.h"
#include "formats/docs/UnixMbox.h"
#include "formats/docs/CmxEdl.h"
#include "formats/docs/FinalCutFcpxml.h"
#include "formats/docs/OpenTimelineOtio.h"
#include "formats/docs/VobSubIdx.h"
#include "formats/docs/VobSubMpegSub.h"
#include "formats/docs/BluraySup.h"
#include "formats/docs/MicroDvdSub.h"
#include "formats/docs/SubViewerSub.h"
#include "formats/docs/LrcLyrics.h"
#include "formats/docs/YouTubeSbv.h"
#include "formats/docs/TimedTextTtml.h"
#include "formats/docs/SamiSubtitles.h"
#include "formats/docs/KindleMobi.h"
#include "formats/docs/DjVuPage.h"
#include "formats/docs/DjVuFile.h"
#include "formats/docs/DjVuDoc.h"
#include "formats/docs/ChmHelp.h"
#include "formats/docs/AdobeXmp.h"
#include "formats/docs/UnrealAssetDoc.h"
#include "formats/docs/UnityYamlScene.h"
#include "formats/docs/VisioVsdx.h"
#include "formats/docs/AppleIwa.h"
#include "formats/docs/ApplePages.h"
#include "formats/docs/AppleNumbers.h"
#include "formats/docs/AppleKeynote.h"

namespace DocReaders {

namespace {

using Bytes = std::vector<uint8_t>;

// Extensions that more than one kind of file uses: the readers are tried in turn
bool ParseOggFamilyAsOpus(const Bytes& raw, const std::wstring& ext, ParsedOfficeDocument& out) {
    return Formats::ParseOpusAudioDoc(raw, ext, out) || Formats::ParseOggVorbisAudioDoc(raw, ext, out);
}
bool ParseOggFamilyAsSpeex(const Bytes& raw, const std::wstring& ext, ParsedOfficeDocument& out) {
    return Formats::ParseSpeexAudioDoc(raw, ext, out) || Formats::ParseOggVorbisAudioDoc(raw, ext, out);
}
bool ParseOggFamilyAsVorbis(const Bytes& raw, const std::wstring& ext, ParsedOfficeDocument& out) {
    return Formats::ParseOggVorbisAudioDoc(raw, ext, out) || Formats::ParseOpusAudioDoc(raw, ext, out) ||
           Formats::ParseSpeexAudioDoc(raw, ext, out);
}
bool ParseAnySubFile(const Bytes& raw, ParsedOfficeDocument& out) {
    return Formats::ParseVobSubSpuDoc(raw, out) || Formats::ParseMicroDvdSubDoc(raw, out) || Formats::ParseSubViewerSubDoc(raw, out);
}

constexpr LoaderDispatch::DocEntry kAudioScoreDocTable[] = {
    { L".cue",      Formats::ParseCueSheetDoc       },
    { L".m3u",      Formats::ParsePlaylistM3uDoc    },
    { L".m3u8",     Formats::ParsePlaylistM3uDoc    },
    { L".pls",      Formats::ParsePlaylistPlsDoc    },
    { L".mid",      Formats::ParseMidiFileDoc       },
    { L".midi",     Formats::ParseMidiFileDoc       },
    { L".wav",      Formats::ParseWavAudioDoc       },
    { L".flac",     Formats::ParseFlacAudioDoc      },
    { L".aiff",     Formats::ParseAiffAudioDoc      },
    { L".aif",      Formats::ParseAiffAudioDoc      },
    { L".aifc",     Formats::ParseAiffAudioDoc      },
    { L".mp3",      Formats::ParseMp3AudioDoc       },
    { L".opus",     ParseOggFamilyAsOpus            },
    { L".spx",      ParseOggFamilyAsSpeex           },
    { L".ogg",      ParseOggFamilyAsVorbis          },
    { L".ape",      Formats::ParseMonkeysAudioApeDoc },
    { L".dsf",      Formats::ParseDsdStreamDsfDoc   },
    { L".tta",      Formats::ParseTrueAudioTtaDoc   },
    { L".amr",      Formats::ParseAmrAudioDoc       },
    { L".awb",      Formats::ParseAmrAudioDoc       },
    { L".mod",      Formats::ParseTrackerModDoc     },
    { L".xm",       Formats::ParseTrackerXmDoc      },
    { L".s3m",      Formats::ParseTrackerS3mDoc     },
    { L".it",       Formats::ParseTrackerItDoc      },
    { L".sf2",      Formats::ParseSoundFontSf2Doc   },
    { L".sfz",      Formats::ParseSoundFontSfzDoc   },
    { L".mscz",     Formats::ParseMuseScoreMsczDoc  },
    { L".als",      Formats::ParseAbletonAlsDoc     },
    { L".flp",      Formats::ParseFlStudioFlpDoc    },
    { L".gp",       Formats::ParseGuitarProTabDoc   },
    { L".gp3",      Formats::ParseGuitarProTabDoc   },
    { L".gp4",      Formats::ParseGuitarProTabDoc   },
    { L".gp5",      Formats::ParseGuitarProTabDoc   },
    { L".rpp",      Formats::ParseReaperRppDoc      },
    { L".sid",      Formats::ParseChiptuneSidDoc    },
    { L".nsf",      Formats::ParseChiptuneNsfDoc    },
    { L".nsfe",     Formats::ParseChiptuneNsfDoc    },
    { L".spc",      Formats::ParseChiptuneSpcDoc    },
    { L".vgm",      Formats::ParseChiptuneVgmDoc    },
    { L".vgz",      Formats::ParseChiptuneVgmDoc    },
    { L".musicxml", Formats::ParseMusicXmlScoreDoc  },
    { L".mxl",      Formats::ParseMusicXmlScoreDoc  },
};

constexpr LoaderDispatch::DocEntry kTimelinePublishingDocTable[] = {
    { L".eml",     Formats::ParseEmailEmlDoc        },
    { L".mbox",    Formats::ParseUnixMboxDoc        },
    { L".edl",     Formats::ParseCmxEdlDoc          },
    { L".fcpxml",  Formats::ParseFinalCutFcpxmlDoc  },
    { L".otio",    Formats::ParseOpenTimelineOtioDoc },
    { L".idx",     Formats::ParseVobSubIdxDoc       },
    { L".sup",     Formats::ParseBluraySupDoc       },
    { L".sub",     ParseAnySubFile                  },
    { L".lrc",     Formats::ParseLrcLyrics          },
    { L".sbv",     Formats::ParseYouTubeSbv         },
    { L".ttml",    Formats::ParseTimedTextTtml      },
    { L".dfxp",    Formats::ParseTimedTextTtml      },
    { L".smi",     Formats::ParseSamiSubtitles      },
    { L".sami",    Formats::ParseSamiSubtitles      },
    { L".mobi",    Formats::ParseKindleMobiDoc      },
    { L".azw",     Formats::ParseKindleMobiDoc      },
    { L".azw3",    Formats::ParseKindleMobiDoc      },
    { L".prc",     Formats::ParseKindleMobiDoc      },
    { L".djvu",    Formats::ParseDjVuDoc            },
    { L".djv",     Formats::ParseDjVuDoc            },
    { L".chm",     Formats::ParseChmHelpDoc         },
    { L".xmp",     Formats::ParseAdobeXmpDoc        },
    { L".uasset",  Formats::ParseUnrealAssetDoc     },
    { L".umap",    Formats::ParseUnrealAssetDoc     },
    { L".prefab",  Formats::ParseUnityYamlSceneDoc  },
    { L".unity",   Formats::ParseUnityYamlSceneDoc  },
    { L".vsdx",    Formats::ParseVisioVsdxDoc       },
    { L".vsdm",    Formats::ParseVisioVsdxDoc       },
    { L".vstx",    Formats::ParseVisioVsdxDoc       },
    { L".vstm",    Formats::ParseVisioVsdxDoc       },
    { L".pages",   Formats::ParseApplePagesDoc      },
    { L".numbers", Formats::ParseAppleNumbersDoc    },
    { L".key",     Formats::ParseAppleKeynoteDoc    },
    { L".iwa",     Formats::ParseAppleIwaDoc        },
};

} // namespace

bool IsAudioOrPublishingDocExtension(const std::wstring& extLower) {
    return LoaderDispatch::HasDocExt(kAudioScoreDocTable, extLower) ||
           LoaderDispatch::HasDocExt(kTimelinePublishingDocTable, extLower);
}

// true: one of the readers of these tables made a document of the file
bool DispatchDocAudioAndPublishing(const std::vector<uint8_t>& raw, const std::wstring& extLower, ParsedOfficeDocument& outDoc) {
    bool matched = false;
    return LoaderDispatch::DispatchDoc(kAudioScoreDocTable, raw, extLower, outDoc, matched) ||
           LoaderDispatch::DispatchDoc(kTimelinePublishingDocTable, raw, extLower, outDoc, matched);
}

} // namespace DocReaders
} // namespace Explorer2
