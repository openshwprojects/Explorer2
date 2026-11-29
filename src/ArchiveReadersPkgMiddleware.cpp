// ArchiveReadersPkgMiddleware.cpp — Software Package, Nix/Browser & Game Middleware Resource Archive Readers
#include "ArchiveReaders.h"
#include "FormatSupport.h"
#include "PathUtils.h"
#include "ZipDeflate.h"
#include "StreamCodecs.h"
#include "ByteIO.h"
#include "ReaderTextUtils.h"
#include "formats/common/ArchiveFormatCommon.h"
#include "formats/common/GamePakArchiveCommon.h"

namespace Explorer2 {
#include "formats/common/FormatPrologueCommon.h"
#include "formats/common/FormatLoaderDispatch.h"
} // namespace Explorer2

#include "formats/archives/MozillaMarArchive.h"
#include "formats/archives/ChromeExtensionCrx.h"
#include "formats/archives/NixArchiveNar.h"
#include "formats/archives/CriwareCpkArchive.h"
#include "formats/archives/PlayStationPsarcArchive.h"
#include "formats/archives/TotalAnnihilationHpi.h"
#include "formats/archives/Heroes2AggArchive.h"
#include "formats/archives/PetroglyphMegArchive.h"
#include "formats/archives/RelicEssenceSgaArchive.h"
#include "formats/archives/SegaDivaFarcArchive.h"

namespace Explorer2::ArchiveReaders {

bool IsSystemRetroArchiveExtension(const std::wstring& extLower);
bool TryInspectSystemRetroArchive(
    const std::wstring& archivePath,
    const uint8_t* data,
    size_t size,
    const std::wstring& extLower,
    ArchiveSummaryInfo& outInfo);
bool TryExtractSystemRetroArchive(
    const std::wstring& archivePath,
    const uint8_t* data,
    size_t size,
    const std::wstring& extLower,
    const std::wstring& normTarget,
    std::vector<uint8_t>& outBytes);

namespace {

bool SniffMar(const uint8_t* data, size_t size) {
    return size >= 16u && std::memcmp(data, "MAR1", 4) == 0;
}
bool SniffCrx(const uint8_t* data, size_t size) {
    return size >= 36u && std::memcmp(data, "Cr24", 4) == 0 &&
           (ByteIO::RdU32LE(data + 4u) == 2u || ByteIO::RdU32LE(data + 4u) == 3u);
}
bool SniffNar(const uint8_t* data, size_t size) {
    return size >= 56u && ByteIO::RdU64LE(data) == 13ULL && std::memcmp(data + 8u, "nix-archive-1", 13) == 0;
}
bool SniffCpk(const uint8_t* data, size_t size) {
    return size >= 64u && std::memcmp(data, "CPK ", 4) == 0 && std::memcmp(data + 16u, "@UTF", 4) == 0;
}
bool SniffPsarc(const uint8_t* data, size_t size) {
    return size >= 62u && std::memcmp(data, "PSAR", 4) == 0 && ByteIO::RdU16BE(data + 4u) == 1u;
}
bool SniffHpi(const uint8_t* data, size_t size) {
    return size >= 28u && std::memcmp(data, "HAPI", 4) == 0;
}
bool SniffSga(const uint8_t* data, size_t size) {
    return size >= 204u && std::memcmp(data, "_ARCHIVE", 8) == 0;
}
bool SniffFarc(const uint8_t* data, size_t size) {
    return size >= 16u && (std::memcmp(data, "FArc", 4) == 0 || std::memcmp(data, "FArC", 4) == 0);
}

constexpr LoaderDispatch::ArchiveEntry kPkgMiddlewareArchiveTable[] = {
    { L".mar",   Formats::InspectMozillaMarArchive,       Formats::ExtractMozillaMarEntry,        SniffMar   },
    { L".crx",   Formats::InspectChromeExtensionCrx,      Formats::ExtractChromeExtensionCrxEntry,SniffCrx   },
    { L".nar",   Formats::InspectNixArchiveNar,           Formats::ExtractNixArchiveNarEntry,     SniffNar   },
    { L".cpk",   Formats::InspectCriwareCpkArchive,       Formats::ExtractCriwareCpkEntry,        SniffCpk   },
    { L".psarc", Formats::InspectPlayStationPsarcArchive, Formats::ExtractPlayStationPsarcEntry,  SniffPsarc },
    { L".hpi",   Formats::InspectTotalAnnihilationHpi,    Formats::ExtractTotalAnnihilationHpiEntry, SniffHpi },
    { L".agg",   Formats::InspectHeroes2AggArchive,       Formats::ExtractHeroes2AggEntry                    },
    { L".meg",   Formats::InspectPetroglyphMegArchive,    Formats::ExtractPetroglyphMegEntry                 },
    { L".sga",   Formats::InspectRelicEssenceSgaArchive,  Formats::ExtractRelicEssenceSgaEntry,   SniffSga   },
    { L".farc",  Formats::InspectSegaDivaFarcArchive,     Formats::ExtractSegaDivaFarcEntry,      SniffFarc  },
};

} // namespace

bool IsPkgMiddlewareArchiveExtension(const std::wstring& extLower) {
    return LoaderDispatch::HasArchiveExt(kPkgMiddlewareArchiveTable, extLower) ||
           IsSystemRetroArchiveExtension(extLower);
}

bool TryInspectPkgMiddlewareArchive(
    const std::wstring& archivePath,
    const uint8_t* data,
    size_t size,
    const std::wstring& extLower,
    ArchiveSummaryInfo& outInfo)
{
    bool matched = false;
    const bool ok = LoaderDispatch::DispatchArchiveInspect(kPkgMiddlewareArchiveTable, data, size, extLower, outInfo, matched);
    return matched ? ok : TryInspectSystemRetroArchive(archivePath, data, size, extLower, outInfo);
}

bool TryExtractPkgMiddlewareArchive(
    const std::wstring& archivePath,
    const uint8_t* data,
    size_t size,
    const std::wstring& extLower,
    const std::wstring& normTarget,
    std::vector<uint8_t>& outBytes)
{
    bool matched = false;
    const bool ok = LoaderDispatch::DispatchArchiveExtract(kPkgMiddlewareArchiveTable, data, size, extLower, normTarget, outBytes, matched);
    return matched ? ok : TryExtractSystemRetroArchive(archivePath, data, size, extLower, normTarget, outBytes);
}

} // namespace Explorer2::ArchiveReaders
