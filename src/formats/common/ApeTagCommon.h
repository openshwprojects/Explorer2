#pragma once
// ApeTagCommon.h — the APEv2 tag that ends a WavPack, Monkey's Audio or True Audio file: its items as table rows.
// Included inside `namespace Explorer2` after DocFormatCommon.h.

namespace Formats {
namespace ApeTag {

// Adds one row (key, value) for every item of the APEv2 tag at the end of the file, or 128 bytes before the
// end when an ID3v1 tag follows it. Returns the bytes the tag takes, its header included; 0 when there is none.
inline uint64_t AppendApeV2Items(SourceBytes& source, uint64_t fileSize, SpreadsheetSheet& tagSh) {
    if (fileSize < 32) return 0;
    std::vector<uint8_t> fbuf;
    uint64_t footOff = fileSize - 32;
    const uint8_t* fp = source.Read(footOff, 32, fbuf);
    if (!fp || std::memcmp(fp, "APETAGEX", 8) != 0) {
        if (fileSize >= 160) {
            footOff = fileSize - 160;
            fp = source.Read(footOff, 32, fbuf);
        }
    }
    if (!fp || std::memcmp(fp, "APETAGEX", 8) != 0) return 0;

    const uint32_t tagSize   = ::Explorer2::ByteIO::RdU32LE(fp + 12); // items + 32-byte footer, without the header
    const uint32_t itemCnt   = ::Explorer2::ByteIO::RdU32LE(fp + 16);
    const uint32_t tagFlags  = ::Explorer2::ByteIO::RdU32LE(fp + 20);
    if (tagSize <= 32 || tagSize > 16u * 1024u * 1024u || footOff + 32 < tagSize) return 0;

    const uint64_t itemsOff = footOff + 32 - tagSize;
    const size_t itemsLen = tagSize - 32;
    std::vector<uint8_t> ibuf;
    const uint8_t* ip = source.Read(itemsOff, itemsLen, ibuf);
    if (!ip) return 0;

    size_t pos = 0;
    for (uint32_t i = 0; i < itemCnt && i < 512 && pos + 9 <= itemsLen; ++i) {
        const uint32_t valLen = ::Explorer2::ByteIO::RdU32LE(ip + pos);
        const uint32_t flags  = ::Explorer2::ByteIO::RdU32LE(ip + pos + 4);
        pos += 8;
        const size_t keyStart = pos;
        while (pos < itemsLen && ip[pos] != 0) ++pos;
        if (pos >= itemsLen) break;
        const std::string key(reinterpret_cast<const char*>(ip + keyStart), pos - keyStart);
        ++pos; // the NUL after the key
        if (valLen > itemsLen - pos) break;

        const uint32_t valType = (flags >> 1) & 0x03u; // 0 = UTF-8 text, 1 = binary, 2 = a link
        std::wstring valW;
        if (valType == 1) {
            valW = L"(binary " + PathUtils::FormatByteSize(valLen) + L") " + DetailStructuredDataDoc::HexBytes(ip + pos, valLen, 16);
        } else {
            std::string vs(reinterpret_cast<const char*>(ip + pos), std::min<size_t>(valLen, 1024));
            for (char& c : vs) if (c == '\0') c = ';'; // a list of values
            valW = PathUtils::Utf8ToWide(vs);
        }
        tagSh.rows.push_back({ PathUtils::Utf8ToWide(key), valW });
        pos += valLen;
    }
    return static_cast<uint64_t>(tagSize) + ((tagFlags & 0x80000000u) ? 32u : 0u);
}

} // namespace ApeTag
} // namespace Formats
