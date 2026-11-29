#pragma once
// AndroidResourceTableArsc.h — Android Compiled Resource Table (.arsc — RES_TABLE_TYPE 0x0002) Inspector

namespace Formats {

inline bool ParseAndroidResourceTableArsc(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    // ResTable_header: type=0x0002, headerSize=0x000C, totalSize, packageCount
    if (raw.size() < 40u) return false;
    const uint16_t rootType  = ByteIO::RdU16LE(raw.data() + 0u);
    const uint16_t rootHdrSz = ByteIO::RdU16LE(raw.data() + 2u);
    const uint32_t rootTotSz = ByteIO::RdU32LE(raw.data() + 4u);
    const uint32_t pkgCount  = ByteIO::RdU32LE(raw.data() + 8u);
    if (rootType != 0x0002u || rootHdrSz < 12u || rootTotSz < rootHdrSz || rootTotSz > raw.size()) return false;
    if (pkgCount == 0u || pkgCount > 256u) return false;

    AndroidResCommon::ResStringPool globalPool;
    SpreadsheetSheet resSh;
    resSh.name = L"ARSC_Resources";
    resSh.rows.push_back({ L"Resource ID", L"Package", L"Type", L"Name", L"Value" });

    size_t pos = rootHdrSz;
    while (rootTotSz - pos >= 8u && resSh.rows.size() < 5000u) {
        const uint16_t cType  = ByteIO::RdU16LE(raw.data() + pos + 0u);
        const uint16_t cHdrSz = ByteIO::RdU16LE(raw.data() + pos + 2u);
        const uint32_t cSize  = ByteIO::RdU32LE(raw.data() + pos + 4u);
        if (cHdrSz < 8u || cSize < cHdrSz || cSize > rootTotSz - pos) return false;

        const uint8_t* cp = raw.data() + pos;
        if (cType == 0x0001u) {
            if (!AndroidResCommon::ParseResStringPool(cp, cSize, globalPool)) return false;
        } else if (cType == 0x0200u && cHdrSz >= 284u && cSize >= cHdrSz) {
            // RES_TABLE_PACKAGE_TYPE
            const uint32_t pkgId     = ByteIO::RdU32LE(cp + 8u);
            const std::wstring pkgNm = ReaderText::DecodeUtf16Span(cp + 12u, 128u, false);
            const uint32_t typeStrOff= ByteIO::RdU32LE(cp + 268u);
            const uint32_t keyStrOff = ByteIO::RdU32LE(cp + 276u);

            AndroidResCommon::ResStringPool typePool, keyPool;
            if (typeStrOff >= cHdrSz && typeStrOff < cSize) {
                AndroidResCommon::ParseResStringPool(cp + typeStrOff, cSize - typeStrOff, typePool);
            }
            if (keyStrOff >= cHdrSz && keyStrOff < cSize) {
                AndroidResCommon::ParseResStringPool(cp + keyStrOff, cSize - keyStrOff, keyPool);
            }

            size_t subPos = cHdrSz;
            while (cSize - subPos >= 8u && resSh.rows.size() < 5000u) {
                const uint16_t st     = ByteIO::RdU16LE(cp + subPos + 0u);
                const uint16_t shdrSz = ByteIO::RdU16LE(cp + subPos + 2u);
                const uint32_t ssz    = ByteIO::RdU32LE(cp + subPos + 4u);
                if (shdrSz < 8u || ssz < shdrSz || ssz > cSize - subPos) break;

                if (st == 0x0201u && shdrSz >= 20u) {
                    // RES_TABLE_TYPE_TYPE: [hdr:8][id:u8][flags:u8][res:u16][entryCount:u32][entriesStart:u32][config...]
                    const uint8_t* tp       = cp + subPos;
                    const uint8_t  typeId   = tp[8u];
                    const uint8_t  tFlags   = tp[9u];
                    const uint32_t entryCnt = ByteIO::RdU32LE(tp + 12u);
                    const uint32_t entStart = ByteIO::RdU32LE(tp + 16u);
                    const bool isSparse     = (tFlags & 0x01u) != 0u;
                    const bool isOff16      = (tFlags & 0x02u) != 0u;
                    const size_t idxStride  = isSparse ? 8u : (isOff16 ? 2u : 4u);

                    std::wstring typeName = (typeId > 0u) ? typePool.Get(typeId - 1u) : L"type0";
                    if (typeName.empty()) typeName = L"type_" + std::to_wstring(typeId);

                    if (entStart >= shdrSz && entStart <= ssz &&
                        static_cast<uint64_t>(entryCnt) * idxStride <= entStart - shdrSz)
                    {
                        for (uint32_t e = 0u; e < entryCnt && resSh.rows.size() < 5000u; ++e) {
                            uint16_t entryId = static_cast<uint16_t>(e);
                            uint32_t relEntOff = 0xFFFFFFFFu;
                            const uint8_t* ip = tp + shdrSz + static_cast<size_t>(e) * idxStride;
                            if (isSparse) {
                                entryId   = ByteIO::RdU16LE(ip + 0u);
                                relEntOff = static_cast<uint32_t>(ByteIO::RdU16LE(ip + 2u)) * 4u;
                            } else if (isOff16) {
                                const uint16_t o16 = ByteIO::RdU16LE(ip);
                                if (o16 != 0xFFFFu) relEntOff = static_cast<uint32_t>(o16) * 4u;
                            } else {
                                relEntOff = ByteIO::RdU32LE(ip);
                            }
                            if (relEntOff == 0xFFFFFFFFu || relEntOff > ssz - entStart) continue;

                            const size_t eo = entStart + relEntOff;
                            if (ssz - eo < 16u) continue;
                            const uint16_t eSz    = ByteIO::RdU16LE(tp + eo + 0u);
                            const uint16_t eFlags = ByteIO::RdU16LE(tp + eo + 2u);
                            const uint32_t keyIdx = ByteIO::RdU32LE(tp + eo + 4u);
                            std::wstring keyName  = keyPool.Get(keyIdx);
                            if (keyName.empty()) keyName = L"entry_" + std::to_wstring(entryId);

                            std::wstring valStr;
                            if ((eFlags & 0x0001u) == 0u && eSz >= 8u && ssz - eo >= eSz + 8u) {
                                const uint8_t  vType = tp[eo + eSz + 3u];
                                const uint32_t vData = ByteIO::RdU32LE(tp + eo + eSz + 4u);
                                valStr = AndroidResCommon::FormatResValue(vType, vData, globalPool);
                            } else if ((eFlags & 0x0001u) != 0u && eSz >= 16u && ssz - eo >= eSz) {
                                const uint32_t mapCnt = ByteIO::RdU32LE(tp + eo + 12u);
                                valStr = L"(complex bag, " + std::to_wstring(mapCnt) + L" items)";
                            }

                            const uint32_t fullResId = ((pkgId & 0xFFu) << 24) | (static_cast<uint32_t>(typeId) << 16) | entryId;
                            wchar_t idHex[24]{};
                            swprintf_s(idHex, L"0x%08X", fullResId);
                            resSh.rows.push_back({ idHex, pkgNm, typeName, std::move(keyName), std::move(valStr) });
                        }
                    }
                }
                subPos += ssz;
            }
        }
        pos += cSize;
    }

    if (resSh.rows.size() <= 1u) return false;
    FinalizeSheetCols(resSh);
    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = L"Android Resource Table (.arsc)";
    out.sheets.push_back(std::move(resSh));
    out.valid = true;
    return true;
}

} // namespace Formats
