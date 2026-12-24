// DocReaders.cpp - the document readers behind SpreadsheetDocViewer: src/formats/*.h, dispatched by extension.
// Moved out of SpreadsheetDocViewer.cpp so that they build without the viewer, also on Linux (see linux/).
// Binary/security, scientific/AI, and audio/publishing readers compile in dedicated DocReaders*.cpp units.
#include "DocReaders.h"
#include "FormatSupport.h"
#include "ReaderGuard.h"
#include "PathUtils.h"
#include "ZipDeflate.h"
#include "Ole2Compound.h"
#include "formats/common/AiModelDispatch.h"
#ifdef _WIN32
#include <wincrypt.h>
#endif
#include <cstdio>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>
#include <array>
#include <limits>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace Explorer2 {

namespace {

static int ExcelCellRefToColIndex(std::string_view cellRef, int* outRowIdx = nullptr) {
    int col = 0;
    size_t i = 0;
    while (i < cellRef.size() && ((cellRef[i] >= 'A' && cellRef[i] <= 'Z') || (cellRef[i] >= 'a' && cellRef[i] <= 'z'))) {
        char ch = (cellRef[i] >= 'a') ? static_cast<char>(cellRef[i] - 'a' + 'A') : cellRef[i];
        col = col * 26 + (ch - 'A' + 1);
        ++i;
    }
    if (outRowIdx) {
        int r = std::atoi(std::string(cellRef.substr(i)).c_str());
        *outRowIdx = std::max(0, r - 1);
    }
    return std::max(0, col - 1);
}

#include "formats/docs/Rtf.h"
#include "formats/docs/Epub.h"
#include "formats/docs/Fb2.h"
#include "formats/data/Sqlite.h"
#include "formats/data/Dbf.h"
#include "formats/data/Dif.h"
#include "formats/data/Sylk.h"

} // namespace

#include "formats/docs/Ics.h"
#include "formats/docs/Vcf.h"
#include "formats/docs/Srt.h"
#include "formats/docs/Vtt.h"
#include "formats/docs/Ass.h"
#include "formats/gis/Gpx.h"
#include "formats/gis/Kml.h"
#include "formats/gis/GeoJson.h"
#include "formats/gis/OpenStreetMap.h"
#include "formats/gis/GarminTcx.h"
#include "formats/docs/BibTex.h"
#include "formats/docs/RisCitation.h"
#include "formats/gis/NmeaGpsLog.h"
#include "formats/gis/IgcFlightLog.h"
#include "formats/common/FormatLoaderDispatch.h"
#include "formats/common/GpsTrackMap.h"
#include "formats/common/DocFormatCommon.h"
#include "formats/data/CsvDoc.h"
#include "formats/data/TsvDoc.h"
#include "formats/docs/ExcelXlsx.h"
#include "formats/docs/OpenDocumentOds.h"
#include "formats/docs/WordDocx.h"
#include "formats/docs/OpenDocumentOdt.h"
#include "formats/docs/PowerPointPptx.h"
#include "formats/docs/OpenDocumentOdp.h"
#include "formats/docs/WordLegacyDoc.h"
#include "formats/docs/ExcelLegacyXls.h"
#include "formats/docs/PowerPointLegacyPpt.h"
#include "formats/gis/EsriShapefileDoc.h"
#include "formats/gis/GeoPackageGpkg.h"
#include "formats/gis/KmzArchiveDoc.h"
#include "formats/gis/MbTilesMap.h"
#include "formats/docs/OutlookMsg.h"
#include "formats/docs/ExcelXlsb.h"
#include "formats/docs/OutlookPst.h"
#include "formats/docs/AdobeIdml.h"
#include "formats/docs/MimeHtmlMht.h"
#include "formats/docs/ApplePlist.h"
#include "formats/docs/ValveMaterialVmt.h"

namespace DocReaders {

constexpr size_t kDocReadLimit = 32 * 1024 * 1024;

static std::vector<uint8_t> ReadFileTail(const std::wstring& path, uint64_t fileSize, size_t want) {
    std::vector<uint8_t> tail;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return tail;
    const uint64_t start = (fileSize > want) ? fileSize - want : 0;
    LARGE_INTEGER at;
    at.QuadPart = static_cast<LONGLONG>(start);
    if (SetFilePointerEx(h, at, nullptr, FILE_BEGIN)) {
        tail.resize(static_cast<size_t>(fileSize - start));
        DWORD got = 0;
        if (!ReadFile(h, tail.data(), static_cast<DWORD>(tail.size()), &got, nullptr)) got = 0;
        tail.resize(got);
    }
    CloseHandle(h);
    return tail;
}

static bool InspectOfficeFileRaw(const std::wstring& fullPath, ParsedOfficeDocument& outDoc, uint64_t& bytesNotRead);

bool InspectOfficeFile(const std::wstring& fullPath, ParsedOfficeDocument& outDoc) try {
    uint64_t bytesNotRead = 0;
    bool ok = InspectOfficeFileRaw(fullPath, outDoc, bytesNotRead);
    if (ok && outDoc.valid && bytesNotRead > 0 && !outDoc.sourceReadFully) {
        outDoc.formatTitle += L" — only the first " + PathUtils::FormatByteSize(kDocReadLimit) + L" of " +
                              PathUtils::FormatByteSize(kDocReadLimit + bytesNotRead) + L" read";
    }
    if (ok && outDoc.valid) {
        if (outDoc.geoPoints.empty()) {
            Formats::ExtractGeoTrackFromSheets(outDoc);
        } else {
            outDoc.totalDistanceKm = 0.0;
            outDoc.totalAscentM = 0.0;
            for (size_t i = 0; i < outDoc.geoPoints.size(); ++i) {
                if (i > 0) {
                    const auto& prev = outDoc.geoPoints[i - 1];
                    double segKm = Formats::HaversineKm(prev.lat, prev.lon, outDoc.geoPoints[i].lat, outDoc.geoPoints[i].lon);
                    if (segKm < 500.0) {
                        outDoc.totalDistanceKm += segKm;
                    }
                    float dElev = outDoc.geoPoints[i].elevM - prev.elevM;
                    if (dElev > 0.2f && dElev < 2000.0f) {
                        outDoc.totalAscentM += dElev;
                    }
                }
                outDoc.geoPoints[i].cumDistKm = static_cast<float>(outDoc.totalDistanceKm);
            }
            outDoc.hasGeoTrack = outDoc.hasGeoTrack || (outDoc.geoPoints.size() >= 2);
        }
    }
    return ok;
} E2_READER_CATCH(L"Document reader", fullPath, { outDoc = ParsedOfficeDocument(); return false; })

#if defined(_MSC_VER)
#define E2_DOCCORE_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define E2_DOCCORE_NOINLINE __attribute__((noinline))
#else
#define E2_DOCCORE_NOINLINE
#endif

namespace {

constexpr uint8_t kOle2FileMagic[8] = { 0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1 };

bool StartsAsOle2(const std::vector<uint8_t>& raw) {
    return raw.size() >= 8 && std::memcmp(raw.data(), kOle2FileMagic, 8) == 0;
}
bool StartsAsZip(const std::vector<uint8_t>& raw) {
    return raw.size() >= 4 && raw[0] == 'P' && raw[1] == 'K' && raw[2] == 3 && raw[3] == 4;
}

// Text documents, spreadsheets and presentations: which of the three an office extension names
enum class OfficeFamily { None, Text, Sheet, Slides };

OfficeFamily OfficePackageFamily(const std::wstring& ext) {
    if (ext == L".docx" || ext == L".docm" || ext == L".dotx" || ext == L".dotm" || ext == L".odt" || ext == L".ott") return OfficeFamily::Text;
    if (ext == L".xlsx" || ext == L".xlsm" || ext == L".xltx" || ext == L".xltm" || ext == L".xlam" || ext == L".ods" || ext == L".ots") return OfficeFamily::Sheet;
    if (ext == L".pptx" || ext == L".ppsx" || ext == L".pptm" || ext == L".ppsm" || ext == L".potx" || ext == L".potm" ||
        ext == L".odp" || ext == L".otp") return OfficeFamily::Slides;
    return OfficeFamily::None;
}

// An office package its reader turned down. Three cases are told apart here: a password (an OOXML file with one is
// an OLE2 container holding the stream "EncryptedPackage"; an OpenDocument file names encryption-data in its
// manifest), and a file of the older binary format that carries the newer extension, which goes to its reader.
bool ReadUnopenedOfficePackage(const std::wstring& fullPath, const std::wstring& ext, ParsedOfficeDocument& outDoc) {
    const OfficeFamily family = OfficePackageFamily(ext);
    if (family == OfficeFamily::None) return false;
    std::vector<uint8_t> raw;
    if (!PathUtils::ReadFileBytes(fullPath, 64u << 20, raw) || raw.size() < 8) return false;

    if (StartsAsOle2(raw)) {
        Ole2::CompoundFile cf;
        if (!Ole2::ParseCompoundFile(raw.data(), raw.size(), cf)) return false;
        outDoc = ParsedOfficeDocument{};
        outDoc.filePath = fullPath;
        if (Ole2::FindStreamCaseInsensitive(cf, L"EncryptedPackage")) {
            return Formats::LegacyOfficeDetail::SayPasswordProtected(
                outDoc, family == OfficeFamily::Text ? L"Microsoft Word Document"
                      : family == OfficeFamily::Sheet ? L"Microsoft Excel Workbook" : L"Microsoft PowerPoint Presentation");
        }
        if (family == OfficeFamily::Text) return Formats::ParseWordLegacyDoc(raw, L".doc", outDoc);
        if (family == OfficeFamily::Sheet) return Formats::ParseExcelLegacyXls(raw, outDoc);
        return Formats::ParsePowerPointLegacyPpt(raw, L".ppt", outDoc);
    }
    if (StartsAsZip(raw) && ext.size() >= 3 && ext[1] == L'o') {
        std::vector<uint8_t> manifest;
        if (ZipDeflate::ExtractZipFileByName(fullPath, L"META-INF/manifest.xml", manifest) &&
            std::string_view(reinterpret_cast<const char*>(manifest.data()), manifest.size()).find("encryption-data") != std::string_view::npos) {
            outDoc = ParsedOfficeDocument{};
            outDoc.filePath = fullPath;
            return Formats::LegacyOfficeDetail::SayPasswordProtected(outDoc, L"OpenDocument file");
        }
    }
    return false;
}

E2_DOCCORE_NOINLINE bool DispatchOfficeZipContainers(const std::wstring& fullPath, const std::wstring& ext, ParsedOfficeDocument& outDoc, bool& outMatched) {
    outMatched = true;
    if (ext == L".epub") return ParseEpubDocument(fullPath, outDoc);
    if (ext == L".xlsb") return Formats::ParseExcelXlsbFile(fullPath, {}, outDoc);
    if (ext == L".idml") return Formats::ParseAdobeIdml(fullPath, {}, outDoc);

    bool ok = false;
    if (ext == L".ods" || ext == L".ots") {
        ok = Formats::ParseOpenDocumentOds(fullPath, outDoc);
    } else if (ext == L".xlsx" || ext == L".xlsm" || ext == L".xltx" || ext == L".xltm" || ext == L".xlam") {
        ok = Formats::ParseExcelXlsx(fullPath, outDoc) || Formats::ParseOpenDocumentOds(fullPath, outDoc);
    } else if (ext == L".odt" || ext == L".ott") {
        ok = Formats::ParseOpenDocumentOdt(fullPath, outDoc);
    } else if (ext == L".docx" || ext == L".docm" || ext == L".dotx" || ext == L".dotm") {
        ok = Formats::ParseWordDocx(fullPath, outDoc);
    } else if (ext == L".odp" || ext == L".otp") {
        ok = Formats::ParseOpenDocumentOdp(fullPath, outDoc);
    } else if (ext == L".pptx" || ext == L".ppsx" || ext == L".pptm" || ext == L".ppsm" || ext == L".potx" || ext == L".potm") {
        ok = Formats::ParsePowerPointPptx(fullPath, ext, outDoc);
    } else {
        outMatched = false;
        return false;
    }
    return ok || ReadUnopenedOfficePackage(fullPath, ext, outDoc);
}

constexpr LoaderDispatch::DocEntry kTextCalGisDocTable[] = {
    { L".pst",      Formats::ParseOutlookPstOst },
    { L".ost",      Formats::ParseOutlookPstOst },
    { L".msg",      Formats::ParseOutlookMsgDoc },
    { L".mht",      Formats::ParseMimeHtmlMht },
    { L".mhtml",    Formats::ParseMimeHtmlMht },
    { L".plist",    Formats::ParseApplePlist },
    { L".vmt",      Formats::ParseValveMaterialVmt },
    { L".ics",      Formats::ParseICalendar },
    { L".ical",     Formats::ParseICalendar },
    { L".vcf",      Formats::ParseVCard },
    { L".vcard",    Formats::ParseVCard },
    { L".srt",      Formats::ParseSubRipSrt },
    { L".vtt",      Formats::ParseWebVtt },
    { L".ass",      Formats::ParseSubStationAss },
    { L".ssa",      Formats::ParseSubStationAss },
    { L".gpx",      Formats::ParseGpxTrack },
    { L".kml",      Formats::ParseKmlGeography },
    { L".kmz",      Formats::ParseKmzArchiveDoc },
    { L".geojson",  Formats::ParseGeoJsonDoc },
    { L".osm",      Formats::ParseOpenStreetMapDoc },
    { L".tcx",      Formats::ParseGarminTcxDoc },
    { L".bib",      Formats::ParseBibTexDoc },
    { L".ris",      Formats::ParseRisCitationDoc },
    { L".nmea",     Formats::ParseNmeaGpsLogDoc },
    { L".igc",      Formats::ParseIgcFlightLogDoc },
    { L".mbtiles",  Formats::ParseMbTilesMapDoc },
    { L".gpkg",     Formats::ParseGeoPackageGpkg },
    { L".shp",      Formats::ParseEsriShapefileDoc },
    { L".shx",      Formats::ParseEsriShapefileDoc },
};

} // namespace

// Extensions the tables of the reader units do not name; the tables themselves are asked for the rest
bool IsSpreadsheetOrDocExtension(const std::wstring& extLower) {
    return extLower == L".csv" || extLower == L".tsv" || extLower == L".psv" || extLower == L".xlsx" || extLower == L".xlsm" || extLower == L".xltx" ||
           extLower == L".xltm" || extLower == L".xlam" || extLower == L".xlt" || extLower == L".ots" ||
           extLower == L".xlsb" || extLower == L".xls" || extLower == L".ods" || extLower == L".docx" || extLower == L".docm" || extLower == L".dotx" ||
           extLower == L".dotm" || extLower == L".doc" || extLower == L".dot" || extLower == L".ppt" || extLower == L".pps" || extLower == L".odt" ||
           extLower == L".ott" || extLower == L".rtf" || extLower == L".pptx" || extLower == L".ppsx" || extLower == L".pptm" || extLower == L".ppsm" ||
           extLower == L".potx" || extLower == L".potm" || extLower == L".odp" || extLower == L".otp" || extLower == L".epub" || extLower == L".idml" ||
           extLower == L".fb2" || extLower == L".sqlite" || extLower == L".sqlite3" || extLower == L".db" || extLower == L".dbf" || extLower == L".dif" ||
           extLower == L".slk" || extLower == L".sylk" || extLower == L".parquet" || extLower == L".avro" || extLower == L".bson" || extLower == L".arff" ||
           extLower == L".mtx" || extLower == L".ndjson" || extLower == L".jsonl" || extLower == L".har" || extLower == L".pcap" || extLower == L".torrent" ||
           extLower == L".edf" || extLower == L".elf" || extLower == L".o" || extLower == L".so" || extLower == L".wasm" || extLower == L".exe" ||
           extLower == L".dll" || extLower == L".sys" || extLower == L".ocx" || extLower == L".efi" || extLower == L".drv" || extLower == L".lnk" ||
           extLower == L".pf" || extLower == L".evtx" || extLower == L".dmp" || extLower == L".mdmp" || extLower == L".class" || extLower == L".dex" ||
           extLower == L".macho" || extLower == L".dylib" || extLower == L".crt" || extLower == L".cer" || extLower == L".pem" || extLower == L".der" ||
           extLower == L".csr" || extLower == L".p7b" || extLower == L".p7c" || extLower == L".p12" || extLower == L".pfx" || extLower == L".kdbx" ||
           extLower == L".pcapng" || extLower == L".uf2" || extLower == L".onnx" || extLower == L".gguf" || extLower == L".safetensors" || extLower == L".tflite" ||
           extLower == L".pt" || extLower == L".pth" || extLower == L".ckpt" || extLower == L".npy" || extLower == L".npz" || extLower == L".h5" ||
           extLower == L".hdf5" || extLower == L".mat" || extLower == L".feather" || extLower == L".arrow" || extLower == L".arrows" || extLower == L".ipc" ||
           extLower == L".orc" || extLower == L".duckdb" || extLower == L".msgpack" || extLower == L".mpk" || extLower == L".cbor" || extLower == L".ipynb" ||
           extLower == L".sav" || extLower == L".zsav" || extLower == L".dta" || extLower == L".sas7bdat" || extLower == L".rds" || extLower == L".rda" ||
           extLower == L".rdata" || extLower == L".nc" || extLower == L".cdf" || extLower == L".grib" || extLower == L".grib2" || extLower == L".grb" ||
           extLower == L".nii" || extLower == L".accdb" || extLower == L".mdb" || extLower == L".rdb" || extLower == L".sst" || extLower == L".ldb" ||
           extLower == L".pmtiles" || extLower == L".pb" || extLower == L".pbf" || extLower == L".tfstate" || extLower == L".sarif" || extLower == L".spdx" ||
           extLower == L".cdx" || extLower == L".gpg" || extLower == L".pgp" || extLower == L".sig" || extLower == L".jks" || extLower == L".cat" ||
           extLower == L".hiv" || extLower == L".etl" || extLower == L".pol" ||
           LoaderDispatch::HasDocExt(kTextCalGisDocTable, extLower) ||
           IsAudioOrPublishingDocExtension(extLower) || IsCatalogOrRpgDocExtension(extLower);
}

static bool InspectOfficeFileRaw(const std::wstring& fullPath, ParsedOfficeDocument& outDoc, uint64_t& bytesNotRead) {
    bytesNotRead = 0;
    outDoc = ParsedOfficeDocument{};
    outDoc.filePath = fullPath;
    std::wstring ext = PathUtils::GetExtension(fullPath);
    if (ext == L".gz" && fullPath.size() >= 7) {
        if (PathUtils::ToLower(fullPath.substr(fullPath.size() - 7)) == L".nii.gz") {
            ext = L".nii.gz";
        }
    }

    bool matchedDirect = false;
    bool okDirect = DispatchOfficeZipContainers(fullPath, ext, outDoc, matchedDirect);
    if (matchedDirect) return okDirect;
    okDirect = DispatchDocDirectColumnarFile(fullPath, ext, outDoc, matchedDirect);
    if (matchedDirect) return okDirect;

    if (AiModels::IsSupportedAiModelExt(ext)) {
        return AiModels::ParseAiModelFileToDocument(fullPath, ext, outDoc);
    }

    std::vector<uint8_t> raw;
    if (!PathUtils::ReadFileBytes(fullPath, kDocReadLimit, raw) || raw.empty()) {
        return false;
    }
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(fullPath.c_str(), GetFileExInfoStandard, &fad)) {
        const uint64_t fileSize = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        outDoc.sourceFileSize = std::max<uint64_t>(fileSize, raw.size());
        if (raw.size() >= kDocReadLimit && fileSize > raw.size()) {
            bytesNotRead = fileSize - raw.size();
            outDoc.sourceTail = ReadFileTail(fullPath, fileSize, 256 * 1024);
        }
    }
    if (bytesNotRead > 0 && StartsAsOle2(raw) && outDoc.sourceFileSize <= 256ull * 1024 * 1024) {
        std::vector<uint8_t> whole;
        if (PathUtils::ReadFileBytes(fullPath, static_cast<size_t>(outDoc.sourceFileSize), whole) && whole.size() == outDoc.sourceFileSize) {
            raw.swap(whole);
            bytesNotRead = 0;
            outDoc.sourceTail.clear();
        }
    }

    bool matchedCore = false;
    bool okCore = LoaderDispatch::DispatchDoc(kTextCalGisDocTable, raw, ext, outDoc, matchedCore);
    if (matchedCore) return okCore;

    if (DispatchDocAudioAndPublishing(raw, ext, outDoc))  return true;
    if (DispatchDocSecurityAndSys(raw, ext, outDoc))      return true;
    if (DispatchDocSciAiAndData(raw, ext, outDoc))        return true;
    if (raw.size() >= 100 && Formats::GeoSciDetail::RdU32BE(raw.data()) == 9994u) {
        return Formats::ParseEsriShapefileDoc(raw, ext, outDoc);
    }
    // Office files often carry the extension of another format of their family: an .xlsx saved as .xls, a
    // Word document saved as .rtf, a table exported as .csv that is a workbook. The content decides.
    const bool legacyOfficeExt = (ext == L".xls" || ext == L".xlt" || ext == L".doc" || ext == L".dot" || ext == L".ppt" || ext == L".pps");
    if (StartsAsZip(raw) && (legacyOfficeExt || ext == L".csv")) {
        if (ext == L".doc" || ext == L".dot") return Formats::ParseWordDocx(fullPath, outDoc);
        if (ext == L".ppt" || ext == L".pps") return Formats::ParsePowerPointPptx(fullPath, L".pptx", outDoc);
        return Formats::ParseExcelXlsx(fullPath, outDoc);
    }
    if (StartsAsOle2(raw)) {
        if (ext == L".rtf") return Formats::ParseWordLegacyDoc(raw, L".doc", outDoc);
        if (ext == L".csv") return Formats::ParseExcelLegacyXls(raw, outDoc);
        if (ext == L".pot") return Formats::ParsePowerPointLegacyPpt(raw, L".ppt", outDoc);   // (also a gettext template)
    }

    if (TryParseCatalogOrRpgDoc(raw, ext, fullPath, outDoc)) return true;

    if (ext == L".fb2") {
        return ParseFb2Document(raw, outDoc);
    }
    if (ext == L".sqlite" || ext == L".sqlite3" || ext == L".db" ||
        (ext != L".mbtiles" && raw.size() >= 16 && std::memcmp(raw.data(), "SQLite format 3\0", 16) == 0)) {
        return ParseSqliteDatabase(raw, outDoc);
    }
    if (ext == L".dbf") {
        return ParseDbfDatabase(raw, outDoc);
    }
    if (ext == L".dif") {
        return ParseDifSpreadsheet(raw, outDoc);
    }
    if (ext == L".slk" || ext == L".sylk") {
        return ParseSylkSpreadsheet(raw, outDoc);
    }
    if (ext == L".rtf" || (raw.size() >= 5 && std::memcmp(raw.data(), "{\\rtf", 5) == 0)) {
        return ParseRtfDocument(raw, outDoc);
    }
    if (ext == L".tsv") {
        return Formats::ParseTsvDoc(raw, outDoc);
    }
    if (ext == L".csv" || ext == L".psv") {
        return Formats::ParseCsvDoc(raw, outDoc);
    }
    if (ext == L".xls" || ext == L".xlt") {
        if (Formats::ParseExcelLegacyXls(raw, outDoc)) return true;
        // A table exported as tab-separated text under the name .xls, which Excel opens: so does this reader
        const size_t probe = std::min<size_t>(raw.size(), 4096);
        if (std::find(raw.begin(), raw.begin() + probe, uint8_t{0}) == raw.begin() + probe &&
            std::find(raw.begin(), raw.begin() + probe, uint8_t{'\t'}) != raw.begin() + probe && raw[0] != '<') {
            outDoc = ParsedOfficeDocument{};
            outDoc.filePath = fullPath;
            return Formats::ParseTsvDoc(raw, outDoc);
        }
        return false;
    }
    if (ext == L".doc" || ext == L".dot") {
        return Formats::ParseWordLegacyDoc(raw, ext, outDoc);
    }
    if (ext == L".ppt" || ext == L".pps") {
        return Formats::ParsePowerPointLegacyPpt(raw, ext, outDoc);
    }

    return false;
}

} // namespace DocReaders

} // namespace Explorer2
