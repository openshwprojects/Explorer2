#pragma once
// AppleIwaStream.h — Apple IWA: the Snappy framing and the protobuf archive stream
// Part of DocFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailStructuredDataDoc {

inline bool UnframeIwaStream(const std::vector<uint8_t>& framed, std::vector<uint8_t>& outStream) {
    auto snappyDecompress = [](const uint8_t* src, size_t srcLen, std::vector<uint8_t>& dst) {
        return ::Explorer2::StreamCodecs::SnappyDecompress(src, srcLen, dst, 16 * 1024 * 1024, true);
    };
            outStream.clear();
            if (framed.size() < 4) return false;
            size_t pos = 0;
            size_t validChunks = 0;
            bool sawSnappyIdent = false;
            while (pos + 4 <= framed.size()) {
                const uint8_t chunkType = framed[pos];
                const uint32_t chunkLen = static_cast<uint32_t>(framed[pos + 1]) |
                                          (static_cast<uint32_t>(framed[pos + 2]) << 8) |
                                          (static_cast<uint32_t>(framed[pos + 3]) << 16);
                pos += 4;
                if (pos + chunkLen > framed.size()) return false;
                const uint8_t* payload = framed.data() + pos;
                if (chunkType == 0xFFu && chunkLen == 6u && std::memcmp(payload, "sNaPpY", 6) == 0) {
                    sawSnappyIdent = true;
                } else if (chunkType == 0x00u) {
                    std::vector<uint8_t> blk;
                    bool ok = snappyDecompress(payload, chunkLen, blk);
                    if (!ok && sawSnappyIdent && chunkLen > 4u) {
                        ok = snappyDecompress(payload + 4, chunkLen - 4u, blk);
                    }
                    if (!ok) return false;
                    if (outStream.size() + blk.size() > 32u * 1024u * 1024u) return false;
                    outStream.insert(outStream.end(), blk.begin(), blk.end());
                    ++validChunks;
                } else if (chunkType == 0x01u) {
                    const size_t crcSkip = (sawSnappyIdent && chunkLen >= 4u) ? 4u : 0u;
                    if (outStream.size() + (chunkLen - crcSkip) > 32u * 1024u * 1024u) return false;
                    outStream.insert(outStream.end(), payload + crcSkip, payload + chunkLen);
                    ++validChunks;
                } else {
                    return false;
                }
                pos += chunkLen;
            }
            return pos == framed.size() && validChunks > 0 && !outStream.empty();
}

inline bool ParseIwaProtobufStream(
    const std::vector<uint8_t>& decomp,
    const std::wstring& streamLabel,
    SpreadsheetSheet& sh,
    SpreadsheetSheet& cellsSh,
    size_t& validIwaFiles,
    size_t& validIwaObjects)
{
        auto pbSkip = [](const uint8_t* buf, size_t sz, size_t& p, uint8_t wt) -> bool {
            if (wt == 0u) { uint64_t v = 0; return DetailStructuredDataDoc::ReadVarint64(buf, sz, p, v); }
            if (wt == 1u) { if (p + 8u > sz) return false; p += 8u; return true; }
            if (wt == 2u) {
                uint64_t l = 0;
                if (!DetailStructuredDataDoc::ReadVarint64(buf, sz, p, l) || l > sz - p) return false;
                p += static_cast<size_t>(l);
                return true;
            }
            if (wt == 5u) { if (p + 4u > sz) return false; p += 4u; return true; }
            return false;
        };

        auto cleanIworkText = [](std::string_view utf8) -> std::vector<std::wstring> {
            // Strip U+FFFC (EF BF BC) object replacement markers and split paragraphs
            std::string cleaned;
            cleaned.reserve(utf8.size());
            for (size_t i = 0; i < utf8.size(); ++i) {
                const uint8_t b = static_cast<uint8_t>(utf8[i]);
                if (b == 0xEFu && i + 2 < utf8.size() &&
                    static_cast<uint8_t>(utf8[i + 1]) == 0xBFu && static_cast<uint8_t>(utf8[i + 2]) == 0xBCu)
                {
                    i += 2;
                    continue;
                }
                if (b == 0xE2u && i + 2 < utf8.size() &&
                    static_cast<uint8_t>(utf8[i + 1]) == 0x80u &&
                    (static_cast<uint8_t>(utf8[i + 2]) == 0xA8u || static_cast<uint8_t>(utf8[i + 2]) == 0xA9u))
                {
                    cleaned.push_back('\n');
                    i += 2;
                    continue;
                }
                if (b == '\r') {
                    if (i + 1 < utf8.size() && utf8[i + 1] == '\n') ++i;
                    cleaned.push_back('\n');
                } else if (b == '\n' || b == '\t' || b >= 0x20u) {
                    cleaned.push_back(static_cast<char>(b));
                }
            }
            std::vector<std::wstring> lines;
            size_t st = 0;
            while (st <= cleaned.size()) {
                size_t nl = cleaned.find('\n', st);
                std::string_view seg = (nl == std::string::npos)
                    ? std::string_view(cleaned).substr(st)
                    : std::string_view(cleaned).substr(st, nl - st);
                std::wstring w = PathUtils::Trim(PathUtils::Utf8ToWide(std::string(seg)));
                if (!w.empty()) lines.push_back(std::move(w));
                if (nl == std::string::npos) break;
                st = nl + 1;
            }
            return lines;
        };

                // Walk decompressed .iwa Protobuf stream: [archiveInfoLen: varint][ArchiveInfo][MessagePayloads...]
                size_t pos = 0;
                bool streamOk = true;
                size_t localObjs = 0;
                while (pos < decomp.size()) {
                    uint64_t aiLen = 0;
                    if (!DetailStructuredDataDoc::ReadVarint64(decomp.data(), decomp.size(), pos, aiLen) ||
                        aiLen == 0 || aiLen > decomp.size() - pos)
                    {
                        streamOk = false;
                        break;
                    }
                    const uint8_t* aiBuf = decomp.data() + pos;
                    const size_t aiSize = static_cast<size_t>(aiLen);
                    pos += aiSize;

                    uint64_t archiveId = 0;
                    struct MsgDesc { uint32_t type = 0; size_t length = 0; };
                    std::vector<MsgDesc> msgs;

                    size_t ap = 0;
                    while (ap < aiSize) {
                        uint64_t tag = 0;
                        if (!DetailStructuredDataDoc::ReadVarint64(aiBuf, aiSize, ap, tag) || tag == 0) { streamOk = false; break; }
                        const uint32_t fn = static_cast<uint32_t>(tag >> 3);
                        const uint8_t wt  = static_cast<uint8_t>(tag & 0x07u);
                        if (fn == 1 && wt == 0u) {
                            if (!DetailStructuredDataDoc::ReadVarint64(aiBuf, aiSize, ap, archiveId)) { streamOk = false; break; }
                        } else if (fn == 2 && wt == 2u) {
                            uint64_t miLen = 0;
                            if (!DetailStructuredDataDoc::ReadVarint64(aiBuf, aiSize, ap, miLen) || miLen > aiSize - ap) { streamOk = false; break; }
                            const uint8_t* miBuf = aiBuf + ap;
                            const size_t miSize = static_cast<size_t>(miLen);
                            ap += miSize;
                            MsgDesc md;
                            size_t mp = 0;
                            while (mp < miSize) {
                                uint64_t mtag = 0;
                                if (!DetailStructuredDataDoc::ReadVarint64(miBuf, miSize, mp, mtag) || mtag == 0) { streamOk = false; break; }
                                const uint32_t mfn = static_cast<uint32_t>(mtag >> 3);
                                const uint8_t mwt  = static_cast<uint8_t>(mtag & 0x07u);
                                if (mfn == 1 && mwt == 0u) {
                                    uint64_t tv = 0;
                                    if (!DetailStructuredDataDoc::ReadVarint64(miBuf, miSize, mp, tv)) { streamOk = false; break; }
                                    md.type = static_cast<uint32_t>(tv);
                                } else if (mfn == 3 && mwt == 0u) {
                                    uint64_t lv = 0;
                                    if (!DetailStructuredDataDoc::ReadVarint64(miBuf, miSize, mp, lv) || lv > decomp.size()) { streamOk = false; break; }
                                    md.length = static_cast<size_t>(lv);
                                } else if (!pbSkip(miBuf, miSize, mp, mwt)) {
                                    streamOk = false;
                                    break;
                                }
                            }
                            if (!streamOk) break;
                            msgs.push_back(md);
                        } else if (!pbSkip(aiBuf, aiSize, ap, wt)) {
                            streamOk = false;
                            break;
                        }
                    }
                    if (!streamOk) break;

                    for (const auto& md : msgs) {
                        if (md.length > decomp.size() - pos) { streamOk = false; break; }
                        const uint8_t* mPtr = decomp.data() + pos;
                        const size_t mLen = md.length;
                        pos += mLen;
                        ++localObjs;

                        // TSWP::StorageArchive (type 2001..2025): field 3 = repeated string text
                        if (md.type >= 2000u && md.type <= 2030u) {
                            size_t sp = 0;
                            while (sp < mLen) {
                                uint64_t stag = 0;
                                if (!DetailStructuredDataDoc::ReadVarint64(mPtr, mLen, sp, stag) || stag == 0) break;
                                const uint32_t sfn = static_cast<uint32_t>(stag >> 3);
                                const uint8_t swt  = static_cast<uint8_t>(stag & 0x07u);
                                if (sfn == 3 && swt == 2u) {
                                    uint64_t sLen = 0;
                                    if (!DetailStructuredDataDoc::ReadVarint64(mPtr, mLen, sp, sLen) || sLen > mLen - sp) break;
                                    std::string_view sv(reinterpret_cast<const char*>(mPtr + sp), static_cast<size_t>(sLen));
                                    sp += static_cast<size_t>(sLen);
                                    for (auto& line : cleanIworkText(sv)) {
                                        if (sh.rows.size() <= 500) {
                                            sh.rows.push_back({
                                                streamLabel,
                                                L"TSWP::StorageArchive (#" + std::to_wstring(archiveId) + L")",
                                                std::move(line)
                                            });
                                        }
                                    }
                                } else if (!pbSkip(mPtr, mLen, sp, swt)) {
                                    break;
                                }
                            }
                        }
                        // TST::TableDataList (type 6005 / 6201): field 3 = repeated ListEntry { key=1, string=3 / number=6 }
                        else if (md.type == 6005u || md.type == 6201u) {
                            size_t sp = 0;
                            while (sp < mLen) {
                                uint64_t stag = 0;
                                if (!DetailStructuredDataDoc::ReadVarint64(mPtr, mLen, sp, stag) || stag == 0) break;
                                const uint32_t sfn = static_cast<uint32_t>(stag >> 3);
                                const uint8_t swt  = static_cast<uint8_t>(stag & 0x07u);
                                if (sfn == 3 && swt == 2u) {
                                    uint64_t eLen = 0;
                                    if (!DetailStructuredDataDoc::ReadVarint64(mPtr, mLen, sp, eLen) || eLen > mLen - sp) break;
                                    const uint8_t* ePtr = mPtr + sp;
                                    const size_t eSz = static_cast<size_t>(eLen);
                                    sp += eSz;
                                    uint64_t key = 0;
                                    std::wstring cellVal;
                                    size_t ep = 0;
                                    while (ep < eSz) {
                                        uint64_t etag = 0;
                                        if (!DetailStructuredDataDoc::ReadVarint64(ePtr, eSz, ep, etag) || etag == 0) break;
                                        const uint32_t efn = static_cast<uint32_t>(etag >> 3);
                                        const uint8_t ewt  = static_cast<uint8_t>(etag & 0x07u);
                                        if (efn == 1 && ewt == 0u) {
                                            DetailStructuredDataDoc::ReadVarint64(ePtr, eSz, ep, key);
                                        } else if ((efn == 3 || efn == 8) && ewt == 2u) {
                                            uint64_t sl = 0;
                                            if (!DetailStructuredDataDoc::ReadVarint64(ePtr, eSz, ep, sl) || sl > eSz - ep) break;
                                            cellVal = PathUtils::Trim(PathUtils::Utf8ToWide(std::string(reinterpret_cast<const char*>(ePtr + ep), static_cast<size_t>(sl))));
                                            ep += static_cast<size_t>(sl);
                                        } else if (efn == 6 && ewt == 1u && ep + 8u <= eSz) {
                                            uint64_t bits = DetailStructuredDataDoc::RdU64LE(ePtr + ep);
                                            ep += 8u;
                                            double dv = 0.0;
                                            std::memcpy(&dv, &bits, 8);
                                            wchar_t dbuf[64] = {};
                                            swprintf_s(dbuf, L"%.6g", dv);
                                            cellVal = dbuf;
                                        } else if (!pbSkip(ePtr, eSz, ep, ewt)) {
                                            break;
                                        }
                                    }
                                    if (!cellVal.empty()) {
                                        if (cellsSh.rows.size() <= 500) {
                                            cellsSh.rows.push_back({ streamLabel, std::to_wstring(key), cellVal });
                                        }
                                        if (sh.rows.size() <= 500) {
                                            sh.rows.push_back({ streamLabel, L"TST::TableDataList [#" + std::to_wstring(key) + L"]", cellVal });
                                        }
                                    }
                                } else if (!pbSkip(mPtr, mLen, sp, swt)) {
                                    break;
                                }
                            }
                        }
                        // TST::TableModelArchive (6001) / TN::SheetArchive (2): extract table/sheet name
                        else if (md.type == 6001u || md.type == 2u) {
                            size_t sp = 0;
                            while (sp < mLen) {
                                uint64_t stag = 0;
                                if (!DetailStructuredDataDoc::ReadVarint64(mPtr, mLen, sp, stag) || stag == 0) break;
                                const uint32_t sfn = static_cast<uint32_t>(stag >> 3);
                                const uint8_t swt  = static_cast<uint8_t>(stag & 0x07u);
                                if (((md.type == 6001u && (sfn == 4u || sfn == 8u)) || (md.type == 2u && sfn == 1u)) && swt == 2u) {
                                    uint64_t sl = 0;
                                    if (!DetailStructuredDataDoc::ReadVarint64(mPtr, mLen, sp, sl) || sl > mLen - sp) break;
                                    if (sl > 0 && sl <= 256u && DetailStructuredDataDoc::IsMostlyPrintableUtf8(mPtr + sp, static_cast<size_t>(sl))) {
                                        std::wstring nm = PathUtils::Trim(PathUtils::Utf8ToWide(std::string(reinterpret_cast<const char*>(mPtr + sp), static_cast<size_t>(sl))));
                                        if (!nm.empty() && sh.rows.size() <= 500) {
                                            sh.rows.push_back({
                                                streamLabel,
                                                (md.type == 2u) ? L"TN::SheetArchive" : L"TST::TableModelArchive",
                                                std::move(nm)
                                            });
                                        }
                                    }
                                    sp += static_cast<size_t>(sl);
                                } else if (!pbSkip(mPtr, mLen, sp, swt)) {
                                    break;
                                }
                            }
                        }
                    }
                    if (!streamOk) break;
                }

                if (streamOk && localObjs > 0) {
                    ++validIwaFiles;
                    validIwaObjects += localObjs;
                }
    return streamOk && localObjs > 0;
}

} // namespace DetailStructuredDataDoc
} // namespace Formats
