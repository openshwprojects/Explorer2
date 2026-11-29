// DocReadersAndroidAudioSys.cpp — Modular Android AXML/ARSC, Forensic ASL/Journal/PPK, GeoIP/RRD & Audio Readers
#include "DocReaders.h"
#include "FormatSupport.h"
#include "PathUtils.h"
#include "StreamCodecs.h"
#include "Base64.h"
#include "ByteIO.h"
#include "ReaderTextUtils.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Explorer2 {

#include "formats/common/FormatPrologueCommon.h"
#include "formats/common/FormatLoaderDispatch.h"
#include "formats/common/GpsTrackMap.h"
#define E2_DOC_FORMAT_CORE_ONLY
#include "formats/common/DocFormatCommon.h"
#undef E2_DOC_FORMAT_CORE_ONLY
#include "formats/common/AndroidResChunkCommon.h"

#include "formats/docs/AndroidBinaryXmlAxml.h"
#include "formats/docs/AndroidResourceTableArsc.h"
#include "formats/security/AppleSystemLogAsl.h"
#include "formats/security/SystemdJournalLog.h"
#include "formats/security/PuTTYPrivateKeyPpk.h"
#include "formats/data/MaxMindGeoIpMmdb.h"
#include "formats/data/RrdToolDatabase.h"
#include "formats/audio/CreativeVoiceVocAudio.h"
#include "formats/audio/SunNeXtAuAudio.h"
#include "formats/audio/SonyWave64Audio.h"

namespace DocReaders {

namespace {
constexpr LoaderDispatch::DocEntry kAndroidAudioSysDocTable[] = {
    { L".axml",    Formats::ParseAndroidBinaryXmlAxml     },
    { L".arsc",    Formats::ParseAndroidResourceTableArsc },
    { L".asl",     Formats::ParseAppleSystemLogAsl        },
    { L".journal", Formats::ParseSystemdJournalLog        },
    { L".ppk",     Formats::ParsePuTTYPrivateKeyPpk       },
    { L".mmdb",    Formats::ParseMaxMindGeoIpMmdb         },
    { L".rrd",     Formats::ParseRrdToolDatabase          },
    { L".voc",     Formats::ParseCreativeVoiceVocAudio    },
    { L".au",      Formats::ParseSunNeXtAuAudio           },
    { L".w64",     Formats::ParseSonyWave64Audio          },
};
} // namespace

bool IsAndroidOrAudioSysDocExtension(const std::wstring& extLower) {
    return LoaderDispatch::HasDocExt(kAndroidAudioSysDocTable, extLower);
}

bool TryParseAndroidOrAudioSysDoc(
    const std::vector<uint8_t>& raw,
    const std::wstring& extLower,
    const std::wstring& fullPath,
    ParsedOfficeDocument& outDoc)
{
    (void)fullPath;
    bool matched = false;
    return LoaderDispatch::DispatchDoc(kAndroidAudioSysDocTable, raw, extLower, outDoc, matched);
}

} // namespace DocReaders

} // namespace Explorer2
