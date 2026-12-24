#pragma once
// AppleIWorkPackage.h — Apple iWork packages (Pages, Numbers, Keynote): the ZIP parts, Numbers tables and the document
// Part of DocFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailStructuredDataDoc {

inline bool ListZipPackage(
    const std::vector<uint8_t>& raw,
    ParsedOfficeDocument& out,
    std::vector<ZipDeflate::ArchiveItemMeta>& entries,
    bool& outUsedFile)
{
    entries.clear();
    outUsedFile = false;
    if (!out.filePath.empty() && ZipDeflate::ListZipEntriesFromFile(out.filePath, entries)) {
        outUsedFile = true;
        out.sourceReadFully = true;
        return true;
    }
    if (raw.size() >= 4 && raw[0] == 'P' && raw[1] == 'K') {
        return ZipDeflate::ListZipEntriesFromMemory(raw.data(), raw.size(), entries);
    }
    return false;
}

inline bool ExtractZipPackageEntry(
    const std::vector<uint8_t>& raw,
    const ParsedOfficeDocument& out,
    bool usedFile,
    const ZipDeflate::ArchiveItemMeta& entry,
    std::vector<uint8_t>& outBytes)
{
    if (usedFile && !out.filePath.empty()) {
        return ZipDeflate::ExtractZipEntryFromFile(out.filePath, entry, outBytes);
    }
    return ZipDeflate::ExtractZipEntryFromMemory(raw.data(), raw.size(), entry, outBytes);
}

struct IWorkNumbersCtx {
    struct TileRowRec {
        uint32_t tileRowIndex = 0;
        uint32_t cellCount = 0;
        uint32_t storageVersion = 0;
        bool hasWideOffsets = false;
        std::vector<uint8_t> cellStorage;
        std::vector<uint8_t> cellOffsets;
    };
    struct TileObj {
        uint32_t maxColumn = 0;
        uint32_t maxRow = 0;
        uint32_t storageVersion = 0;
        std::vector<TileRowRec> rows;
    };
    struct TableModel {
        uint64_t archiveId = 0;
        std::wstring name;
        uint32_t numRows = 0;
        uint32_t numCols = 0;
        uint64_t stringTableId = 0;
        uint64_t formulaTableId = 0;
        uint64_t formatTableId = 0;
        uint64_t richTextTableId = 0;
        uint32_t tileSize = 256;
        std::vector<std::pair<uint32_t, uint64_t>> tiles; // (tileId, tileArchiveId)
        std::unordered_map<uint32_t, uint32_t> tileBaseRow;
        std::unordered_map<uint32_t, uint32_t> tileBaseCol;
    };

    std::unordered_map<uint64_t, std::unordered_map<uint64_t, std::wstring>> dataLists;
    std::unordered_map<uint64_t, std::unordered_map<uint64_t, uint64_t>> dataListRefs;
    std::unordered_map<uint64_t, std::wstring> storageTexts;
    std::unordered_map<uint64_t, uint64_t> richPayloadToStorage;
    std::unordered_map<uint64_t, TileObj> tilesById;
    std::vector<TableModel> tables;
};

inline uint64_t ReadTspReferenceId(const uint8_t* p, size_t len) {
    size_t pos = 0;
    while (pos < len) {
        uint64_t tag = 0;
        if (!ReadVarint64(p, len, pos, tag) || tag == 0) break;
        const uint32_t fn = static_cast<uint32_t>(tag >> 3);
        const uint8_t wt = static_cast<uint8_t>(tag & 0x07u);
        if (fn == 1 && wt == 0u) {
            uint64_t id = 0;
            if (ReadVarint64(p, len, pos, id)) return id;
            break;
        }
        if (wt == 0u) { uint64_t v = 0; if (!ReadVarint64(p, len, pos, v)) break; }
        else if (wt == 1u) { if (pos + 8 > len) break; pos += 8; }
        else if (wt == 2u) { uint64_t l = 0; if (!ReadVarint64(p, len, pos, l) || l > len - pos) break; pos += static_cast<size_t>(l); }
        else if (wt == 5u) { if (pos + 4 > len) break; pos += 4; }
        else break;
    }
    return 0;
}

inline std::wstring DecodeAppleBid128(const uint8_t* b16) {
    uint64_t lo = RdU64LE(b16);
    uint64_t hi = RdU64LE(b16 + 8);
    const bool neg = ((hi >> 63) & 1u) != 0;
    uint32_t comb = static_cast<uint32_t>((hi >> 49) & 0x3FFFu);
    int32_t exp = 0;
    uint64_t coeffHi = 0;
    if ((comb >> 12) == 3u) {
        if ((comb >> 10) == 0xFu) return L"NaN";
        if ((comb >> 11) == 0x7u) return neg ? L"-Inf" : L"Inf";
        exp = static_cast<int32_t>((hi >> 47) & 0x3FFFu) - 6176;
        coeffHi = (1ULL << 49) | (hi & ((1ULL << 47) - 1ULL));
    } else {
        exp = static_cast<int32_t>(comb) - 6176;
        coeffHi = hi & ((1ULL << 49) - 1ULL);
    }
    if (coeffHi == 0 && lo == 0) return L"0";
    if (coeffHi == 0 && exp >= -18 && exp <= 18) {
        double dv = static_cast<double>(lo) * std::pow(10.0, static_cast<double>(exp));
        if (neg) dv = -dv;
        wchar_t buf[64] = {};
        swprintf_s(buf, L"%.12g", dv);
        return buf;
    }
    long double ldv = (static_cast<long double>(coeffHi) * 18446744073709551616.0L + static_cast<long double>(lo)) *
                      std::pow(10.0L, static_cast<long double>(exp));
    if (neg) ldv = -ldv;
    wchar_t buf[64] = {};
    swprintf_s(buf, L"%.12g", static_cast<double>(ldv));
    return buf;
}

inline void CollectIWorkNumbersProtobuf(const std::vector<uint8_t>& decomp, IWorkNumbersCtx& ctx) {
    auto pbSkip = [](const uint8_t* buf, size_t sz, size_t& p, uint8_t wt) -> bool {
        if (wt == 0u) { uint64_t v = 0; return ReadVarint64(buf, sz, p, v); }
        if (wt == 1u) { if (p + 8u > sz) return false; p += 8u; return true; }
        if (wt == 2u) { uint64_t l = 0; if (!ReadVarint64(buf, sz, p, l) || l > sz - p) return false; p += static_cast<size_t>(l); return true; }
        if (wt == 5u) { if (p + 4u > sz) return false; p += 4u; return true; }
        return false;
    };

    size_t pos = 0;
    while (pos < decomp.size()) {
        uint64_t aiLen = 0;
        if (!ReadVarint64(decomp.data(), decomp.size(), pos, aiLen) || aiLen == 0 || aiLen > decomp.size() - pos) break;
        const uint8_t* aiBuf = decomp.data() + pos;
        const size_t aiSize = static_cast<size_t>(aiLen);
        pos += aiSize;

        uint64_t archiveId = 0;
        struct MsgDesc { uint32_t type = 0; size_t length = 0; };
        std::vector<MsgDesc> msgs;
        bool ok = true;
        size_t ap = 0;
        while (ap < aiSize) {
            uint64_t tag = 0;
            if (!ReadVarint64(aiBuf, aiSize, ap, tag) || tag == 0) { ok = false; break; }
            const uint32_t fn = static_cast<uint32_t>(tag >> 3);
            const uint8_t wt = static_cast<uint8_t>(tag & 0x07u);
            if (fn == 1 && wt == 0u) {
                if (!ReadVarint64(aiBuf, aiSize, ap, archiveId)) { ok = false; break; }
            } else if (fn == 2 && wt == 2u) {
                uint64_t miLen = 0;
                if (!ReadVarint64(aiBuf, aiSize, ap, miLen) || miLen > aiSize - ap) { ok = false; break; }
                const uint8_t* miBuf = aiBuf + ap;
                const size_t miSize = static_cast<size_t>(miLen);
                ap += miSize;
                MsgDesc md;
                size_t mp = 0;
                while (mp < miSize) {
                    uint64_t mtag = 0;
                    if (!ReadVarint64(miBuf, miSize, mp, mtag) || mtag == 0) { ok = false; break; }
                    const uint32_t mfn = static_cast<uint32_t>(mtag >> 3);
                    const uint8_t mwt = static_cast<uint8_t>(mtag & 0x07u);
                    if (mfn == 1 && mwt == 0u) {
                        uint64_t tv = 0;
                        if (!ReadVarint64(miBuf, miSize, mp, tv)) { ok = false; break; }
                        md.type = static_cast<uint32_t>(tv);
                    } else if (mfn == 3 && mwt == 0u) {
                        uint64_t lv = 0;
                        if (!ReadVarint64(miBuf, miSize, mp, lv) || lv > decomp.size()) { ok = false; break; }
                        md.length = static_cast<size_t>(lv);
                    } else if (!pbSkip(miBuf, miSize, mp, mwt)) {
                        ok = false; break;
                    }
                }
                if (!ok) break;
                msgs.push_back(md);
            } else if (!pbSkip(aiBuf, aiSize, ap, wt)) {
                ok = false; break;
            }
        }
        if (!ok) break;

        for (size_t mi = 0; mi < msgs.size(); ++mi) {
            const auto& md = msgs[mi];
            if (md.length > decomp.size() - pos) { ok = false; break; }
            const uint8_t* mPtr = decomp.data() + pos;
            const size_t mLen = md.length;
            pos += mLen;
            const uint64_t objId = (mi == 0) ? archiveId : 0;

            if (md.type >= 2000u && md.type <= 2030u && objId != 0) {
                size_t sp = 0;
                while (sp < mLen) {
                    uint64_t stag = 0;
                    if (!ReadVarint64(mPtr, mLen, sp, stag) || stag == 0) break;
                    const uint32_t sfn = static_cast<uint32_t>(stag >> 3);
                    const uint8_t swt = static_cast<uint8_t>(stag & 0x07u);
                    if (sfn == 3 && swt == 2u) {
                        uint64_t sl = 0;
                        if (!ReadVarint64(mPtr, mLen, sp, sl) || sl > mLen - sp) break;
                        ctx.storageTexts[objId] = PathUtils::Trim(PathUtils::Utf8ToWide(std::string_view(reinterpret_cast<const char*>(mPtr + sp), static_cast<size_t>(sl))));
                        sp += static_cast<size_t>(sl);
                    } else if (!pbSkip(mPtr, mLen, sp, swt)) break;
                }
            } else if ((md.type == 6003u || md.type == 6218u || md.type == 6220u) && objId != 0) {
                // RichTextPayloadArchive: field 1 = TSP::Reference storage
                size_t sp = 0;
                while (sp < mLen) {
                    uint64_t stag = 0;
                    if (!ReadVarint64(mPtr, mLen, sp, stag) || stag == 0) break;
                    const uint32_t sfn = static_cast<uint32_t>(stag >> 3);
                    const uint8_t swt = static_cast<uint8_t>(stag & 0x07u);
                    if (sfn == 1 && swt == 2u) {
                        uint64_t rl = 0;
                        if (!ReadVarint64(mPtr, mLen, sp, rl) || rl > mLen - sp) break;
                        uint64_t refId = ReadTspReferenceId(mPtr + sp, static_cast<size_t>(rl));
                        if (refId != 0) ctx.richPayloadToStorage[objId] = refId;
                        sp += static_cast<size_t>(rl);
                    } else if (!pbSkip(mPtr, mLen, sp, swt)) break;
                }
            } else if ((md.type == 6005u || md.type == 6201u) && objId != 0) {
                auto& kvMap = ctx.dataLists[objId];
                auto& refMap = ctx.dataListRefs[objId];
                size_t sp = 0;
                while (sp < mLen) {
                    uint64_t stag = 0;
                    if (!ReadVarint64(mPtr, mLen, sp, stag) || stag == 0) break;
                    const uint32_t sfn = static_cast<uint32_t>(stag >> 3);
                    const uint8_t swt = static_cast<uint8_t>(stag & 0x07u);
                    if (sfn == 3 && swt == 2u) {
                        uint64_t el = 0;
                        if (!ReadVarint64(mPtr, mLen, sp, el) || el > mLen - sp) break;
                        const uint8_t* epPtr = mPtr + sp;
                        const size_t epSz = static_cast<size_t>(el);
                        sp += epSz;
                        uint64_t key = 0, refTarget = 0;
                        std::wstring val;
                        size_t ep = 0;
                        while (ep < epSz) {
                            uint64_t etag = 0;
                            if (!ReadVarint64(epPtr, epSz, ep, etag) || etag == 0) break;
                            const uint32_t efn = static_cast<uint32_t>(etag >> 3);
                            const uint8_t ewt = static_cast<uint8_t>(etag & 0x07u);
                            if (efn == 1 && ewt == 0u) {
                                ReadVarint64(epPtr, epSz, ep, key);
                            } else if ((efn == 3 || efn == 8) && ewt == 2u) {
                                uint64_t sl = 0;
                                if (!ReadVarint64(epPtr, epSz, ep, sl) || sl > epSz - ep) break;
                                val = PathUtils::Utf8ToWide(std::string_view(reinterpret_cast<const char*>(epPtr + ep), static_cast<size_t>(sl)));
                                ep += static_cast<size_t>(sl);
                            } else if ((efn == 4 || efn == 9) && ewt == 2u) {
                                uint64_t rl = 0;
                                if (!ReadVarint64(epPtr, epSz, ep, rl) || rl > epSz - ep) break;
                                refTarget = ReadTspReferenceId(epPtr + ep, static_cast<size_t>(rl));
                                ep += static_cast<size_t>(rl);
                            } else if (efn == 6 && ewt == 1u && ep + 8u <= epSz) {
                                uint64_t bits = RdU64LE(epPtr + ep); ep += 8u;
                                double dv = 0.0; std::memcpy(&dv, &bits, 8);
                                wchar_t dbuf[64] = {}; swprintf_s(dbuf, L"%.12g", dv);
                                val = dbuf;
                            } else if (!pbSkip(epPtr, epSz, ep, ewt)) break;
                        }
                        if (key != 0 || !val.empty() || refTarget != 0) {
                            if (!val.empty()) kvMap[key] = std::move(val);
                            if (refTarget != 0) refMap[key] = refTarget;
                        }
                    } else if (!pbSkip(mPtr, mLen, sp, swt)) break;
                }
            } else if (md.type == 6002u && objId != 0) {
                // TST::TileArchive
                IWorkNumbersCtx::TileObj tile;
                size_t sp = 0;
                while (sp < mLen) {
                    uint64_t stag = 0;
                    if (!ReadVarint64(mPtr, mLen, sp, stag) || stag == 0) break;
                    const uint32_t sfn = static_cast<uint32_t>(stag >> 3);
                    const uint8_t swt = static_cast<uint8_t>(stag & 0x07u);
                    if (sfn == 1 && swt == 0u) { uint64_t v = 0; ReadVarint64(mPtr, mLen, sp, v); tile.maxColumn = static_cast<uint32_t>(v); }
                    else if (sfn == 2 && swt == 0u) { uint64_t v = 0; ReadVarint64(mPtr, mLen, sp, v); tile.maxRow = static_cast<uint32_t>(v); }
                    else if (sfn == 6 && swt == 0u) { uint64_t v = 0; ReadVarint64(mPtr, mLen, sp, v); tile.storageVersion = static_cast<uint32_t>(v); }
                    else if (sfn == 5 && swt == 2u) {
                        uint64_t rl = 0;
                        if (!ReadVarint64(mPtr, mLen, sp, rl) || rl > mLen - sp) break;
                        const uint8_t* rPtr = mPtr + sp;
                        const size_t rSz = static_cast<size_t>(rl);
                        sp += rSz;
                        IWorkNumbersCtx::TileRowRec rr;
                        std::vector<uint8_t> preStorage, preOffsets;
                        size_t rp = 0;
                        while (rp < rSz) {
                            uint64_t rtag = 0;
                            if (!ReadVarint64(rPtr, rSz, rp, rtag) || rtag == 0) break;
                            const uint32_t rfn = static_cast<uint32_t>(rtag >> 3);
                            const uint8_t rwt = static_cast<uint8_t>(rtag & 0x07u);
                            if (rfn == 1 && rwt == 0u) { uint64_t v = 0; ReadVarint64(rPtr, rSz, rp, v); rr.tileRowIndex = static_cast<uint32_t>(v); }
                            else if (rfn == 2 && rwt == 0u) { uint64_t v = 0; ReadVarint64(rPtr, rSz, rp, v); rr.cellCount = static_cast<uint32_t>(v); }
                            else if (rfn == 5 && rwt == 0u) { uint64_t v = 0; ReadVarint64(rPtr, rSz, rp, v); rr.storageVersion = static_cast<uint32_t>(v); }
                            else if (rfn == 8 && rwt == 0u) { uint64_t v = 0; ReadVarint64(rPtr, rSz, rp, v); rr.hasWideOffsets = (v != 0); }
                            else if ((rfn == 3 || rfn == 4 || rfn == 6 || rfn == 7) && rwt == 2u) {
                                uint64_t bl = 0;
                                if (!ReadVarint64(rPtr, rSz, rp, bl) || bl > rSz - rp) break;
                                std::vector<uint8_t> chunk(rPtr + rp, rPtr + rp + static_cast<size_t>(bl));
                                rp += static_cast<size_t>(bl);
                                if (rfn == 3) rr.cellStorage = std::move(chunk);
                                else if (rfn == 4) rr.cellOffsets = std::move(chunk);
                                else if (rfn == 6) preStorage = std::move(chunk);
                                else if (rfn == 7) preOffsets = std::move(chunk);
                            } else if (!pbSkip(rPtr, rSz, rp, rwt)) break;
                        }
                        if (rr.cellStorage.empty() && !preStorage.empty()) {
                            rr.cellStorage = std::move(preStorage);
                            rr.cellOffsets = std::move(preOffsets);
                        }
                        if (!rr.cellStorage.empty() && !rr.cellOffsets.empty()) {
                            tile.rows.push_back(std::move(rr));
                        }
                    } else if (!pbSkip(mPtr, mLen, sp, swt)) break;
                }
                ctx.tilesById[objId] = std::move(tile);
            } else if (md.type == 6001u) {
                // TST::TableModelArchive
                IWorkNumbersCtx::TableModel tm;
                tm.archiveId = objId;
                auto parseRbTree = [&](const uint8_t* tp, size_t tsz, std::unordered_map<uint32_t, uint32_t>& outMap) {
                    size_t p = 0;
                    while (p < tsz) {
                        uint64_t tag = 0;
                        if (!ReadVarint64(tp, tsz, p, tag) || tag == 0) break;
                        if ((tag >> 3) == 1 && (tag & 7u) == 2u) {
                            uint64_t nl = 0;
                            if (!ReadVarint64(tp, tsz, p, nl) || nl > tsz - p) break;
                            const uint8_t* np = tp + p; size_t nsz = static_cast<size_t>(nl); p += nsz;
                            uint64_t k = 0, v = 0; size_t q = 0;
                            while (q < nsz) {
                                uint64_t nt = 0;
                                if (!ReadVarint64(np, nsz, q, nt) || nt == 0) break;
                                if ((nt >> 3) == 1 && (nt & 7u) == 0u) ReadVarint64(np, nsz, q, k);
                                else if ((nt >> 3) == 2 && (nt & 7u) == 0u) ReadVarint64(np, nsz, q, v);
                                else if (!pbSkip(np, nsz, q, static_cast<uint8_t>(nt & 7u))) break;
                            }
                            outMap[static_cast<uint32_t>(v)] = static_cast<uint32_t>(k);
                        } else if (!pbSkip(tp, tsz, p, static_cast<uint8_t>(tag & 7u))) break;
                    }
                };

                size_t sp = 0;
                while (sp < mLen) {
                    uint64_t stag = 0;
                    if (!ReadVarint64(mPtr, mLen, sp, stag) || stag == 0) break;
                    const uint32_t sfn = static_cast<uint32_t>(stag >> 3);
                    const uint8_t swt = static_cast<uint8_t>(stag & 0x07u);
                    if (sfn == 6 && swt == 0u) { uint64_t v = 0; ReadVarint64(mPtr, mLen, sp, v); tm.numRows = static_cast<uint32_t>(v); }
                    else if (sfn == 7 && swt == 0u) { uint64_t v = 0; ReadVarint64(mPtr, mLen, sp, v); tm.numCols = static_cast<uint32_t>(v); }
                    else if (sfn == 8 && swt == 2u) {
                        uint64_t sl = 0;
                        if (!ReadVarint64(mPtr, mLen, sp, sl) || sl > mLen - sp) break;
                        tm.name = PathUtils::Trim(PathUtils::Utf8ToWide(std::string_view(reinterpret_cast<const char*>(mPtr + sp), static_cast<size_t>(sl))));
                        sp += static_cast<size_t>(sl);
                    } else if (sfn == 4 && swt == 2u) {
                        // base_data_store (TST::TableDataStore)
                        uint64_t dl = 0;
                        if (!ReadVarint64(mPtr, mLen, sp, dl) || dl > mLen - sp) break;
                        const uint8_t* dsPtr = mPtr + sp;
                        const size_t dsSz = static_cast<size_t>(dl);
                        sp += dsSz;
                        size_t dp = 0;
                        while (dp < dsSz) {
                            uint64_t dtag = 0;
                            if (!ReadVarint64(dsPtr, dsSz, dp, dtag) || dtag == 0) break;
                            const uint32_t dfn = static_cast<uint32_t>(dtag >> 3);
                            const uint8_t dwt = static_cast<uint8_t>(dtag & 0x07u);
                            if (dwt == 2u && (dfn == 3 || dfn == 4 || dfn == 6 || dfn == 9 || dfn == 10 || dfn == 11 || dfn == 17)) {
                                uint64_t fl = 0;
                                if (!ReadVarint64(dsPtr, dsSz, dp, fl) || fl > dsSz - dp) break;
                                const uint8_t* fPtr = dsPtr + dp;
                                const size_t fSz = static_cast<size_t>(fl);
                                dp += fSz;
                                if (dfn == 4) tm.stringTableId = ReadTspReferenceId(fPtr, fSz);
                                else if (dfn == 6) tm.formulaTableId = ReadTspReferenceId(fPtr, fSz);
                                else if (dfn == 11) tm.formatTableId = ReadTspReferenceId(fPtr, fSz);
                                else if (dfn == 17) tm.richTextTableId = ReadTspReferenceId(fPtr, fSz);
                                else if (dfn == 9) parseRbTree(fPtr, fSz, tm.tileBaseRow);
                                else if (dfn == 10) parseRbTree(fPtr, fSz, tm.tileBaseCol);
                                else if (dfn == 3) {
                                    // TileStorage { repeated Tile tiles = 1; optional uint32 tile_size = 2; }
                                    size_t tsp = 0;
                                    while (tsp < fSz) {
                                        uint64_t tstag = 0;
                                        if (!ReadVarint64(fPtr, fSz, tsp, tstag) || tstag == 0) break;
                                        const uint32_t tsfn = static_cast<uint32_t>(tstag >> 3);
                                        const uint8_t tswt = static_cast<uint8_t>(tstag & 0x07u);
                                        if (tsfn == 2 && tswt == 0u) {
                                            uint64_t tszVal = 0; ReadVarint64(fPtr, fSz, tsp, tszVal);
                                            if (tszVal > 0 && tszVal <= 65536u) tm.tileSize = static_cast<uint32_t>(tszVal);
                                        } else if (tsfn == 1 && tswt == 2u) {
                                            uint64_t el = 0;
                                            if (!ReadVarint64(fPtr, fSz, tsp, el) || el > fSz - tsp) break;
                                            const uint8_t* tePtr = fPtr + tsp; size_t teSz = static_cast<size_t>(el); tsp += teSz;
                                            uint32_t tileId = 0; uint64_t tileRef = 0; size_t q = 0;
                                            while (q < teSz) {
                                                uint64_t tet = 0;
                                                if (!ReadVarint64(tePtr, teSz, q, tet) || tet == 0) break;
                                                if ((tet >> 3) == 1 && (tet & 7u) == 0u) { uint64_t v = 0; ReadVarint64(tePtr, teSz, q, v); tileId = static_cast<uint32_t>(v); }
                                                else if ((tet >> 3) == 2 && (tet & 7u) == 2u) {
                                                    uint64_t rl = 0;
                                                    if (!ReadVarint64(tePtr, teSz, q, rl) || rl > teSz - q) break;
                                                    tileRef = ReadTspReferenceId(tePtr + q, static_cast<size_t>(rl));
                                                    q += static_cast<size_t>(rl);
                                                } else if (!pbSkip(tePtr, teSz, q, static_cast<uint8_t>(tet & 7u))) break;
                                            }
                                            if (tileRef != 0) tm.tiles.push_back({ tileId, tileRef });
                                        } else if (!pbSkip(fPtr, fSz, tsp, tswt)) break;
                                    }
                                }
                            } else if (!pbSkip(dsPtr, dsSz, dp, dwt)) break;
                        }
                    } else if (!pbSkip(mPtr, mLen, sp, swt)) break;
                }
                if (!tm.tiles.empty() || !tm.name.empty()) ctx.tables.push_back(std::move(tm));
            }
        }
        if (!ok) break;
    }
}

inline void BuildIWorkNumbersGridSheets(const IWorkNumbersCtx& ctx, std::vector<SpreadsheetSheet>& outGridSheets) {
    constexpr int64_t kAppleEpoch2001 = 978307200LL;
    auto lookupString = [&](uint64_t tableId, uint32_t key) -> std::wstring {
        auto it = ctx.dataLists.find(tableId);
        if (it != ctx.dataLists.end()) {
            auto kit = it->second.find(key);
            if (kit != it->second.end()) return kit->second;
        }
        for (const auto& [id, mp] : ctx.dataLists) {
            (void)id;
            auto kit = mp.find(key);
            if (kit != mp.end()) return kit->second;
        }
        return {};
    };
    auto lookupRichText = [&](uint64_t tableId, uint32_t key) -> std::wstring {
        auto resolveRef = [&](uint64_t refId) -> std::wstring {
            auto sit = ctx.storageTexts.find(refId);
            if (sit != ctx.storageTexts.end()) return sit->second;
            auto pit = ctx.richPayloadToStorage.find(refId);
            if (pit != ctx.richPayloadToStorage.end()) {
                auto sit2 = ctx.storageTexts.find(pit->second);
                if (sit2 != ctx.storageTexts.end()) return sit2->second;
            }
            return {};
        };
        auto rit = ctx.dataListRefs.find(tableId);
        if (rit != ctx.dataListRefs.end()) {
            auto kit = rit->second.find(key);
            if (kit != rit->second.end()) {
                std::wstring s = resolveRef(kit->second);
                if (!s.empty()) return s;
            }
        }
        for (const auto& [id, mp] : ctx.dataListRefs) {
            (void)id;
            auto kit = mp.find(key);
            if (kit != mp.end()) {
                std::wstring s = resolveRef(kit->second);
                if (!s.empty()) return s;
            }
        }
        return lookupString(tableId, key);
    };

    size_t tblIdx = 0;
    for (const auto& tm : ctx.tables) {
        ++tblIdx;
        if (tm.tiles.empty()) continue;
        const uint32_t maxRowsCap = std::min<uint32_t>(tm.numRows > 0 ? tm.numRows : 2048u, 2048u);
        const uint32_t maxColsCap = std::min<uint32_t>(tm.numCols > 0 ? tm.numCols : 256u, 256u);
        std::vector<std::vector<std::wstring>> grid;
        size_t decodedCells = 0;

        for (size_t ti = 0; ti < tm.tiles.size(); ++ti) {
            const uint32_t tileId = tm.tiles[ti].first;
            const uint64_t tileRef = tm.tiles[ti].second;
            auto tit = ctx.tilesById.find(tileRef);
            if (tit == ctx.tilesById.end()) continue;
            const auto& tile = tit->second;

            uint32_t baseRow = 0, baseCol = 0;
            auto brit = tm.tileBaseRow.find(tileId);
            if (brit != tm.tileBaseRow.end()) baseRow = brit->second;
            else baseRow = static_cast<uint32_t>(ti) * tm.tileSize;
            auto bcit = tm.tileBaseCol.find(tileId);
            if (bcit != tm.tileBaseCol.end()) baseCol = bcit->second;

            for (const auto& rr : tile.rows) {
                const uint32_t absRow = baseRow + rr.tileRowIndex;
                if (absRow >= maxRowsCap) continue;
                const size_t nOffs = rr.cellOffsets.size() / 2u;
                const uint32_t rowVer = rr.storageVersion ? rr.storageVersion : tile.storageVersion;

                for (size_t ci = 0; ci < nOffs; ++ci) {
                    const uint32_t absCol = baseCol + static_cast<uint32_t>(ci);
                    if (absCol >= maxColsCap) break;
                    const uint16_t rawOff = RdU16LE(rr.cellOffsets.data() + ci * 2u);
                    if (rawOff == 0xFFFFu) continue;
                    const size_t byteOff = rr.hasWideOffsets ? (static_cast<size_t>(rawOff) * 4u) : static_cast<size_t>(rawOff);
                    if (byteOff + 8u > rr.cellStorage.size()) continue;

                    const uint8_t* c = rr.cellStorage.data() + byteOff;
                    const size_t rem = rr.cellStorage.size() - byteOff;
                    const uint8_t ver = c[0] ? c[0] : static_cast<uint8_t>(rowVer);
                    const uint8_t cellType = c[1];
                    std::wstring cellText;

                    if (ver == 5 && rem >= 12u) {
                        const uint32_t flags = RdU32LE(c + 4);
                        size_t p = 12u;
                        bool hasDec = false, hasDbl = false, hasDate = false, hasStr = false, hasRich = false;
                        std::wstring decStr;
                        double dblVal = 0.0, dateVal = 0.0;
                        uint32_t strKey = 0, richKey = 0;
                        if ((flags & 0x0001u) && p + 16u <= rem) { decStr = DecodeAppleBid128(c + p); p += 16u; hasDec = true; }
                        if ((flags & 0x0002u) && p + 8u <= rem)  { uint64_t b = RdU64LE(c + p); std::memcpy(&dblVal, &b, 8); p += 8u; hasDbl = true; }
                        if ((flags & 0x0004u) && p + 8u <= rem)  { uint64_t b = RdU64LE(c + p); std::memcpy(&dateVal, &b, 8); p += 8u; hasDate = true; }
                        if ((flags & 0x0008u) && p + 4u <= rem)  { strKey = RdU32LE(c + p); p += 4u; hasStr = true; }
                        if ((flags & 0x0010u) && p + 4u <= rem)  { richKey = RdU32LE(c + p); p += 4u; hasRich = true; }

                        if (cellType == 3 && hasStr) cellText = lookupString(tm.stringTableId, strKey);
                        else if (cellType == 9 && hasRich) cellText = lookupRichText(tm.richTextTableId, richKey);
                        else if (cellType == 6 && (hasDbl || hasDec)) cellText = (hasDbl ? (dblVal != 0.0) : (decStr != L"0")) ? L"TRUE" : L"FALSE";
                        else if (cellType == 5 && (hasDate || hasDbl)) {
                            double sec = hasDate ? dateVal : dblVal;
                            cellText = GeoSciDetail::FormatUtcEpoch(kAppleEpoch2001 + static_cast<int64_t>(std::llround(sec)));
                        } else if ((cellType == 2 || cellType == 10 || cellType == 7) && hasDec) {
                            cellText = decStr;
                        } else if (hasDbl) {
                            wchar_t dbuf[64] = {}; swprintf_s(dbuf, L"%.12g", dblVal); cellText = dbuf;
                        } else if (hasStr) {
                            cellText = lookupString(tm.stringTableId, strKey);
                        } else if (hasRich) {
                            cellText = lookupRichText(tm.richTextTableId, richKey);
                        }
                    } else if ((ver == 4 || ver == 3) && rem >= 8u) {
                        const uint8_t ct = (ver == 4) ? c[1] : ((c[1] == 3 && rem >= 12u) ? c[2] : c[1]);
                        const uint16_t flags = RdU16LE(c + ((c[1] == 3 && c[0] != 3) ? 4 : 2));
                        size_t p = 8u;
                        if (ver == 4) {
                            if (flags & 0x0002u) p += 4u; // cell style
                            if (flags & 0x0004u) p += 4u; // text style
                            if (flags & 0x0008u) p += 8u; // cond style + rule
                            if (flags & 0x0010u) p += 4u; // formula error
                            if (flags & 0x0020u) p += 4u; // formula key
                            double dblVal = 0.0, dateVal = 0.0;
                            uint32_t strKey = 0, richKey = 0;
                            bool hasDbl = false, hasStr = false, hasDate = false, hasRich = false;
                            if ((flags & 0x0040u) && p + 8u <= rem) { uint64_t b = RdU64LE(c + p); std::memcpy(&dblVal, &b, 8); p += 8u; hasDbl = true; }
                            if ((flags & 0x0080u) && p + 4u <= rem) { strKey = RdU32LE(c + p); p += 4u; hasStr = true; }
                            if ((flags & 0x0100u) && p + 8u <= rem) { uint64_t b = RdU64LE(c + p); std::memcpy(&dateVal, &b, 8); p += 8u; hasDate = true; }
                            if ((flags & 0x0200u) && p + 4u <= rem) { richKey = RdU32LE(c + p); p += 4u; hasRich = true; }

                            if (ct == 3 && hasStr) cellText = lookupString(tm.stringTableId, strKey);
                            else if (ct == 9 && hasRich) cellText = lookupRichText(tm.richTextTableId, richKey);
                            else if (ct == 6 && hasDbl) cellText = (dblVal != 0.0) ? L"TRUE" : L"FALSE";
                            else if (ct == 5 && (hasDate || hasDbl)) {
                                double sec = hasDate ? dateVal : dblVal;
                                cellText = GeoSciDetail::FormatUtcEpoch(kAppleEpoch2001 + static_cast<int64_t>(std::llround(sec)));
                            } else if (hasDbl) {
                                wchar_t dbuf[64] = {}; swprintf_s(dbuf, L"%.12g", dblVal); cellText = dbuf;
                            } else if (hasStr) {
                                cellText = lookupString(tm.stringTableId, strKey);
                            } else if (hasRich) {
                                cellText = lookupRichText(tm.richTextTableId, richKey);
                            }
                        } else if (rem >= 16u) {
                            // Classic v3 cell record fallback
                            if (ct == 3) cellText = lookupString(tm.stringTableId, RdU32LE(c + 12));
                            else if (ct == 9) cellText = lookupRichText(tm.richTextTableId, RdU32LE(c + 12));
                            else if (ct == 2 || ct == 6 || ct == 5) {
                                uint64_t b = RdU64LE(c + (rem >= 20u ? 12u : 8u));
                                double dv = 0.0; std::memcpy(&dv, &b, 8);
                                if (std::isfinite(dv)) {
                                    if (ct == 6) cellText = (dv != 0.0) ? L"TRUE" : L"FALSE";
                                    else if (ct == 5) cellText = GeoSciDetail::FormatUtcEpoch(kAppleEpoch2001 + static_cast<int64_t>(std::llround(dv)));
                                    else { wchar_t dbuf[64] = {}; swprintf_s(dbuf, L"%.12g", dv); cellText = dbuf; }
                                }
                            }
                        }
                    }

                    if (!cellText.empty()) {
                        if (grid.size() <= absRow) grid.resize(absRow + 1u);
                        if (grid[absRow].size() <= absCol) grid[absRow].resize(absCol + 1u);
                        grid[absRow][absCol] = std::move(cellText);
                        ++decodedCells;
                    }
                }
            }
        }

        if (decodedCells > 0 && !grid.empty()) {
            SpreadsheetSheet tsh;
            tsh.name = tm.name.empty() ? (L"Numbers_Table_" + std::to_wstring(tblIdx)) : tm.name;
            tsh.maxCols = 0;
            for (const auto& r : grid) tsh.maxCols = std::max(tsh.maxCols, r.size());
            tsh.rows = std::move(grid);
            outGridSheets.push_back(std::move(tsh));
        }
    }
}

inline bool ParseIWorkZipPackage(
    const std::vector<uint8_t>& raw,
    const wchar_t* formatTitle,
    ParsedOfficeDocument& out)
{
    std::vector<ZipDeflate::ArchiveItemMeta> entries;
    bool usedFile = false;
    if (!ListZipPackage(raw, out, entries, usedFile)) return false;

        SpreadsheetSheet sh;
        sh.name = L"Package_And_Text";
        sh.maxCols = 3;
        sh.rows.push_back({ L"Archive Stream", L"Object / Message Type", L"Extracted Content" });

        SpreadsheetSheet cellsSh;
        cellsSh.name = L"Numbers_Table_Data";
        cellsSh.maxCols = 3;
        cellsSh.rows.push_back({ L"Table / Stream", L"Entry Key", L"Cell Value" });

        IWorkNumbersCtx numCtx;
        size_t validIwaFiles = 0;
        size_t validIwaObjects = 0;
        bool validLegacyXml = false;
        std::wstring quickLookNote;

        for (const auto& e : entries) {
            if (e.isDirectory) continue;
            std::wstring lp = PathUtils::ToLower(e.pathInArchive);
            std::replace(lp.begin(), lp.end(), L'\\', L'/');

            if (lp.find(L"quicklook/") == 0 && (PathUtils::GetExtension(lp) == L".pdf" || PathUtils::GetExtension(lp) == L".jpg")) {
                if (!quickLookNote.empty()) quickLookNote += L", ";
                quickLookNote += e.pathInArchive + L" (" + PathUtils::FormatByteSize(e.uncompressedSize) + L")";
                continue;
            }

            if (PathUtils::GetExtension(lp) == L".iwa" && e.uncompressedSize <= 32u * 1024u * 1024u) {
                std::vector<uint8_t> rawIwa, decomp;
                if (!ExtractZipPackageEntry(raw, out, usedFile, e, rawIwa) || rawIwa.empty()) continue;
                if (!UnframeIwaStream(rawIwa, decomp)) continue;
                if (ParseIwaProtobufStream(decomp, e.pathInArchive, sh, cellsSh, validIwaFiles, validIwaObjects)) {
                    CollectIWorkNumbersProtobuf(decomp, numCtx);
                }
            }
            // iWork '09 XML format: index.xml / index.apxl (plain or gzip-compressed inside ZIP)
            else if (lp == L"index.xml" || lp == L"index.apxl" || lp == L"index.xml.gz" || lp == L"index.apxl.gz") {
                std::vector<uint8_t> xmlRaw, xmlBuf;
                if (!ExtractZipPackageEntry(raw, out, usedFile, e, xmlRaw) || xmlRaw.empty()) continue;
                if (xmlRaw.size() >= 2 && xmlRaw[0] == 0x1Fu && xmlRaw[1] == 0x8Bu) {
                    if (!ZipDeflate::InflateGzip(xmlRaw.data(), xmlRaw.size(), xmlBuf)) continue;
                } else {
                    xmlBuf = std::move(xmlRaw);
                }
                std::string_view xsv(reinterpret_cast<const char*>(xmlBuf.data()), xmlBuf.size());
                if (xsv.find("<ls:document") == std::string_view::npos &&
                    xsv.find("<sl:document") == std::string_view::npos &&
                    xsv.find("<key:presentation") == std::string_view::npos &&
                    xsv.find("xmlns:sf=") == std::string_view::npos)
                {
                    continue;
                }
                validLegacyXml = true;
                size_t pPos = 0;
                while ((pPos = xsv.find("<sf:p", pPos)) != std::string_view::npos && sh.rows.size() <= 500) {
                    size_t gt = xsv.find('>', pPos);
                    if (gt == std::string_view::npos) break;
                    if (xsv[gt - 1] == '/') { pPos = gt + 1; continue; }
                    size_t closeP = xsv.find("</sf:p>", gt + 1);
                    if (closeP == std::string_view::npos) break;
                    std::string inner(xsv.substr(gt + 1, closeP - gt - 1));
                    std::string plain;
                    bool inTag = false;
                    for (char ch : inner) {
                        if (ch == '<') inTag = true;
                        else if (ch == '>') inTag = false;
                        else if (!inTag) plain.push_back(ch);
                    }
                    std::wstring wtxt = PathUtils::Trim(PathUtils::Utf8ToWide(plain));
                    if (!wtxt.empty()) {
                        sh.rows.push_back({ e.pathInArchive, L"iWork '09 Paragraph", std::move(wtxt) });
                    }
                    pPos = closeP + 7;
                }
            }
        }

        // Strict anti-cheat: if ZIP contains ZERO valid .iwa Snappy-Protobuf streams and ZERO iWork '09 index.xml/apxl, reject!
        if (validIwaFiles == 0 && !validLegacyXml) {
            return false;
        }

        if (validIwaFiles > 0) {
            sh.rows.insert(sh.rows.begin() + 1, {
                L"Package Summary",
                L"iWork '13+ Archive",
                std::to_wstring(validIwaFiles) + L" .iwa streams, " + std::to_wstring(validIwaObjects) + L" protobuf objects"
            });
        }
        if (!quickLookNote.empty()) {
            sh.rows.push_back({ L"QuickLook Preview", L"Supplemental Preview", quickLookNote });
        }

        std::vector<SpreadsheetSheet> gridSheets;
        BuildIWorkNumbersGridSheets(numCtx, gridSheets);

        out.kind = OfficeFileKind::SqliteDb;
        out.isSpreadsheet = true;
        out.formatTitle = formatTitle;
        for (auto& gs : gridSheets) {
            out.sheets.push_back(std::move(gs));
        }
        out.sheets.push_back(std::move(sh));
        if (gridSheets.empty() && cellsSh.rows.size() > 1) {
            out.sheets.push_back(std::move(cellsSh));
        }
        out.valid = true;
        return true;
}

} // namespace DetailStructuredDataDoc
} // namespace Formats
