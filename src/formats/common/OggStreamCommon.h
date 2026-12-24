#pragma once
// OggStreamCommon.h — Ogg pages, Vorbis comments and the stream summary shared by Ogg Vorbis, Opus and Speex
// Part of DocFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailMediaAndScoreDoc {

struct OggStreamWalk {
    size_t pageCount = 0;
    size_t packetCount = 0;
    uint32_t serial = 0;
    int64_t maxGranule = 0;
    std::vector<std::vector<uint8_t>> headerPackets;
    std::set<uint32_t> streamSerials;
};

inline bool WalkOggBitstream(const std::vector<uint8_t>& raw, const std::vector<uint8_t>& sourceTail, OggStreamWalk& res) {
    res = OggStreamWalk{};
    if (raw.size() < 27 || std::memcmp(raw.data(), "OggS", 4) != 0 || raw[4] != 0) return false;

    size_t pos = 0;
    size_t& pageCount = res.pageCount;
    size_t& packetCount = res.packetCount;
    uint32_t& serial = res.serial;
    serial = DetailBinarySysDoc::RdU32LE(raw.data() + 14);
    int64_t& maxGranule = res.maxGranule;

    std::vector<uint8_t> curPkt;
    auto& headerPackets = res.headerPackets;
    auto& streamSerials = res.streamSerials;
    while (pos + 27 <= raw.size()) {
        if (std::memcmp(raw.data() + pos, "OggS", 4) != 0 || raw[pos + 4] != 0) {
            size_t nextSync = pos + 1;
            bool resynced = false;
            while (nextSync + 27 <= raw.size() && nextSync < pos + 65536) {
                if (std::memcmp(raw.data() + nextSync, "OggS", 4) == 0 && raw[nextSync + 4] == 0) {
                    pos = nextSync;
                    resynced = true;
                    break;
                }
                ++nextSync;
            }
            if (!resynced) break;
        }
        // Only the first logical stream is read (pages of multiplexed streams, e.g. video, are skipped)
        const bool ours = DetailBinarySysDoc::RdU32LE(raw.data() + pos + 14) == serial;
        if ((raw[pos + 5] & 0x02u) != 0) streamSerials.insert(DetailBinarySysDoc::RdU32LE(raw.data() + pos + 14));
        uint64_t gpU = DetailBinarySysDoc::RdU64LE(raw.data() + pos + 6);
        if (ours && gpU != 0xFFFFFFFFFFFFFFFFULL) {
            int64_t gp = static_cast<int64_t>(gpU);
            if (gp > maxGranule) maxGranule = gp;
        }
        uint8_t numSegs = raw[pos + 26];
        if (pos + 27 + numSegs > raw.size()) break;
        const uint8_t* segTab = raw.data() + pos + 27;
        size_t dataPos = pos + 27 + numSegs;

        ++pageCount;
        for (uint8_t s = 0; s < numSegs; ++s) {
            uint8_t segLen = segTab[s];
            if (dataPos + segLen > raw.size()) { dataPos = raw.size(); break; }
            if (ours && headerPackets.size() < 3 && curPkt.size() < 262144) {
                curPkt.insert(curPkt.end(), raw.data() + dataPos, raw.data() + dataPos + segLen);
            }
            dataPos += segLen;
            if (segLen < 255 && ours) {
                ++packetCount;
                if (headerPackets.size() < 3) {
                    headerPackets.push_back(std::move(curPkt));
                    curPkt.clear();
                }
            }
        }
        pos = dataPos;
    }
    if (!curPkt.empty() && headerPackets.size() < 3) {
        ++packetCount;
        headerPackets.push_back(std::move(curPkt));
    }
    if (pageCount == 0 || headerPackets.empty()) return false;
    // The stream's last page carries its final granule position; for a file read only in part it is in the tail
    if (!sourceTail.empty()) {
        const auto& t = sourceTail;
        for (size_t p = 0; p + 27 <= t.size(); ++p) {
            if (t[p] != 'O' || std::memcmp(t.data() + p, "OggS", 4) != 0 || t[p + 4] != 0) continue;
            if (DetailBinarySysDoc::RdU32LE(t.data() + p + 14) != serial) continue;
            const uint64_t g = DetailBinarySysDoc::RdU64LE(t.data() + p + 6);
            if (g != 0xFFFFFFFFFFFFFFFFULL && static_cast<int64_t>(g) > maxGranule) maxGranule = static_cast<int64_t>(g);
        }
    }
    return true;
}

inline void ParseOggVorbisComments(
    const std::vector<uint8_t>& cpkt,
    size_t cOff,
    std::wstring& vendor,
    std::vector<std::pair<std::wstring, std::wstring>>& comments)
{
        if (cOff != SIZE_MAX && cOff + 4 <= cpkt.size()) {
            uint32_t vLen = DetailBinarySysDoc::RdU32LE(cpkt.data() + cOff);
            cOff += 4;
            if (vLen <= cpkt.size() - cOff) {
                vendor = PathUtils::Trim(PathUtils::Utf8ToWide(std::string_view(reinterpret_cast<const char*>(cpkt.data() + cOff), vLen)));
                cOff += vLen;
                if (cOff + 4 <= cpkt.size()) {
                    uint32_t numComments = DetailBinarySysDoc::RdU32LE(cpkt.data() + cOff);
                    cOff += 4;
                    for (uint32_t i = 0; i < numComments && i < 512 && cOff + 4 <= cpkt.size(); ++i) {
                        uint32_t clen = DetailBinarySysDoc::RdU32LE(cpkt.data() + cOff);
                        cOff += 4;
                        if (clen > cpkt.size() - cOff) break;
                        std::string_view sv(reinterpret_cast<const char*>(cpkt.data() + cOff), clen);
                        cOff += clen;
                        size_t eq = sv.find('=');
                        if (eq != std::string_view::npos) {
                            comments.push_back({
                                PathUtils::ToUpper(PathUtils::Utf8ToWide(sv.substr(0, eq))),
                                PathUtils::Utf8ToWide(sv.substr(eq + 1))
                            });
                        } else {
                            comments.push_back({ L"COMMENT", PathUtils::Utf8ToWide(sv) });
                        }
                    }
                }
            }
        }
}

inline bool FinalizeOggStreamDoc(
    const OggStreamWalk& walk,
    const std::wstring& formatTitle,
    const std::wstring& codec,
    uint32_t channels,
    uint32_t sampleRate,
    uint32_t granuleRate,
    uint16_t preSkip,
    int32_t nominalBitrate,
    const std::wstring& extraCodecInfo,
    const std::wstring& vendor,
    const std::vector<std::pair<std::wstring, std::wstring>>& comments,
    ParsedOfficeDocument& out)
{
    const uint32_t serial = walk.serial;
    const size_t pageCount = walk.pageCount;
    const size_t packetCount = walk.packetCount;
    const auto& streamSerials = walk.streamSerials;
    const int64_t maxGranule = walk.maxGranule;
    double durationSec = 0.0;
    if (granuleRate > 0 && maxGranule > preSkip) {
        durationSec = static_cast<double>(maxGranule - preSkip) / static_cast<double>(granuleRate);
    }

    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = formatTitle;
    SpreadsheetSheet info;
    info.name = L"Ogg_Stream";
    info.rows.push_back({ L"Property", L"Value" });
    info.rows.push_back({ L"Codec", codec });
    info.rows.push_back({ L"Bitstream Serial", DetailBinarySysDoc::Hex32(serial) });
    info.rows.push_back({ L"Ogg Pages / Packets", std::to_wstring(pageCount) + L" / " + std::to_wstring(packetCount) });
    if (streamSerials.size() > 1) info.rows.push_back({ L"Logical Streams", std::to_wstring(streamSerials.size()) + L" (the first is described)" });
    if (channels > 0) info.rows.push_back({ L"Channels", std::to_wstring(channels) });
    if (sampleRate > 0) info.rows.push_back({ L"Sample Rate", std::to_wstring(sampleRate) + L" Hz" });
    if (nominalBitrate > 0) info.rows.push_back({ L"Nominal Bitrate", std::to_wstring(nominalBitrate / 1000) + L" kbps" });
    info.rows.push_back({ L"Max Granule Position", std::to_wstring(maxGranule) });
    info.rows.push_back({ L"Duration", FormatDurationSec(durationSec) });
    if (!extraCodecInfo.empty()) info.rows.push_back({ L"Codec Parameters", extraCodecInfo });
    if (!vendor.empty()) info.rows.push_back({ L"Encoder Vendor", vendor });
    for (const auto& kv : comments) {
        info.rows.push_back({ L"Tag: " + kv.first, kv.second });
    }
    FinalizeSheetCols(info);
    out.sheets.push_back(std::move(info));

    if (!comments.empty()) {
        SpreadsheetSheet csh;
        csh.name = L"Vorbis_Comments";
        csh.rows.push_back({ L"Key", L"Value" });
        for (const auto& kv : comments) csh.rows.push_back({ kv.first, kv.second });
        FinalizeSheetCols(csh);
        out.sheets.push_back(std::move(csh));
    }

    out.valid = true;
    return true;
}

} // namespace DetailMediaAndScoreDoc
} // namespace Formats
