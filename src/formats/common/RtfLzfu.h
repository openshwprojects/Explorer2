#pragma once
// RtfLzfu.h — Compressed RTF (LZFu) of Outlook messages
// Part of DocFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailMediaAndScoreDoc {

// MS-OXRTFCP: PR_RTF_COMPRESSED back to RTF. "LZFu" is LZ77 over a 4 KB dictionary that starts with a fixed RTF
// preamble (control byte, then 8 tokens: a literal byte, or a big-endian offset:12 / length-2:4 reference; a
// reference to the write position ends the stream); "MELA" is stored uncompressed.
inline bool DecompressRtfLzfu(const std::vector<uint8_t>& in, std::vector<uint8_t>& out) {
    out.clear();
    if (in.size() < 16) return false;
    const uint32_t compSize = DetailBinarySysDoc::RdU32LE(in.data());
    const uint32_t rawSize = DetailBinarySysDoc::RdU32LE(in.data() + 4);
    const uint32_t compType = DetailBinarySysDoc::RdU32LE(in.data() + 8);
    if (rawSize > 64u * 1024 * 1024) return false;
    const size_t end = std::min<size_t>(in.size(), static_cast<size_t>(compSize) + 4);
    if (compType == 0x414C454Du) { // "MELA"
        out.assign(in.begin() + 16, in.begin() + static_cast<std::ptrdiff_t>(std::min<size_t>(in.size(), 16 + static_cast<size_t>(rawSize))));
        return !out.empty();
    }
    if (compType != 0x75465A4Cu) return false; // "LZFu"
    static const char kPreamble[] =
        "{\\rtf1\\ansi\\mac\\deff0\\deftab720{\\fonttbl;}{\\f0\\fnil \\froman \\fswiss \\fmodern \\fscript \\fdecor MS Sans "
        "SerifSymbolArialTimes New RomanCourier{\\colortbl\\red0\\green0\\blue0\r\n\\par \\pard\\plain\\f0\\fs20\\b\\i\\u\\tab\\tx";
    static_assert(sizeof(kPreamble) - 1 == 207, "MS-OXRTFCP dictionary preamble is 207 bytes");
    uint8_t dict[4096] = {};
    std::memcpy(dict, kPreamble, 207);
    size_t wpos = 207;
    out.reserve(rawSize);
    size_t pos = 16;
    while (pos < end && out.size() < rawSize) {
        const uint8_t control = in[pos++];
        for (int bit = 0; bit < 8 && out.size() < rawSize; ++bit) {
            if ((control & (1u << bit)) == 0) {
                if (pos >= end) return !out.empty();
                const uint8_t ch = in[pos++];
                out.push_back(ch);
                dict[wpos] = ch;
                wpos = (wpos + 1) & 0xFFFu;
            } else {
                if (pos + 2 > end) return !out.empty();
                const uint16_t token = static_cast<uint16_t>((in[pos] << 8) | in[pos + 1]);
                pos += 2;
                const size_t offset = token >> 4, length = static_cast<size_t>(token & 0xFu) + 2;
                if (offset == wpos) return true; // the end marker
                for (size_t k = 0; k < length && out.size() < rawSize; ++k) {
                    const uint8_t ch = dict[(offset + k) & 0xFFFu];
                    out.push_back(ch);
                    dict[wpos] = ch;
                    wpos = (wpos + 1) & 0xFFFu;
                }
            }
        }
    }
    return !out.empty();
}

} // namespace DetailMediaAndScoreDoc
} // namespace Formats
