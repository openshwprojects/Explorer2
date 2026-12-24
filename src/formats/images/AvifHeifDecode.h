#pragma once
// AvifHeifDecode.h — AVIF and HEIF / HEIC pictures: signature check and the decoder behind AvifImage.h and HeifImage.h
// Part of ImageFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

inline bool IsLikelyAvifOrHeifSignature(const uint8_t* data, size_t size) {
    using namespace AvifHeifDetail;
    if (!data || size < 16) return false;
    size_t cur = 0;
    IsoBox b;
    if (!NextIsoBox(data, size, cur, b) || std::strcmp(b.type, "ftyp") != 0) return false;
    if (b.end - b.bodyStart < 8) return false;
    if (IsSupportedHeifBrand(reinterpret_cast<const char*>(data + b.bodyStart))) return true;
    for (size_t p = b.bodyStart + 8; p + 4 <= b.end; p += 4) {
        if (IsSupportedHeifBrand(reinterpret_cast<const char*>(data + p))) return true;
    }
    return false;
}

inline bool DecodeAvifOrHeifImage(
    const uint8_t* data,
    size_t size,
    const std::wstring& extLower,
    ExtendedImageInfo& outInfo)
{
    using namespace AvifHeifDetail;
    if (!IsLikelyAvifOrHeifSignature(data, size)) return false;

    char majorBrand[5] = {};
    std::memcpy(majorBrand, data + 8, 4);

    // 1. Parse top-level ISO-BMFF boxes to locate 'meta'
    size_t cur = 0;
    IsoBox topBox;
    size_t metaBody = 0, metaEnd = 0;
    while (NextIsoBox(data, size, cur, topBox)) {
        if (std::strcmp(topBox.type, "meta") == 0 && topBox.end - topBox.bodyStart >= 4) {
            metaBody = topBox.bodyStart + 4; // FullBox version(1) + flags(3)
            metaEnd  = topBox.end;
            break;
        }
    }
    if (metaBody == 0 || metaBody >= metaEnd) return false;

    // 2. Parse 'meta' child boxes: hdlr, pitm, iinf, iprp (ipco + ipma), iref, idat, iloc
    bool hasPictHdlr = false;
    uint32_t primaryItemId = 0;
    bool hasPrimaryId = false;
    std::unordered_map<uint32_t, std::string> itemTypes;

    struct PropRecord {
        std::string type;
        std::vector<uint8_t> payload;
    };
    std::vector<PropRecord> props; // 1-based in ipma!
    std::unordered_map<uint32_t, std::vector<uint16_t>> itemProps;

    std::unordered_map<uint32_t, std::vector<uint32_t>> dimgRefs; // gridItem -> tileItems
    std::unordered_map<uint32_t, uint32_t> alphaItemForPrimary;   // primaryItem -> auxlAlphaItem

    const uint8_t* idatPtr = nullptr;
    size_t idatLen = 0;

    struct ItemExtent { uint64_t offset = 0, length = 0; };
    struct ItemLoc {
        uint8_t constructionMethod = 0; // 0=file, 1=idat
        uint64_t baseOffset = 0;
        std::vector<ItemExtent> extents;
    };
    std::unordered_map<uint32_t, ItemLoc> itemLocs;

    size_t mc = metaBody;
    IsoBox mb;
    while (NextIsoBox(data, metaEnd, mc, mb)) {
        size_t bs = mb.bodyStart, be = mb.end;
        if (std::strcmp(mb.type, "hdlr") == 0 && be - bs >= 12) {
            if (std::memcmp(data + bs + 8, "pict", 4) == 0) hasPictHdlr = true;
        } else if (std::strcmp(mb.type, "pitm") == 0 && be - bs >= 6) {
            uint8_t ver = data[bs];
            if (ver == 0) { primaryItemId = RdBE16(data + bs + 4); hasPrimaryId = true; }
            else if (be - bs >= 8) { primaryItemId = RdBE32(data + bs + 4); hasPrimaryId = true; }
        } else if (std::strcmp(mb.type, "idat") == 0) {
            idatPtr = data + bs;
            idatLen = be - bs;
        } else if (std::strcmp(mb.type, "iinf") == 0 && be - bs >= 6) {
            uint8_t ver = data[bs];
            size_t ic = bs + 4;
            uint32_t cnt = (ver == 0) ? RdBE16(data + ic) : ((be - ic >= 4) ? RdBE32(data + ic) : 0);
            ic += (ver == 0) ? 2 : 4;
            IsoBox infe;
            for (uint32_t i = 0; i < cnt && NextIsoBox(data, be, ic, infe); ++i) {
                if (std::strcmp(infe.type, "infe") != 0 || infe.end - infe.bodyStart < 8) continue;
                uint8_t iv = data[infe.bodyStart];
                if (iv == 2 && infe.end - infe.bodyStart >= 12) {
                    uint32_t id = RdBE16(data + infe.bodyStart + 4);
                    itemTypes[id] = std::string(reinterpret_cast<const char*>(data + infe.bodyStart + 8), 4);
                } else if (iv >= 3 && infe.end - infe.bodyStart >= 14) {
                    uint32_t id = RdBE32(data + infe.bodyStart + 4);
                    itemTypes[id] = std::string(reinterpret_cast<const char*>(data + infe.bodyStart + 10), 4);
                }
            }
        } else if (std::strcmp(mb.type, "iprp") == 0) {
            size_t pc = bs;
            IsoBox pb;
            while (NextIsoBox(data, be, pc, pb)) {
                if (std::strcmp(pb.type, "ipco") == 0) {
                    size_t cc = pb.bodyStart;
                    IsoBox cb;
                    while (NextIsoBox(data, pb.end, cc, cb)) {
                        props.push_back({ cb.type, std::vector<uint8_t>(data + cb.bodyStart, data + cb.end) });
                    }
                } else if (std::strcmp(pb.type, "ipma") == 0 && pb.end - pb.bodyStart >= 8) {
                    uint8_t ver = data[pb.bodyStart];
                    uint32_t flags = RdBE32(data + pb.bodyStart) & 0x00FFFFFFu;
                    size_t p = pb.bodyStart + 4;
                    uint32_t ecnt = RdBE32(data + p); p += 4;
                    for (uint32_t i = 0; i < ecnt && i < 65536; ++i) {
                        size_t idSz = (ver < 1) ? 2u : 4u;
                        if (p + idSz + 1 > pb.end) break;
                        uint32_t iid = (ver < 1) ? RdBE16(data + p) : RdBE32(data + p); p += idSz;
                        uint8_t assocCnt = data[p++];
                        size_t entryBytes = (flags & 1u) ? 2u : 1u;
                        if (p + assocCnt * entryBytes > pb.end) break;
                        for (uint8_t a = 0; a < assocCnt; ++a) {
                            uint16_t pidx = (flags & 1u) ? (RdBE16(data + p) & 0x7FFFu) : (data[p] & 0x7Fu);
                            p += entryBytes;
                            if (pidx > 0) itemProps[iid].push_back(pidx);
                        }
                    }
                }
            }
        } else if (std::strcmp(mb.type, "iref") == 0 && be - bs >= 4) {
            uint8_t ver = data[bs];
            size_t rc = bs + 4;
            IsoBox rb;
            while (NextIsoBox(data, be, rc, rb)) {
                size_t idSz = (ver == 0) ? 2u : 4u;
                size_t rp = rb.bodyStart;
                if (rp + idSz + 2 > rb.end) continue;
                uint32_t fromId = (ver == 0) ? RdBE16(data + rp) : RdBE32(data + rp); rp += idSz;
                uint16_t refCnt = RdBE16(data + rp); rp += 2;
                if (rp + refCnt * idSz > rb.end) continue;
                for (uint16_t k = 0; k < refCnt; ++k) {
                    uint32_t toId = (ver == 0) ? RdBE16(data + rp + k * idSz) : RdBE32(data + rp + k * idSz);
                    if (std::strcmp(rb.type, "dimg") == 0) dimgRefs[fromId].push_back(toId);
                    else if (std::strcmp(rb.type, "auxl") == 0) alphaItemForPrimary[toId] = fromId;
                }
            }
        } else if (std::strcmp(mb.type, "iloc") == 0 && be - bs >= 8) {
            uint8_t ver = data[bs];
            size_t lp = bs + 4;
            uint8_t offSz  = (data[lp] >> 4) & 0x0Fu;
            uint8_t lenSz  = data[lp] & 0x0Fu; ++lp;
            uint8_t baseSz = (data[lp] >> 4) & 0x0Fu;
            uint8_t idxSz  = (ver == 1 || ver == 2) ? (data[lp] & 0x0Fu) : 0u; ++lp;
            if (offSz > 8 || lenSz > 8 || baseSz > 8 || idxSz > 8) return false;
            uint32_t itemCnt = 0;
            if (ver < 2) { if (lp + 2 > be) return false; itemCnt = RdBE16(data + lp); lp += 2; }
            else         { if (lp + 4 > be) return false; itemCnt = RdBE32(data + lp); lp += 4; }
            for (uint32_t i = 0; i < itemCnt && i < 65536; ++i) {
                size_t idBytes = (ver < 2) ? 2u : 4u;
                if (lp + idBytes > be) break;
                uint32_t iid = (ver < 2) ? RdBE16(data + lp) : RdBE32(data + lp); lp += idBytes;
                uint8_t cMethod = 0;
                if (ver == 1 || ver == 2) {
                    if (lp + 2 > be) break;
                    cMethod = data[lp + 1] & 0x0Fu;
                    lp += 2;
                }
                if (lp + 2 + baseSz + 2 > be) break;
                lp += 2; // data_reference_index
                uint64_t baseOff = RdVarBE(data + lp, baseSz); lp += baseSz;
                uint16_t extCnt  = RdBE16(data + lp); lp += 2;
                size_t extStride = idxSz + offSz + lenSz;
                if (lp + static_cast<size_t>(extCnt) * extStride > be) break;
                ItemLoc loc;
                loc.constructionMethod = cMethod;
                loc.baseOffset = baseOff;
                for (uint16_t e = 0; e < extCnt; ++e) {
                    lp += idxSz;
                    uint64_t eo = RdVarBE(data + lp, offSz); lp += offSz;
                    uint64_t el = RdVarBE(data + lp, lenSz); lp += lenSz;
                    loc.extents.push_back({ eo, el });
                }
                itemLocs[iid] = std::move(loc);
            }
        }
    }

    if (!hasPictHdlr) return false;
    if (!hasPrimaryId && !itemTypes.empty()) primaryItemId = itemTypes.begin()->first;
    if (itemTypes.empty() && itemLocs.empty()) return false;

    // Helper to extract contiguous item bytes from iloc
    auto extractItemBytes = [&](uint32_t iid, std::vector<uint8_t>& outBytes) -> bool {
        outBytes.clear();
        auto it = itemLocs.find(iid);
        if (it == itemLocs.end() || it->second.extents.empty()) return false;
        const ItemLoc& loc = it->second;
        for (const auto& ex : loc.extents) {
            uint64_t absOff = loc.baseOffset + ex.offset;
            if (ex.length > 128 * 1024 * 1024) return false;
            if (loc.constructionMethod == 0) {
                if (absOff > size || ex.length > size - absOff) return false;
                outBytes.insert(outBytes.end(), data + absOff, data + absOff + static_cast<size_t>(ex.length));
            } else if (loc.constructionMethod == 1) {
                if (!idatPtr || absOff > idatLen || ex.length > idatLen - absOff) return false;
                outBytes.insert(outBytes.end(), idatPtr + absOff, idatPtr + absOff + static_cast<size_t>(ex.length));
            } else {
                return false;
            }
        }
        return !outBytes.empty();
    };

    // Decode via pure-C++ container + item decoders first; fall back to Windows WIC for complex OS-codec frames
    DecodedRgbaTile finalImg;
    {
        // Gather item properties helper
        struct ResolvedProps {
            uint32_t ispeW = 0, ispeH = 0;
            bool fullRange = true;
            uint16_t matrixCoeffs = 6; // BT.601 default
            std::vector<uint8_t> pixiBits;
            std::vector<uint8_t> av1C, hvcC, avcC;
            UncConfig unc;
            std::vector<std::pair<char, uint8_t>> xforms; // ('m', axis) or ('r', angle)
        };

        auto getPropsFor = [&](uint32_t iid) -> ResolvedProps {
            ResolvedProps rp;
            auto it = itemProps.find(iid);
            if (it == itemProps.end()) return rp;
            for (uint16_t pidx : it->second) {
                if (pidx == 0 || pidx > props.size()) continue;
                const auto& pr = props[pidx - 1];
                const auto& pl = pr.payload;
                if (pr.type == "ispe" && pl.size() >= 12) {
                    rp.ispeW = RdBE32(pl.data() + 4);
                    rp.ispeH = RdBE32(pl.data() + 8);
                } else if (pr.type == "pixi" && pl.size() >= 5) {
                    uint8_t nCh = pl[4];
                    if (5u + nCh <= pl.size()) {
                        rp.pixiBits.assign(pl.begin() + 5, pl.begin() + 5 + nCh);
                    }
                } else if (pr.type == "colr" && pl.size() >= 11 && std::memcmp(pl.data(), "nclx", 4) == 0) {
                    rp.matrixCoeffs = RdBE16(pl.data() + 8);
                    rp.fullRange    = (pl[10] & 0x80u) != 0;
                } else if (pr.type == "av1C") rp.av1C = pl;
                else if (pr.type == "hvcC")   rp.hvcC = pl;
                else if (pr.type == "avcC")   rp.avcC = pl;
                else if (pr.type == "cmpd" && pl.size() >= 4) {
                    uint32_t n = RdBE32(pl.data());
                    size_t p = 4;
                    for (uint32_t c = 0; c < n && p + 2 <= pl.size(); ++c) {
                        uint16_t ct = RdBE16(pl.data() + p); p += 2;
                        if (ct >= 0x8000u) { while (p < pl.size() && pl[p] != 0) ++p; if (p < pl.size()) ++p; }
                        rp.unc.compTypes.push_back(ct);
                    }
                } else if (pr.type == "uncC" && pl.size() >= 8) {
                    uint8_t ver = pl[0];
                    rp.unc.present = true;
                    rp.unc.profile = RdBE32(pl.data() + 4);
                    if (ver == 1) {
                        // ISO 23001-17 uncC v1 profile shorthand ('rgb3', 'rgba', 'yuv2')
                        if (std::memcmp(pl.data() + 4, "rgb3", 4) == 0) {
                            rp.unc.compTypes = { 4, 5, 6 }; rp.unc.compBitDepths = { 8, 8, 8 }; rp.unc.interleaveType = 1;
                        } else if (std::memcmp(pl.data() + 4, "rgba", 4) == 0) {
                            rp.unc.compTypes = { 4, 5, 6, 7 }; rp.unc.compBitDepths = { 8, 8, 8, 8 }; rp.unc.interleaveType = 1;
                        }
                    } else if (pl.size() >= 12) {
                        uint32_t nComp = RdBE32(pl.data() + 8);
                        size_t p = 12;
                        for (uint32_t c = 0; c < nComp && p + 4 <= pl.size(); ++c) {
                            uint8_t bdm1 = pl[p + 2];
                            rp.unc.compBitDepths.push_back(static_cast<uint8_t>(bdm1 + 1u));
                            p += 4;
                        }
                        if (p + 2 <= pl.size()) {
                            rp.unc.interleaveType = pl[p + 1];
                        }
                    }
                } else if (pr.type == "imir" && !pl.empty()) {
                    rp.xforms.push_back({ 'm', static_cast<uint8_t>(pl[0] & 1u) });
                } else if (pr.type == "irot" && !pl.empty()) {
                    rp.xforms.push_back({ 'r', static_cast<uint8_t>(pl[0] & 3u) });
                }
            }
            return rp;
        };

        bool itemBitstreamCorrupt = false;
        std::function<bool(uint32_t, DecodedRgbaTile&, int)> decodeItemRecursive =
            [&](uint32_t iid, DecodedRgbaTile& dst, int depth) -> bool
        {
            if (depth > 4) return false;
            std::string itype = itemTypes[iid];
            ResolvedProps rp = getPropsFor(iid);
            if ((rp.ispeW > 32768 || rp.ispeH > 32768) ||
                ((rp.ispeW == 0) != (rp.ispeH == 0))) {
                itemBitstreamCorrupt = true;
                return false;
            }

            bool ok = false;
            if (itype == "grid") {
                std::vector<uint8_t> gBytes;
                if (!extractItemBytes(iid, gBytes) || gBytes.size() < 8) { itemBitstreamCorrupt = true; return false; }
                uint8_t flags = gBytes[1];
                uint32_t rows = static_cast<uint32_t>(gBytes[2]) + 1u;
                uint32_t cols = static_cast<uint32_t>(gBytes[3]) + 1u;
                uint32_t outW = 0, outH = 0;
                if ((flags & 1u) != 0) {
                    if (gBytes.size() < 12) { itemBitstreamCorrupt = true; return false; }
                    outW = RdBE32(gBytes.data() + 4);
                    outH = RdBE32(gBytes.data() + 8);
                } else {
                    outW = RdBE16(gBytes.data() + 4);
                    outH = RdBE16(gBytes.data() + 6);
                }
                const auto& tiles = dimgRefs[iid];
                if (outW == 0 || outH == 0 || outW > 16384 || outH > 16384 || tiles.size() < static_cast<size_t>(rows) * cols) {
                    itemBitstreamCorrupt = true;
                    return false;
                }
                DecodedRgbaTile t0;
                if (!decodeItemRecursive(tiles[0], t0, depth + 1) || t0.w == 0 || t0.h == 0) return false;
                dst.w = outW; dst.h = outH;
                dst.rgba.assign(static_cast<size_t>(outW) * outH * 4, 0);

                for (uint32_t r = 0; r < rows; ++r) {
                    for (uint32_t c = 0; c < cols; ++c) {
                        DecodedRgbaTile curTile;
                        if (r == 0 && c == 0) curTile = std::move(t0);
                        else if (!decodeItemRecursive(tiles[r * cols + c], curTile, depth + 1)) return false;

                        uint32_t x0 = c * curTile.w, y0 = r * curTile.h;
                        for (uint32_t ty = 0; ty < curTile.h && y0 + ty < outH; ++ty) {
                            uint32_t copyW = std::min(curTile.w, outW - std::min(outW, x0));
                            if (copyW > 0) {
                                std::memcpy(&dst.rgba[(static_cast<size_t>(y0 + ty) * outW + x0) * 4],
                                            &curTile.rgba[static_cast<size_t>(ty) * curTile.w * 4],
                                            static_cast<size_t>(copyW) * 4);
                            }
                        }
                    }
                }
                ok = true;
            } else if (itype == "iden" && !dimgRefs[iid].empty()) {
                ok = decodeItemRecursive(dimgRefs[iid][0], dst, depth + 1);
            } else {
                std::vector<uint8_t> pay;
                if (!extractItemBytes(iid, pay)) { itemBitstreamCorrupt = true; return false; }

                // Check framing integrity of length-prefixed NALU / OBU items so truncated iloc extents
                // never stall out-of-proc OS WIC decoders
                if (itype == "avc1" || itype == "hvc1") {
                    const auto& cfg = (itype == "avc1") ? rp.avcC : rp.hvcC;
                    const size_t minCfg = (itype == "avc1") ? 7u : 23u;
                    if (cfg.size() < minCfg || cfg[0] != 1u) { itemBitstreamCorrupt = true; return false; }
                    const uint8_t lsz = static_cast<uint8_t>((cfg[(itype == "avc1") ? 4u : 21u] & 0x03u) + 1u);
                    size_t vp = 0, nals = 0;
                    while (vp < pay.size()) {
                        if (vp + lsz > pay.size()) { itemBitstreamCorrupt = true; return false; }
                        uint64_t nl = RdVarBE(pay.data() + vp, lsz);
                        vp += lsz;
                        if (nl == 0 || nl > pay.size() - vp) { itemBitstreamCorrupt = true; return false; }
                        vp += static_cast<size_t>(nl);
                        ++nals;
                    }
                    if (nals == 0) { itemBitstreamCorrupt = true; return false; }
                } else if (itype == "av01") {
                    size_t op = 0, obus = 0;
                    while (op < pay.size()) {
                        uint8_t hdr = pay[op++];
                        if ((hdr & 0x80u) != 0) { itemBitstreamCorrupt = true; return false; }
                        if ((hdr & 0x04u) != 0) { if (op >= pay.size()) { itemBitstreamCorrupt = true; return false; } ++op; }
                        uint64_t oSz = pay.size() - op;
                        if ((hdr & 0x02u) != 0 && !::Explorer2::ByteIO::RdLeb128(pay.data(), pay.size(), op, oSz, 8)) { itemBitstreamCorrupt = true; return false; }
                        if (oSz > pay.size() - op) { itemBitstreamCorrupt = true; return false; }
                        op += static_cast<size_t>(oSz);
                        ++obus;
                    }
                    if (obus == 0) { itemBitstreamCorrupt = true; return false; }
                }

                if (itype == "unci" || rp.unc.present) {
                    ok = DecodeUncompressedHeifItem(pay.data(), pay.size(), rp.ispeW, rp.ispeH, rp.unc, rp.fullRange, rp.matrixCoeffs, dst);
                } else if (itype == "jpeg") {
                    ok = TryDecodeViaWicMemory(pay.data(), pay.size(), dst);
                } else if (itype == "avc1") {
                    ok = DecodeAvc1StillItem(pay.data(), pay.size(), rp.avcC, rp.fullRange, rp.matrixCoeffs, dst);
                } else if (itype == "hvc1") {
                    ok = DecodeHvc1StillItem(pay.data(), pay.size(), rp.hvcC, rp.fullRange, rp.matrixCoeffs, dst);
                } else if (itype == "av01") {
                    ok = DecodeAv01StillItem(pay.data(), pay.size(), rp.av1C, rp.fullRange, rp.matrixCoeffs, dst, &itemBitstreamCorrupt);
                }
            }
            if (!ok) return false;

            // Crop to ispe if coded macroblock/CTU padded slightly larger than ispe
            if (rp.ispeW > 0 && rp.ispeH > 0 && rp.ispeW <= dst.w && rp.ispeH <= dst.h &&
                (rp.ispeW != dst.w || rp.ispeH != dst.h))
            {
                std::vector<uint8_t> cropped(static_cast<size_t>(rp.ispeW) * rp.ispeH * 4);
                for (uint32_t y = 0; y < rp.ispeH; ++y) {
                    std::memcpy(&cropped[static_cast<size_t>(y) * rp.ispeW * 4],
                                &dst.rgba[static_cast<size_t>(y) * dst.w * 4],
                                static_cast<size_t>(rp.ispeW) * 4);
                }
                dst.w = rp.ispeW; dst.h = rp.ispeH;
                dst.rgba = std::move(cropped);
            }

            // Apply transformative properties (imir, irot) in exact ipma association order!
            for (const auto& xf : rp.xforms) {
                if (xf.first == 'm') ApplyMirrorRgba(dst, xf.second);
                else if (xf.first == 'r') ApplyRotateCcwRgba(dst, xf.second);
            }
            return true;
        };

        if (decodeItemRecursive(primaryItemId, finalImg, 0)) {
            // Composite auxiliary alpha item ('auxl') if present
            auto aIt = alphaItemForPrimary.find(primaryItemId);
            if (aIt != alphaItemForPrimary.end()) {
                DecodedRgbaTile alphaTile;
                if (decodeItemRecursive(aIt->second, alphaTile, 0) &&
                    alphaTile.w == finalImg.w && alphaTile.h == finalImg.h)
                {
                    size_t nPx = static_cast<size_t>(finalImg.w) * finalImg.h;
                    for (size_t i = 0; i < nPx; ++i) {
                        finalImg.rgba[i * 4 + 3] = alphaTile.rgba[i * 4 + 0];
                    }
                }
            }
        } else if (itemBitstreamCorrupt || !TryDecodeViaWicMemory(data, size, finalImg)) {
            return false;
        }
    }

    if (finalImg.w == 0 || finalImg.h == 0 || finalImg.rgba.size() < static_cast<size_t>(finalImg.w) * finalImg.h * 4) {
        return false;
    }

    // Convert RGBA8 -> premultiplied BGRA8 for Direct2D
    size_t nPx = static_cast<size_t>(finalImg.w) * finalImg.h;
    outInfo.width = finalImg.w;
    outInfo.height = finalImg.h;
    outInfo.origWidth = finalImg.w;
    outInfo.origHeight = finalImg.h;
    outInfo.channels = 4;
    outInfo.bitsPerChannel = 8;
    outInfo.bgraPixels.resize(nPx * 4);

    for (size_t i = 0; i < nPx; ++i) {
        uint8_t r = finalImg.rgba[i * 4 + 0];
        uint8_t g = finalImg.rgba[i * 4 + 1];
        uint8_t b = finalImg.rgba[i * 4 + 2];
        uint8_t a = finalImg.rgba[i * 4 + 3];
        WritePremulBGRA(&outInfo.bgraPixels[i * 4], r, g, b, a);
    }

    if (extLower == L".avif" || std::memcmp(majorBrand, "avif", 4) == 0 || std::memcmp(majorBrand, "avis", 4) == 0) {
        outInfo.formatName = L"AV1 Image File Format (.avif)";
    } else if (extLower == L".avci" || std::memcmp(majorBrand, "avci", 4) == 0) {
        outInfo.formatName = L"AVC in HEIF Still Image (.avci)";
    } else if (extLower == L".heic" || std::memcmp(majorBrand, "heic", 4) == 0 || std::memcmp(majorBrand, "heix", 4) == 0) {
        outInfo.formatName = L"HEVC High Efficiency Image (.heic)";
    } else {
        outInfo.formatName = L"ISO High Efficiency Image Container (.heif)";
    }
    outInfo.valid = true;
    return true;
}

} // namespace Formats
