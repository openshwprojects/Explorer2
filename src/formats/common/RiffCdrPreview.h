#pragma once
// RiffCdrPreview.h — The preview picture (DISP chunk) of a RIFF CorelDRAW file
// Part of ImageFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailVectorAndRawImg {

inline bool WalkRiffCdrForDisp(
    const uint8_t* fileData, size_t fileSize,
    size_t startPos, size_t endPos, int depth,
    const std::wstring& label,
    ExtendedImageInfo& outInfo)
{
    if (depth > 8 || startPos + 8 > endPos || endPos > fileSize) return false;
    size_t pos = startPos;
    while (pos + 8 <= endPos) {
        const uint8_t* hdr = fileData + pos;
        uint32_t chunkLen = DetailLayeredAndHdrImg::RdU32LE(hdr + 4);
        size_t payloadPos = pos + 8;
        if (chunkLen > endPos - payloadPos) break;

        if (std::memcmp(hdr, "DISP", 4) == 0 && chunkLen >= 40) {
            const uint8_t* cp = fileData + payloadPos;
            // Corel RIFF DISP stores a 4-byte CF_DIB cfType prefix at +0 followed by BITMAPINFOHEADER at +4
            static const size_t kProbeOffsets[] = { 4, 0, 8, 2, 6, 10, 12 };
            for (size_t off : kProbeOffsets) {
                if (off + 40 <= chunkLen) {
                    if (DecodeDibBufferToInfo(cp + off, chunkLen - off, label, outInfo)) {
                        return true;
                    }
                }
            }
        } else if ((std::memcmp(hdr, "LIST", 4) == 0 || std::memcmp(hdr, "RIFF", 4) == 0) && chunkLen >= 4) {
            const uint8_t* subType = fileData + payloadPos;
            if (std::memcmp(subType, "cmpr", 4) == 0 && chunkLen > 4) {
                // CorelDRAW v7..X3 zlib-compressed RIFF sub-container:
                // Header inside 'cmpr': [compSz:u32LE, uncompSz:u32LE, blocksSz:u32LE, flags:u32LE, zlibStream...]
                // or direct zlib stream starting at +4 or +20 / +16 / +12.
                const uint8_t* cmprBody = subType + 4;
                size_t cmprAvail = chunkLen - 4;
                static const size_t kZlibOffsets[] = { 16, 12, 8, 4, 0, 20, 24 };
                for (size_t zOff : kZlibOffsets) {
                    if (zOff + 2 >= cmprAvail) continue;
                    const uint8_t* zp = cmprBody + zOff;
                    size_t zLen = cmprAvail - zOff;
                    if (zOff == 16 && cmprAvail >= 20) {
                        uint32_t declaredComp = DetailLayeredAndHdrImg::RdU32LE(cmprBody);
                        if (declaredComp >= 2 && declaredComp <= zLen) zLen = declaredComp;
                    }
                    std::vector<uint8_t> inflated;
                    if (InflateZlibOrRaw(zp, zLen, inflated, 64u * 1024u * 1024u) && inflated.size() >= 8) {
                        if (WalkRiffCdrForDisp(inflated.data(), inflated.size(), 0, inflated.size(), depth + 1, label, outInfo)) {
                            return true;
                        }
                        break;
                    }
                }
            } else {
                if (WalkRiffCdrForDisp(fileData, fileSize, payloadPos + 4, payloadPos + chunkLen, depth + 1, label, outInfo)) {
                    return true;
                }
            }
        } else if (std::memcmp(hdr, "cmpr", 4) == 0 && chunkLen > 6) {
            const uint8_t* cmprBody = fileData + payloadPos;
            static const size_t kZlibOffsets[] = { 16, 12, 8, 4, 0 };
            for (size_t zOff : kZlibOffsets) {
                if (zOff + 2 >= chunkLen) continue;
                std::vector<uint8_t> inflated;
                if (InflateZlibOrRaw(cmprBody + zOff, chunkLen - zOff, inflated, 64u * 1024u * 1024u) && inflated.size() >= 8) {
                    if (WalkRiffCdrForDisp(inflated.data(), inflated.size(), 0, inflated.size(), depth + 1, label, outInfo)) {
                        return true;
                    }
                    break;
                }
            }
        }

        size_t step = static_cast<size_t>(chunkLen) + (chunkLen & 1u);
        if (step > endPos - payloadPos) break;
        pos = payloadPos + step;
    }
    return false;
}

} // namespace DetailVectorAndRawImg
} // namespace Formats
