#pragma once
// AndroidBinaryXmlAxml.h — Android Compiled Binary XML (.axml — RES_XML_TYPE 0x0003) Inspector

namespace Formats {

inline bool ParseAndroidBinaryXmlAxml(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    // ResXMLTree_header: type=0x0003, headerSize=0x0008, totalSize
    if (raw.size() < 36u) return false;
    const uint16_t rootType  = ByteIO::RdU16LE(raw.data() + 0u);
    const uint16_t rootHdrSz = ByteIO::RdU16LE(raw.data() + 2u);
    const uint32_t rootTotSz = ByteIO::RdU32LE(raw.data() + 4u);
    if (rootType != 0x0003u || rootHdrSz != 8u || rootTotSz < 36u || rootTotSz > raw.size()) return false;

    AndroidResCommon::ResStringPool pool;
    std::vector<uint32_t> resIdMap;
    std::vector<std::wstring> elemStack;

    SpreadsheetSheet elSh;
    elSh.name = L"AXML_Elements";
    elSh.rows.push_back({ L"Element Path", L"Line", L"Attribute", L"Value" });

    size_t pos = rootHdrSz;
    size_t elemCount = 0u;
    while (rootTotSz - pos >= 8u && elSh.rows.size() < 5000u) {
        const uint16_t cType  = ByteIO::RdU16LE(raw.data() + pos + 0u);
        const uint16_t cHdrSz = ByteIO::RdU16LE(raw.data() + pos + 2u);
        const uint32_t cSize  = ByteIO::RdU32LE(raw.data() + pos + 4u);
        if (cHdrSz < 8u || cSize < cHdrSz || cSize > rootTotSz - pos) return false;

        const uint8_t* cp = raw.data() + pos;
        if (cType == 0x0001u) {
            if (!AndroidResCommon::ParseResStringPool(cp, cSize, pool)) return false;
        } else if (cType == 0x0180u) {
            // RES_XML_RESOURCE_MAP_TYPE: uint32_t android:attr resource IDs matching initial pool strings
            const size_t nIds = (cSize - cHdrSz) / 4u;
            resIdMap.resize(std::min<size_t>(nIds, 65536u));
            for (size_t i = 0; i < resIdMap.size(); ++i) {
                resIdMap[i] = ByteIO::RdU32LE(cp + cHdrSz + i * 4u);
            }
        } else if (cType == 0x0102u && cSize >= 36u) {
            // RES_XML_START_ELEMENT_TYPE: ResXMLTree_node(16) + ResXMLTree_attrExt(20) + ResXMLTree_attribute[]
            const uint32_t lineNo   = ByteIO::RdU32LE(cp + 8u);
            const uint32_t nameIdx  = ByteIO::RdU32LE(cp + 20u);
            const uint16_t attrStart= ByteIO::RdU16LE(cp + 24u);
            const uint16_t attrSize = ByteIO::RdU16LE(cp + 26u);
            const uint16_t attrCnt  = ByteIO::RdU16LE(cp + 28u);

            std::wstring tag = pool.Get(nameIdx);
            if (tag.empty()) tag = L"elem_" + std::to_wstring(nameIdx);
            if (elemStack.size() < 64u) elemStack.push_back(tag);
            ++elemCount;

            std::wstring fullPath;
            for (size_t k = 0; k < elemStack.size(); ++k) {
                if (k > 0u) fullPath += L"/";
                fullPath += elemStack[k];
            }

            const size_t attrBase = 16u + attrStart;
            if (attrCnt == 0u) {
                elSh.rows.push_back({ fullPath, std::to_wstring(lineNo), L"(element)", L"" });
            } else if (attrSize >= 20u && attrBase <= cSize && static_cast<uint64_t>(attrCnt) * attrSize <= cSize - attrBase) {
                for (uint16_t a = 0u; a < attrCnt && elSh.rows.size() < 5000u; ++a) {
                    const uint8_t* ap     = cp + attrBase + static_cast<size_t>(a) * attrSize;
                    const uint32_t aNameI = ByteIO::RdU32LE(ap + 4u);
                    const uint32_t rawStrI= ByteIO::RdU32LE(ap + 8u);
                    const uint8_t  valType= ap[15u];
                    const uint32_t valData= ByteIO::RdU32LE(ap + 16u);

                    std::wstring aName = pool.Get(aNameI);
                    if (aName.empty() && aNameI < resIdMap.size()) {
                        wchar_t ab[32]{};
                        swprintf_s(ab, L"attr_0x%08X", resIdMap[aNameI]);
                        aName = ab;
                    }
                    std::wstring aVal = (valType == 0x03u && rawStrI != 0xFFFFFFFFu)
                        ? pool.Get(rawStrI)
                        : AndroidResCommon::FormatResValue(valType, valData, pool);

                    elSh.rows.push_back({ fullPath, std::to_wstring(lineNo), std::move(aName), std::move(aVal) });
                }
            }
        } else if (cType == 0x0103u) {
            if (!elemStack.empty()) elemStack.pop_back();
        }
        pos += cSize;
    }

    if (elemCount == 0u || elSh.rows.size() <= 1u) return false;

    FinalizeSheetCols(elSh);
    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = L"Android Binary XML (.axml — " + std::to_wstring(elemCount) + L" elements)";
    out.sheets.push_back(std::move(elSh));
    out.valid = true;
    return true;
}

} // namespace Formats
