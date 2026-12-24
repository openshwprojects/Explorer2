#pragma once
// DsdStreamDsf.h — Sony DSD Stream File (.dsf): the "DSD ", "fmt " and "data" chunks of a 1-bit audio
// recording (DSD64 to DSD1024), its running time, and the ID3v2 tag the header points to.
// Included after Mp3Audio.h, whose ID3v2 reader it uses.

namespace Formats {
namespace DetailDsf {

inline const wchar_t* ChannelTypeName(uint32_t type) {
    switch (type) {
        case 1: return L"Mono";
        case 2: return L"Stereo";
        case 3: return L"3 channels (L, R, C)";
        case 4: return L"Quad";
        case 5: return L"4 channels (L, R, C, LFE)";
        case 6: return L"5 channels";
        case 7: return L"5.1 channels";
        default: return L"Unknown layout";
    }
}

} // namespace DetailDsf

inline bool ParseDsdStreamDsfDoc(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    using ::Explorer2::ByteIO::RdU32LE;
    using ::Explorer2::ByteIO::RdU64LE;
    if (raw.size() < 92 || std::memcmp(raw.data(), "DSD ", 4) != 0) return false;
    const uint8_t* d = raw.data();
    const uint64_t dsdChunkSize = RdU64LE(d + 4);
    const uint64_t statedFileSize = RdU64LE(d + 12);
    const uint64_t metadataOff = RdU64LE(d + 20);
    if (dsdChunkSize != 28 || std::memcmp(d + 28, "fmt ", 4) != 0) return false;

    const uint64_t fmtChunkSize = RdU64LE(d + 32);
    if (fmtChunkSize < 52 || fmtChunkSize > 4096 || 28 + fmtChunkSize + 12 > raw.size()) return false;
    const uint32_t formatVersion = RdU32LE(d + 40);
    const uint32_t formatId      = RdU32LE(d + 44);
    const uint32_t channelType   = RdU32LE(d + 48);
    const uint32_t channels      = RdU32LE(d + 52);
    const uint32_t sampleRate    = RdU32LE(d + 56);
    const uint32_t bitsPerSample = RdU32LE(d + 60);
    const uint64_t sampleCount   = RdU64LE(d + 64);
    const uint32_t blockSize     = RdU32LE(d + 72);
    if (formatVersion != 1 || channels == 0 || channels > 8 || sampleRate == 0 || (bitsPerSample != 1 && bitsPerSample != 8)) {
        return false;
    }

    const size_t dataAt = static_cast<size_t>(28 + fmtChunkSize);
    if (std::memcmp(d + dataAt, "data", 4) != 0) return false;
    const uint64_t dataChunkSize = RdU64LE(d + dataAt + 4);
    if (dataChunkSize < 12) return false;

    SourceBytes source(raw, out);
    const uint64_t fileSize = source.Size();

    // The ID3v2 tag at the offset the header gives
    std::vector<DetailMediaAndScoreDoc::Id3TagRow> id3Rows;
    uint8_t id3Major = 0;
    if (metadataOff >= dataAt + 12 && metadataOff < fileSize) {
        std::vector<uint8_t> tagBuf;
        size_t got = 0;
        const uint8_t* tag = source.ReadSome(metadataOff, fileSize - metadataOff, 4u * 1024u * 1024u, tagBuf, got);
        if (tag) id3Major = DetailMediaAndScoreDoc::ParseId3v2Tag(tag, got, id3Rows);
    }

    const double durationSec = static_cast<double>(sampleCount) / sampleRate;
    const uint32_t multiple = sampleRate / 44100u;

    SpreadsheetSheet sh;
    sh.name = L"DSF_Summary";
    sh.rows.push_back({ L"Property", L"Value" });
    sh.rows.push_back({ L"Sampling", (sampleRate % 44100u == 0 ? (L"DSD" + std::to_wstring(multiple) + L", ") : std::wstring()) +
                                     std::to_wstring(sampleRate) + L" Hz, 1 bit" });
    sh.rows.push_back({ L"Channels", std::to_wstring(channels) + L" \u2014 " + DetailDsf::ChannelTypeName(channelType) });
    sh.rows.push_back({ L"Sample Data", formatId == 0 ? L"DSD raw" : (L"Format ID " + std::to_wstring(formatId)) });
    sh.rows.push_back({ L"Bit Order", bitsPerSample == 1 ? L"Least significant bit first" : L"Most significant bit first" });
    sh.rows.push_back({ L"Samples per Channel", std::to_wstring(sampleCount) });
    sh.rows.push_back({ L"Duration", DetailMediaAndScoreDoc::FormatDurationSec(durationSec) });
    sh.rows.push_back({ L"Block Size per Channel", std::to_wstring(blockSize) + L" bytes" });
    sh.rows.push_back({ L"Audio Data", PathUtils::FormatByteSize(dataChunkSize - 12) });
    if (statedFileSize != fileSize) {
        sh.rows.push_back({ L"File Size in the Header", std::to_wstring(statedFileSize) + L" bytes (the file has " + std::to_wstring(fileSize) + L")" });
    }
    if (id3Major) sh.rows.push_back({ L"ID3v2 Tag", L"v2." + std::to_wstring(id3Major) + L" at offset " + std::to_wstring(metadataOff) });
    FinalizeSheetCols(sh);

    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = L"DSD Stream File (.dsf \u2014 " + (sampleRate % 44100u == 0 ? (L"DSD" + std::to_wstring(multiple)) : (std::to_wstring(sampleRate) + L" Hz")) + L")";
    if (!source.ReadFailed()) out.sourceReadFully = true;
    out.sheets.push_back(std::move(sh));
    if (!id3Rows.empty()) {
        SpreadsheetSheet tagSh;
        tagSh.name = L"DSF_Tags";
        tagSh.rows.push_back({ L"Frame", L"Field", L"Value" });
        for (const auto& r : id3Rows) tagSh.rows.push_back({ r.id, r.label, r.value });
        FinalizeSheetCols(tagSh);
        out.sheets.push_back(std::move(tagSh));
    }
    out.valid = true;
    return true;
}

} // namespace Formats
