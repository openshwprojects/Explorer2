#pragma once
// NtfsFilesystemImg.h — NTFS $MFT Inspector & Resident / Non-Resident File Extractor (.ntfs, .img).
// Walks $MFT Record 0's own 0x80 $DATA runlist so fragmented MFTs and records beyond 2,048 are resolved.
// Reads compressed files (LZNT1, in units of 16 clusters), files Windows packed with "compact /exe" (XPRESS or LZX in
// a WofCompressedData stream) and files whose attributes continue in further records; encrypted files are refused.

#include "../common/VirtualDiskCommon.h"
#include "WindowsWim.h" // XPRESS / LZX chunks

namespace Explorer2::Formats {

namespace DetailDiskAndGameArc {

inline void DecodeNtfsDataRuns(
    const uint8_t* runPtr,
    size_t runMaxBytes,
    uint64_t partBase,
    uint32_t clusterBytes,
    std::vector<std::pair<uint64_t, uint64_t>>& outRuns)
{
    outRuns.clear();
    int64_t curLcn = 0;
    size_t rp = 0;
    while (rp < runMaxBytes && runPtr[rp] != 0u && outRuns.size() < 32768u) {
        const uint8_t hdr  = runPtr[rp++];
        const uint8_t lenB = hdr & 0x0Fu;
        const uint8_t offB = (hdr >> 4u) & 0x0Fu;
        if (lenB == 0u || lenB > 8u || offB > 8u || static_cast<size_t>(lenB) + offB > runMaxBytes - rp) break;

        uint64_t rLen = 0;
        for (uint8_t b = 0; b < lenB; ++b) {
            rLen |= static_cast<uint64_t>(runPtr[rp++]) << (b * 8u);
        }
        int64_t rDelta = 0;
        for (uint8_t b = 0; b < offB; ++b) {
            rDelta |= static_cast<int64_t>(static_cast<uint64_t>(runPtr[rp++]) << (b * 8u));
        }
        if (offB > 0u && (runPtr[rp - 1u] & 0x80u) != 0u) {
            for (uint8_t b = offB; b < 8u; ++b) {
                rDelta |= static_cast<int64_t>(0xFFULL << (b * 8u));
            }
        }
        if (rLen == 0u || rLen > (1ULL << 40)) break;

        if (offB == 0u) { // Sparse run
            outRuns.push_back({ UINT64_MAX, rLen * clusterBytes });
        } else {
            curLcn += rDelta;
            if (curLcn < 0 || curLcn > (1LL << 48)) break;
            outRuns.push_back({ partBase + static_cast<uint64_t>(curLcn) * clusterBytes, rLen * clusterBytes });
        }
    }
}

inline bool ReadNtfsRunlistSlice(
    const VirtualDiskReader& reader,
    const std::vector<std::pair<uint64_t, uint64_t>>& runs,
    uint64_t logicalOff,
    uint8_t* dst,
    size_t len)
{
    if (len == 0) return true;
    uint64_t curLog = 0;
    size_t done = 0;
    for (const auto& r : runs) {
        if (done >= len) break;
        const uint64_t reqOff = logicalOff + done;
        if (reqOff >= curLog && reqOff < curLog + r.second) {
            const uint64_t rel = reqOff - curLog;
            const size_t take = static_cast<size_t>(std::min<uint64_t>(len - done, r.second - rel));
            if (r.first == UINT64_MAX) {
                std::memset(dst + done, 0, take);
            } else {
                const uint64_t diskOff = r.first + rel;
                if (diskOff > reader.virtualSize || take > reader.virtualSize - diskOff) return false;
                if (!reader.readBytes(diskOff, dst + done, take)) return false;
            }
            done += take;
        }
        curLog += r.second;
    }
    return done == len;
}

// LZNT1: chunks of up to 4 KB, each behind a 16-bit header (bit 15: packed, bits 0-11: size - 1). A match's split
// between distance and length moves with the position in the chunk. dst holds zeros on entry; a chunk that ends early
// leaves the rest of its 4 KB as it is.
inline bool DecodeLznt1(const uint8_t* src, size_t n, uint8_t* dst, size_t cap) {
    size_t sp = 0;
    for (size_t base = 0; base < cap && sp + 2u <= n; base += 4096u) {
        const uint32_t hdr = RdU16LE(src + sp);
        if (hdr == 0u) break;
        sp += 2u;
        const size_t packed = (hdr & 0x0FFFu) + 1u;
        if (packed > n - sp) return false;
        const uint8_t* p = src + sp;
        const uint8_t* const end = p + packed;
        sp += packed;
        uint8_t* const out = dst + base;
        const size_t room = std::min<size_t>(4096u, cap - base);
        if ((hdr & 0x8000u) == 0u) {
            std::memcpy(out, p, std::min(packed, room));
            continue;
        }
        size_t o = 0;
        while (p < end && o < room) {
            uint32_t flags = *p++;
            for (int bit = 0; bit < 8 && p < end && o < room; ++bit, flags >>= 1) {
                if ((flags & 1u) == 0u) { out[o++] = *p++; continue; }
                if (end - p < 2 || o == 0u) return false;
                const uint32_t tok = RdU16LE(p);
                p += 2;
                unsigned lenBits = 12u;
                for (size_t k = o - 1u; k >= 0x10u; k >>= 1) --lenBits;
                const size_t dist = (tok >> lenBits) + 1u;
                const size_t len = (tok & ((1u << lenBits) - 1u)) + 3u;
                if (dist > o) return false;
                for (size_t k = 0; k < len && o < room; ++k, ++o) out[o] = out[o - dist];
            }
        }
    }
    return true;
}

// One data stream of a file. Its extents can be spread over several records, each part naming its first cluster.
struct NtfsStream {
    using Runs = std::vector<std::pair<uint64_t, uint64_t>>;
    bool present = false, resident = false, compressed = false, encrypted = false;
    uint64_t size = 0, initialized = 0, packedSize = 0;
    uint32_t unitClusters = 0;
    std::vector<uint8_t> residentData;
    std::vector<std::pair<uint64_t, Runs>> parts;

    // The $DATA attribute at a (attrLen bytes long, checked by the caller) becomes part of this stream
    void Take(const uint8_t* a, uint32_t attrLen, uint64_t partBase, uint32_t clusterBytes) {
        const uint16_t attrFlags = RdU16LE(a + 12);
        if (a[8] == 0u) {
            if (attrLen < 24u) return;
            const uint32_t valLen = RdU32LE(a + 16);
            const uint16_t valOff = RdU16LE(a + 20);
            if (valOff > attrLen || valLen > attrLen - valOff) return;
            present = resident = true;
            size = initialized = packedSize = valLen;
            encrypted = (attrFlags & 0x4000u) != 0u;
            residentData.assign(a + valOff, a + valOff + valLen);
            return;
        }
        if (attrLen < 64u) return;
        const uint64_t firstVcn = RdU64LE(a + 16);
        if (firstVcn == 0u) {
            present = true;
            const uint32_t unitShift = RdU16LE(a + 34);
            size = RdU64LE(a + 48);
            initialized = RdU64LE(a + 56);
            encrypted = (attrFlags & 0x4000u) != 0u;
            compressed = (attrFlags & 0x00FFu) != 0u && unitShift > 0u && unitShift <= 8u;
            unitClusters = compressed ? (1u << unitShift) : 0u;
            packedSize = (compressed && attrLen >= 72u) ? RdU64LE(a + 64) : size;
        }
        const uint16_t runOff = RdU16LE(a + 32);
        if (runOff >= attrLen) return;
        for (const auto& part : parts) if (part.first == firstVcn) return;
        Runs runs;
        DecodeNtfsDataRuns(a + runOff, attrLen - runOff, partBase, clusterBytes, runs);
        parts.emplace_back(firstVcn, std::move(runs));
    }

    // All extents in file order; false when a part is missing
    bool JoinRuns(uint32_t clusterBytes, Runs& runs) const {
        std::vector<const std::pair<uint64_t, Runs>*> order;
        for (const auto& part : parts) order.push_back(&part);
        std::sort(order.begin(), order.end(), [](auto* x, auto* y) { return x->first < y->first; });
        runs.clear();
        uint64_t clusters = 0;
        for (const auto* part : order) {
            if (part->first != clusters) return false;
            for (const auto& r : part->second) {
                runs.push_back(r);
                clusters += r.second / clusterBytes;
            }
        }
        return true;
    }

    bool Read(const VirtualDiskReader& reader, uint32_t clusterBytes, uint64_t maxBytes, std::vector<uint8_t>& out) const {
        out.clear();
        if (!present || encrypted || size > maxBytes) return false;
        if (resident) { out = residentData; return true; }
        Runs runs;
        if (!JoinRuns(clusterBytes, runs)) return false;
        out.assign(static_cast<size_t>(size), 0u);
        const uint64_t valid = std::min(size, initialized); // what lies behind was never written and reads as zeros
        if (valid == 0u) return true;
        const bool ok = compressed ? ReadUnits(reader, runs, static_cast<uint64_t>(unitClusters) * clusterBytes, valid, out)
                                   : ReadNtfsRunlistSlice(reader, runs, 0, out.data(), static_cast<size_t>(valid));
        if (!ok) { out.clear(); return false; }
        std::fill(out.begin() + static_cast<std::ptrdiff_t>(valid), out.end(), static_cast<uint8_t>(0u));
        return true;
    }

private:
    // A compression unit is stored as it is (all its clusters are there), packed (some clusters, then a hole) or all
    // zeros (only a hole)
    static bool ReadUnits(const VirtualDiskReader& reader, const Runs& runs, uint64_t unit, uint64_t valid, std::vector<uint8_t>& out) {
        if (unit == 0u || unit > 16u * 1024u * 1024u) return false;
        std::vector<uint8_t> raw;
        size_t ri = 0;
        uint64_t used = 0; // of runs[ri]
        for (uint64_t off = 0; off < valid; off += unit) {
            raw.clear();
            bool hole = false;
            for (uint64_t want = unit; want > 0u && ri < runs.size();) {
                const uint64_t take = std::min(want, runs[ri].second - used);
                if (runs[ri].first == UINT64_MAX) {
                    hole = true;
                } else {
                    if (hole) return false;
                    const uint64_t at = runs[ri].first + used;
                    if (at > reader.virtualSize || take > reader.virtualSize - at) return false;
                    const size_t had = raw.size();
                    raw.resize(had + static_cast<size_t>(take));
                    if (!reader.readBytes(at, raw.data() + had, static_cast<size_t>(take))) return false;
                }
                want -= take;
                used += take;
                if (used == runs[ri].second) { ++ri; used = 0; }
            }
            uint8_t* const dst = out.data() + static_cast<size_t>(off);
            const size_t len = static_cast<size_t>(std::min<uint64_t>(unit, out.size() - off));
            if (raw.empty()) {
                if (!hole) return false;
            } else if (hole) {
                if (!DecodeLznt1(raw.data(), raw.size(), dst, len)) return false;
            } else {
                if (raw.size() < len) return false;
                std::memcpy(dst, raw.data(), len);
            }
        }
        return true;
    }
};

inline bool ApplyNtfsUsaFixups(std::vector<uint8_t>& recBuf, uint32_t recSize) noexcept {
    if (recBuf.size() < 48 || std::memcmp(recBuf.data(), "FILE", 4) != 0) return false;
    const uint16_t usaOff   = RdU16LE(recBuf.data() + 4);
    const uint16_t usaCount = RdU16LE(recBuf.data() + 6);
    if (usaCount >= 2u && static_cast<size_t>(usaOff) + static_cast<size_t>(usaCount) * 2u <= recSize) {
        for (uint16_t s = 1; s < usaCount && static_cast<size_t>(s) * 512u <= recSize; ++s) {
            recBuf[s * 512u - 2u] = recBuf[usaOff + s * 2u];
            recBuf[s * 512u - 1u] = recBuf[usaOff + s * 2u + 1u];
        }
    }
    return true;
}

inline bool InspectOrExtractNtfsOnReader(
    const VirtualDiskReader& reader,
    uint64_t partBase,
    uint64_t partBytes,
    const std::wstring& prefixDir,
    ArchiveSummaryInfo& outInfo,
    const std::wstring* extractTarget,
    std::vector<uint8_t>* outExtracted)
{
    if (partBytes < 4096 || partBase > reader.virtualSize || 512ULL > reader.virtualSize - partBase) return false;
    uint8_t bpb[512] = {};
    if (!reader.readBytes(partBase, bpb, 512) || std::memcmp(bpb + 3, "NTFS    ", 8) != 0) return false;

    const uint16_t bps = RdU16LE(bpb + 11);
    const uint8_t  spc = bpb[13];
    const uint64_t mftLcn = RdU64LE(bpb + 48);
    const int8_t   recSpec = static_cast<int8_t>(bpb[64]);
    if (bps < 512 || bps > 4096 || (bps & (bps - 1u)) != 0 || spc == 0) return false;
    // clusters above 64 KB: the byte is a negative power of two (0xF7 = -9: 512 sectors)
    if (spc > 128u && spc < 0xF0u) return false;
    const uint32_t clusterBytes = static_cast<uint32_t>(bps) * (spc <= 128u ? spc : (1u << (256u - spc)));
    if (recSpec < -16 || recSpec == 0) return false;
    const uint32_t recSize = (recSpec < 0)
        ? (1u << static_cast<uint32_t>(-recSpec))
        : (static_cast<uint32_t>(recSpec) * clusterBytes);
    if (recSize < 512 || recSize > 8192) return false;

    if (mftLcn > (reader.virtualSize - partBase) / clusterBytes) return false;
    const uint64_t mftBase = partBase + mftLcn * clusterBytes;
    if (recSize > reader.virtualSize - mftBase) return false;

    struct NtfsRec {
        uint64_t parentIdx = 5;
        std::wstring name;
        uint8_t nameSpace = 255;
        uint16_t dosDate = 0;
        uint16_t dosTime = 0;
        bool isDir = false;
        bool valid = false; // has a name
        bool inUse = false; // its own record was seen, not only one that continues it
        NtfsStream data;
        NtfsStream wof;     // the "WofCompressedData" stream
        int wofMethod = -1; // 0 XPRESS 4K, 1 LZX, 2 XPRESS 8K, 3 XPRESS 16K; -2: the data is elsewhere
    };

    // Inspect Record 0 ($MFT) to extract its own 0x80 $DATA runlist so records past 2,048 & fragmented MFTs work!
    std::vector<std::pair<uint64_t, uint64_t>> mftRuns;
    uint64_t mftByteLen = 0;
    std::vector<uint8_t> recBuf(recSize);
    if (reader.readBytes(mftBase, recBuf.data(), recSize) && ApplyNtfsUsaFixups(recBuf, recSize)) {
        const uint16_t flags0 = RdU16LE(recBuf.data() + 22);
        const uint16_t attrOff0 = RdU16LE(recBuf.data() + 20);
        if ((flags0 & 0x01u) != 0u) {
            size_t ap = attrOff0;
            while (ap + 16u <= recSize) {
                const uint32_t attrType = RdU32LE(recBuf.data() + ap);
                if (attrType == 0xFFFFFFFFu) break;
                const uint32_t attrLen = RdU32LE(recBuf.data() + ap + 4);
                if (attrLen < 16u || attrLen > recSize - ap) break;
                if (attrType == 0x80u && recBuf[ap + 8] == 1u && recBuf[ap + 9] == 0u && attrLen >= 64u) {
                    const uint64_t dataSz = RdU64LE(recBuf.data() + ap + 48);
                    const uint64_t allocSz = RdU64LE(recBuf.data() + ap + 40);
                    const uint16_t runOff = RdU16LE(recBuf.data() + ap + 32);
                    if (runOff < attrLen) {
                        DecodeNtfsDataRuns(recBuf.data() + ap + runOff, attrLen - runOff, partBase, clusterBytes, mftRuns);
                        mftByteLen = (dataSz > 0) ? dataSz : allocSz;
                        break;
                    }
                }
                ap += attrLen;
            }
        }
    }

    const bool useMftRunlist = !mftRuns.empty() && mftByteLen >= recSize;
    const uint32_t maxRecs = useMftRunlist
        ? static_cast<uint32_t>(std::min<uint64_t>(mftByteLen / recSize, 65536ULL))
        : static_cast<uint32_t>(std::min<uint64_t>((reader.virtualSize - mftBase) / recSize, 16384ULL));

    std::unordered_map<uint64_t, NtfsRec> records;
    uint32_t consecutiveNonFile = 0;

    for (uint32_t idx = 0; idx < maxRecs; ++idx) {
        bool readOk = false;
        if (useMftRunlist) {
            readOk = ReadNtfsRunlistSlice(reader, mftRuns, static_cast<uint64_t>(idx) * recSize, recBuf.data(), recSize);
        } else {
            const uint64_t rOff = mftBase + static_cast<uint64_t>(idx) * recSize;
            readOk = (rOff <= reader.virtualSize && recSize <= reader.virtualSize - rOff) &&
                     reader.readBytes(rOff, recBuf.data(), recSize);
        }
        if (!readOk) {
            // A very fragmented $MFT continues its own extents in one of the records read so far
            NtfsStream::Runs all;
            if (useMftRunlist && records[0].data.JoinRuns(clusterBytes, all) && all.size() > mftRuns.size()) {
                mftRuns = std::move(all);
                --idx;
                continue;
            }
            break;
        }

        if (!ApplyNtfsUsaFixups(recBuf, recSize)) {
            if (!useMftRunlist && idx > 24 && (records.empty() || ++consecutiveNonFile > 256)) break;
            continue;
        }
        consecutiveNonFile = 0;

        const uint16_t flags = RdU16LE(recBuf.data() + 22);
        if ((flags & 0x01u) == 0u) continue; // Not in use

        const uint16_t attrOff = RdU16LE(recBuf.data() + 20);
        // A record that continues another one names it (48-bit number, then a sequence number, so that a reference to
        // record 0 is not zero); its attributes belong there
        const uint64_t baseRef = RdU64LE(recBuf.data() + 32);
        NtfsRec& nr = records[baseRef != 0u ? (baseRef & 0x0000FFFFFFFFFFFFULL) : idx];
        if (baseRef == 0u) {
            nr.inUse = true;
            nr.isDir = (flags & 0x02u) != 0u;
        }

        size_t ap = attrOff;
        while (ap + 16u <= recSize) {
            const uint32_t attrType = RdU32LE(recBuf.data() + ap);
            if (attrType == 0xFFFFFFFFu) break;
            const uint32_t attrLen = RdU32LE(recBuf.data() + ap + 4);
            if (attrLen < 16u || attrLen > recSize - ap) break;
            const uint8_t nonRes  = recBuf[ap + 8];
            const uint8_t nameLen = recBuf[ap + 9];

            if (attrType == 0x30u && nonRes == 0u && attrLen >= 24u) { // $FILE_NAME
                const uint32_t valLen = RdU32LE(recBuf.data() + ap + 16);
                const uint16_t valOff = RdU16LE(recBuf.data() + ap + 20);
                if (valOff <= attrLen && valLen <= attrLen - valOff && valLen >= 66u) {
                    const uint8_t* fn = recBuf.data() + ap + valOff;
                    const uint64_t pRef = RdU64LE(fn) & 0x0000FFFFFFFFFFFFULL;
                    const uint64_t modFt = RdU64LE(fn + 24);
                    const uint8_t fnChars = fn[64];
                    const uint8_t fnSpace = fn[65];
                    if (66u + static_cast<size_t>(fnChars) * 2u <= valLen && fnChars > 0u) {
                        if (nr.name.empty() || (nr.nameSpace == 2u && fnSpace != 2u)) {
                            nr.parentIdx = pRef;
                            nr.nameSpace = fnSpace;
                            FileTimeU64ToDos(modFt, nr.dosDate, nr.dosTime);
                            nr.name.resize(fnChars);
                            for (uint8_t c = 0; c < fnChars; ++c) {
                                nr.name[c] = static_cast<wchar_t>(RdU16LE(fn + 66u + c * 2u));
                            }
                            nr.valid = true;
                        }
                    }
                }
            } else if (attrType == 0x80u && nameLen == 0u) { // Unnamed $DATA
                nr.data.Take(recBuf.data() + ap, attrLen, partBase, clusterBytes);
            } else if (attrType == 0x80u && nameLen == 17u) {
                static constexpr char kWofStream[] = "WofCompressedData";
                const uint16_t nameOff = RdU16LE(recBuf.data() + ap + 10);
                bool same = static_cast<size_t>(nameOff) + 34u <= attrLen;
                for (size_t c = 0; same && c < 17u; ++c) {
                    same = RdU16LE(recBuf.data() + ap + nameOff + c * 2u) == static_cast<uint8_t>(kWofStream[c]);
                }
                if (same) nr.wof.Take(recBuf.data() + ap, attrLen, partBase, clusterBytes);
            } else if (attrType == 0xC0u && nonRes == 0u && attrLen >= 24u) { // $REPARSE_POINT
                const uint32_t valLen = RdU32LE(recBuf.data() + ap + 16);
                const uint16_t valOff = RdU16LE(recBuf.data() + ap + 20);
                if (valOff <= attrLen && valLen <= attrLen - valOff && valLen >= 16u &&
                    RdU32LE(recBuf.data() + ap + valOff) == 0x80000017u) {
                    const uint8_t* wofInfo = recBuf.data() + ap + valOff + 8u; // version, provider (2: this file)
                    const bool own = valLen >= 24u && RdU32LE(wofInfo + 4) == 2u && RdU32LE(wofInfo + 12) <= 3u;
                    nr.wofMethod = own ? static_cast<int>(RdU32LE(wofInfo + 12)) : -2;
                }
            }
            ap += attrLen;
        }
    }
    for (auto it = records.begin(); it != records.end();) {
        if (it->second.valid && it->second.inUse) ++it; else it = records.erase(it);
    }

    auto buildFullNtfsPath = [&](uint64_t idx) -> std::wstring {
        std::vector<std::wstring> parts;
        uint64_t cur = idx;
        for (int depth = 0; depth < 24 && cur != 5; ++depth) {
            auto it = records.find(cur);
            if (it == records.end() || it->second.name.empty() || it->second.name == L".") break;
            parts.push_back(it->second.name);
            if (it->second.parentIdx == cur) break;
            cur = it->second.parentIdx;
        }
        std::wstring out = prefixDir;
        for (auto it = parts.rbegin(); it != parts.rend(); ++it) {
            out = out.empty() ? *it : (out + L"/" + *it);
        }
        return ArchivePath::Normalize(out);
    };

    bool hasUserFiles = false;
    for (const auto& kv : records) {
        if (kv.first >= 24 && !kv.second.name.empty() && kv.second.name[0] != L'$') {
            hasUserFiles = true;
            break;
        }
    }

    std::vector<uint64_t> sortedIds;
    sortedIds.reserve(records.size());
    for (const auto& kv : records) sortedIds.push_back(kv.first);
    std::sort(sortedIds.begin(), sortedIds.end());

    for (uint64_t id : sortedIds) {
        if (id == 5) continue;
        const auto& rec = records[id];
        if (hasUserFiles && (!rec.name.empty() && rec.name[0] == L'$')) continue;
        std::wstring fullRel = buildFullNtfsPath(id);
        if (fullRel.empty()) continue;

        if (extractTarget && outExtracted) {
            if (!rec.isDir && PathEqualsCI(fullRel, *extractTarget)) {
                constexpr uint64_t kMaxBytes = 128ull * 1024 * 1024;
                if (rec.wofMethod == -1) return rec.data.Read(reader, clusterBytes, kMaxBytes, *outExtracted);
                // Packed by Windows: the plain stream is one hole, the contents are chunks in the other one
                std::vector<uint8_t> packed;
                outExtracted->clear();
                if (rec.wofMethod < 0 || rec.data.encrypted || rec.data.size > kMaxBytes ||
                    !rec.wof.Read(reader, clusterBytes, kMaxBytes, packed)) return false;
                static constexpr uint32_t kChunk[4] = { 4096u, 32768u, 8192u, 16384u };
                WimResEntry res;
                res.compSize = packed.size();
                res.origSize = rec.data.size;
                res.flags = 0x04u;
                return DecompressWimResource(packed.data(), packed.size(), rec.wofMethod == 1 ? 0x00040000u : 0x00020000u,
                                             kChunk[rec.wofMethod], res, *outExtracted, static_cast<size_t>(kMaxBytes));
            }
        } else {
            ArchiveItemEntry item;
            item.pathInArchive    = fullRel;
            item.name             = ArchivePath::BaseName(fullRel);
            item.isDirectory      = rec.isDir;
            item.uncompressedSize = rec.isDir ? 0 : rec.data.size;
            item.compressedSize   = rec.isDir ? 0 : (rec.wofMethod >= 0 ? rec.wof.size : rec.data.packedSize);
            item.dosDate          = rec.dosDate;
            item.dosTime          = rec.dosTime;
            item.compressionMethod = rec.data.encrypted ? 99 : 1;
            outInfo.entries.push_back(std::move(item));
        }
    }
    return extractTarget ? false : !outInfo.entries.empty();
}

} // namespace DetailDiskAndGameArc

inline bool InspectNtfsFilesystemImg(const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    if (!data || size < 4096 || std::memcmp(data + 3, "NTFS    ", 8) != 0) return false;
    if (DetailDiskAndGameArc::IsKnownVirtualDiskContainerMagic(data, size)) return false;
    DetailDiskAndGameArc::VirtualDiskReader raw = DetailDiskAndGameArc::MakeRawMemoryDiskReader(data, size, L"NTFS Filesystem Image (.ntfs)", false);
    outInfo = {};
    outInfo.formatName = L"NTFS Filesystem Image (.ntfs)";
    if (!DetailDiskAndGameArc::InspectOrExtractNtfsOnReader(raw, 0, size, L"", outInfo, nullptr, nullptr)) {
        outInfo = {};
        return false;
    }
    outInfo.valid = !outInfo.entries.empty();
    return outInfo.valid;
}

inline bool ExtractNtfsFilesystemImgEntry(
    const uint8_t* data,
    size_t size,
    const std::wstring& normTarget,
    std::vector<uint8_t>& outBytes)
{
    outBytes.clear();
    if (!data || size < 4096 || normTarget.empty() || std::memcmp(data + 3, "NTFS    ", 8) != 0) return false;
    if (DetailDiskAndGameArc::IsKnownVirtualDiskContainerMagic(data, size)) return false;
    DetailDiskAndGameArc::VirtualDiskReader raw = DetailDiskAndGameArc::MakeRawMemoryDiskReader(data, size, L"NTFS Filesystem Image (.ntfs)", false);
    ArchiveSummaryInfo dummy;
    return DetailDiskAndGameArc::InspectOrExtractNtfsOnReader(raw, 0, size, L"", dummy, &normTarget, &outBytes);
}

} // namespace Explorer2::Formats
