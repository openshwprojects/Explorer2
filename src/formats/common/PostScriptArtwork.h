#pragma once
// PostScriptArtwork.h — EPS, PostScript and PDF-based artwork: the stored previews, the boxes and the drawing itself
// Part of ImageFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailVectorAndRawImg {

inline bool DecodeEpsiHexPreview(std::string_view sv, const std::wstring& label, ExtendedImageInfo& outInfo) {
    size_t bp = sv.find("%%BeginPreview:");
    if (bp == std::string_view::npos) return false;
    size_t lineEnd = sv.find_first_of("\r\n", bp);
    if (lineEnd == std::string_view::npos) return false;

    float hdrVals[4] = {};
    if (ParseFloatsFromSv(sv.substr(bp + 15, lineEnd - (bp + 15)), hdrVals, 4) < 3) return false;
    int pw = static_cast<int>(hdrVals[0]);
    int ph = static_cast<int>(hdrVals[1]);
    int pdepth = static_cast<int>(hdrVals[2]);
    if (pw <= 0 || ph <= 0 || pw > 4096 || ph > 4096) return false;
    if (pdepth != 1 && pdepth != 2 && pdepth != 4 && pdepth != 8) return false;

    size_t ep = sv.find("%%EndPreview", lineEnd);
    if (ep == std::string_view::npos) ep = std::min(sv.size(), lineEnd + static_cast<size_t>(pw) * ph * 4u + 4096u);

    const size_t rowBytes = (static_cast<size_t>(pw) * static_cast<size_t>(pdepth) + 7u) / 8u;
    const size_t totalBytes = rowBytes * static_cast<size_t>(ph);
    std::vector<uint8_t> raw;
    raw.reserve(totalBytes);

    int hiNib = -1;
    for (size_t i = lineEnd; i < ep && raw.size() < totalBytes; ++i) {
        char c = sv[i];
        int nib = -1;
        if (c >= '0' && c <= '9') nib = c - '0';
        else if (c >= 'a' && c <= 'f') nib = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') nib = c - 'A' + 10;
        if (nib >= 0) {
            if (hiNib < 0) hiNib = nib;
            else {
                raw.push_back(static_cast<uint8_t>((hiNib << 4) | nib));
                hiNib = -1;
            }
        }
    }
    if (raw.size() < totalBytes) return false;

    outInfo.width = static_cast<uint32_t>(pw);
    outInfo.height = static_cast<uint32_t>(ph);
    outInfo.origWidth = static_cast<uint32_t>(pw);
    outInfo.origHeight = static_cast<uint32_t>(ph);
    outInfo.channels = 4;
    outInfo.bitsPerChannel = 8;
    outInfo.formatName = label;
    outInfo.bgraPixels.resize(static_cast<size_t>(pw) * ph * 4u);

    const uint32_t maxVal = (1u << pdepth) - 1u;
    for (int y = 0; y < ph; ++y) {
        const uint8_t* rp = &raw[static_cast<size_t>(y) * rowBytes];
        for (int x = 0; x < pw; ++x) {
            uint32_t bitPos = static_cast<uint32_t>(x * pdepth);
            uint32_t byteIdx = bitPos >> 3;
            uint32_t shift = 8u - static_cast<uint32_t>(pdepth) - (bitPos & 7u);
            uint32_t v = (rp[byteIdx] >> shift) & maxVal;
            // Per Adobe EPSF 3.0 spec: 1-bit EPSI uses 0=white, 1=black; 2/4/8-bit uses 0=black, max=white
            uint8_t g = (pdepth == 1)
                ? static_cast<uint8_t>(v ? 0 : 255)
                : static_cast<uint8_t>((v * 255u) / maxVal);
            uint8_t* dst = &outInfo.bgraPixels[(static_cast<size_t>(y) * pw + x) * 4u];
            dst[0] = g; dst[1] = g; dst[2] = g; dst[3] = 255;
        }
    }
    outInfo.valid = true;
    return true;
}

inline bool ExtractPdfBox(std::string_view sv, const char* boxName, float outBox[4]) {
    size_t p = sv.find(boxName);
    if (p == std::string_view::npos) return false;
    size_t lb = sv.find('[', p);
    size_t rb = (lb != std::string_view::npos) ? sv.find(']', lb) : std::string_view::npos;
    if (lb == std::string_view::npos || rb == std::string_view::npos || rb - lb > 128) return false;
    float vals[4] = {};
    if (ParseFloatsFromSv(sv.substr(lb + 1, rb - lb - 1), vals, 4) == 4 && vals[2] > vals[0] && vals[3] > vals[1]) {
        outBox[0] = vals[0]; outBox[1] = vals[1]; outBox[2] = vals[2]; outBox[3] = vals[3];
        return true;
    }
    return false;
}


inline bool DecodePsOrPdfArtwork(const uint8_t* data, size_t size, const std::wstring& label, ExtendedImageInfo& outInfo) {
    if (size < 8) return false;
    const uint8_t* workData = data;
    size_t workSize = size;

    bool isDosEps = false;
    uint32_t dosWmfStart = 0, dosWmfLen = 0, dosTiffStart = 0, dosTiffLen = 0;

    // 1. DOS Binary EPS Header (C5 D0 D3 C6): [psStart:4][psLen:4][wmfStart:4][wmfLen:4][tiffStart:4][tiffLen:4]
    if (size >= 30 && data[0] == 0xC5 && data[1] == 0xD0 && data[2] == 0xD3 && data[3] == 0xC6) {
        isDosEps = true;
        uint32_t psStart = DetailLayeredAndHdrImg::RdU32LE(data + 4);
        uint32_t psLen   = DetailLayeredAndHdrImg::RdU32LE(data + 8);
        dosWmfStart      = DetailLayeredAndHdrImg::RdU32LE(data + 12);
        dosWmfLen        = DetailLayeredAndHdrImg::RdU32LE(data + 16);
        dosTiffStart     = DetailLayeredAndHdrImg::RdU32LE(data + 20);
        dosTiffLen       = DetailLayeredAndHdrImg::RdU32LE(data + 24);

        auto tryDosEmbeddedPreviews = [&]() -> bool {
            if (dosTiffLen >= 16 && static_cast<uint64_t>(dosTiffStart) + dosTiffLen <= size) {
                if (DetailVectorAndRawImg::ParseTiffRawIfds(data + dosTiffStart, dosTiffLen, label, outInfo)) return true;
                if (DetailLayeredAndHdrImg::DecodeEmbeddedWicBuffer(data + dosTiffStart, dosTiffLen, label, outInfo)) return true;
            }
            if (dosWmfLen >= 16 && static_cast<uint64_t>(dosWmfStart) + dosWmfLen <= size) {
                if (DecodeWindowsWmf(data + dosWmfStart, dosWmfLen, 0, outInfo)) {
                    outInfo.formatName = label;
                    return true;
                }
            }
            return false;
        };

        if (psLen > 0 && static_cast<uint64_t>(psStart) + psLen <= size) {
            workData = data + psStart;
            workSize = psLen;
        } else {
            return tryDosEmbeddedPreviews();
        }
    }

    auto tryDosPreviewFallback = [&]() -> bool {
        if (!isDosEps) return false;
        if (dosTiffLen >= 16 && static_cast<uint64_t>(dosTiffStart) + dosTiffLen <= size) {
            if (DetailVectorAndRawImg::ParseTiffRawIfds(data + dosTiffStart, dosTiffLen, label, outInfo)) return true;
            if (DetailLayeredAndHdrImg::DecodeEmbeddedWicBuffer(data + dosTiffStart, dosTiffLen, label, outInfo)) return true;
        }
        if (dosWmfLen >= 16 && static_cast<uint64_t>(dosWmfStart) + dosWmfLen <= size) {
            if (DecodeWindowsWmf(data + dosWmfStart, dosWmfLen, 0, outInfo)) {
                outInfo.formatName = label;
                return true;
            }
        }
        return false;
    };

    const bool isPdf = (workSize >= 5 && std::memcmp(workData, "%PDF-", 5) == 0);
    std::string inflatedPdfOps;
    ExtendedImageInfo pdfImageFallback;
    bool hasExplicitBox = false;
    float bx0 = 0.0f, by0 = 0.0f, bx1 = 400.0f, by1 = 300.0f;

    // 2. PDF-based .ai / EPS container: parse xref & indirect objects (/Type /Page -> /Contents & /Resources /XObject Form/Image)
    if (isPdf) {
        const size_t pdfLimit = std::min<size_t>(workSize, 16u * 1024u * 1024u);
        std::string_view fullPdfSv(reinterpret_cast<const char*>(workData), pdfLimit);

        struct PdfObjSlice {
            uint32_t objNum = 0;
            std::string_view body; // between "N G obj" and "endobj"
            std::string_view dict; // "<< ... >>" header before stream (or whole dict)
            bool hasStream = false;
            size_t streamStart = 0;
            size_t streamLen = 0;
        };
        std::unordered_map<uint32_t, PdfObjSlice> pdfObjs;

        auto parseObjAt = [&](size_t objHdrPos, uint32_t knownObjNum) {
            size_t kwObj = fullPdfSv.find("obj", objHdrPos);
            if (kwObj == std::string_view::npos || kwObj - objHdrPos > 48) return;
            size_t bodyStart = kwObj + 3;
            size_t endObj = fullPdfSv.find("endobj", bodyStart);
            if (endObj == std::string_view::npos) endObj = fullPdfSv.size();
            PdfObjSlice s;
            s.objNum = knownObjNum;
            s.body = fullPdfSv.substr(bodyStart, endObj - bodyStart);

            size_t stRel = std::string_view::npos;
            size_t searchPos = 0;
            while (searchPos < s.body.size()) {
                size_t p = s.body.find("stream", searchPos);
                if (p == std::string_view::npos) break;
                char prev = (p > 0) ? s.body[p - 1] : ' ';
                char next = (p + 6 < s.body.size()) ? s.body[p + 6] : '\0';
                if (!((prev >= 'A' && prev <= 'Z') || (prev >= 'a' && prev <= 'z') || prev == '/') &&
                    (next == '\r' || next == '\n'))
                {
                    stRel = p;
                    break;
                }
                searchPos = p + 6;
            }

            if (stRel != std::string_view::npos) {
                size_t d0 = s.body.find("<<");
                s.dict = (d0 != std::string_view::npos && d0 < stRel) ? s.body.substr(d0, stRel - d0) : s.body.substr(0, stRel);
                size_t ds = bodyStart + stRel + 6;
                if (ds < fullPdfSv.size() && fullPdfSv[ds] == '\r') ++ds;
                if (ds < fullPdfSv.size() && fullPdfSv[ds] == '\n') ++ds;
                size_t endSt = fullPdfSv.find("endstream", ds);
                if (endSt != std::string_view::npos && endSt <= endObj) {
                    size_t de = endSt;
                    if (de > ds && fullPdfSv[de - 1] == '\n') --de;
                    if (de > ds && fullPdfSv[de - 1] == '\r') --de;
                    s.hasStream = true;
                    s.streamStart = ds;
                    s.streamLen = (de > ds) ? (de - ds) : 0;
                }
            } else {
                size_t d0 = s.body.find("<<");
                s.dict = (d0 != std::string_view::npos) ? s.body.substr(d0) : s.body;
            }
            pdfObjs[knownObjNum] = s;
        };

        // First walk explicit `xref` table offsets if present
        size_t xrefPos = fullPdfSv.rfind("xref");
        if (xrefPos != std::string_view::npos) {
            size_t xp = xrefPos + 4;
            while (xp < fullPdfSv.size() && (fullPdfSv[xp] == ' ' || fullPdfSv[xp] == '\r' || fullPdfSv[xp] == '\n' || fullPdfSv[xp] == '\t')) ++xp;
            while (xp < fullPdfSv.size() && fullPdfSv[xp] >= '0' && fullPdfSv[xp] <= '9') {
                size_t lineEnd = fullPdfSv.find_first_of("\r\n", xp);
                if (lineEnd == std::string_view::npos) break;
                float hdrNums[2] = {};
                if (DetailVectorAndRawImg::ParseFloatsFromSv(fullPdfSv.substr(xp, lineEnd - xp), hdrNums, 2) < 2) break;
                uint32_t firstId = static_cast<uint32_t>(hdrNums[0]);
                uint32_t count = std::min<uint32_t>(static_cast<uint32_t>(hdrNums[1]), 65536u);
                xp = lineEnd;
                while (xp < fullPdfSv.size() && (fullPdfSv[xp] == '\r' || fullPdfSv[xp] == '\n')) ++xp;
                for (uint32_t idx = 0; idx < count && xp + 18 <= fullPdfSv.size(); ++idx) {
                    size_t el = fullPdfSv.find_first_of("\r\n", xp);
                    if (el == std::string_view::npos) el = fullPdfSv.size();
                    std::string_view entry = fullPdfSv.substr(xp, el - xp);
                    xp = el;
                    while (xp < fullPdfSv.size() && (fullPdfSv[xp] == '\r' || fullPdfSv[xp] == '\n')) ++xp;
                    if (entry.size() >= 17 && entry.find('n') != std::string_view::npos) {
                        int32_t off = DetailVectorAndRawImg::ParseAsciiIntOrZero(entry.substr(0, 10));
                        if (off > 0 && static_cast<size_t>(off) + 8 < fullPdfSv.size()) {
                            parseObjAt(static_cast<size_t>(off), firstId + idx);
                        }
                    }
                }
            }
        }

        // Also scan top-level `<objNum> <genNum> obj` definitions (covers linearized / hand-crafted / updated PDFs)
        {
            size_t p = 0;
            while (p < fullPdfSv.size()) {
                while (p < fullPdfSv.size() && (fullPdfSv[p] < '0' || fullPdfSv[p] > '9')) ++p;
                if (p >= fullPdfSv.size()) break;
                if (p > 0) {
                    char prev = fullPdfSv[p - 1];
                    if ((prev >= 'A' && prev <= 'Z') || (prev >= 'a' && prev <= 'z') || prev == '/' || prev == '.') {
                        while (p < fullPdfSv.size() && fullPdfSv[p] >= '0' && fullPdfSv[p] <= '9') ++p;
                        continue;
                    }
                }
                size_t n1Start = p;
                uint64_t objId = 0;
                while (p < fullPdfSv.size() && fullPdfSv[p] >= '0' && fullPdfSv[p] <= '9') {
                    objId = objId * 10u + static_cast<uint64_t>(fullPdfSv[p++] - '0');
                    if (objId > 1000000ull) break;
                }
                if (objId == 0 || objId > 1000000ull || p >= fullPdfSv.size() || (fullPdfSv[p] != ' ' && fullPdfSv[p] != '\t')) continue;
                while (p < fullPdfSv.size() && (fullPdfSv[p] == ' ' || fullPdfSv[p] == '\t')) ++p;
                size_t gStart = p;
                while (p < fullPdfSv.size() && fullPdfSv[p] >= '0' && fullPdfSv[p] <= '9') ++p;
                if (p == gStart || p >= fullPdfSv.size() || (fullPdfSv[p] != ' ' && fullPdfSv[p] != '\t' && fullPdfSv[p] != '\r' && fullPdfSv[p] != '\n')) continue;
                size_t wsEnd = p;
                while (wsEnd < fullPdfSv.size() && (fullPdfSv[wsEnd] == ' ' || fullPdfSv[wsEnd] == '\t' || fullPdfSv[wsEnd] == '\r' || fullPdfSv[wsEnd] == '\n')) ++wsEnd;
                if (wsEnd + 3 <= fullPdfSv.size() && fullPdfSv.substr(wsEnd, 3) == "obj") {
                    char after = (wsEnd + 3 < fullPdfSv.size()) ? fullPdfSv[wsEnd + 3] : ' ';
                    if (after == ' ' || after == '\t' || after == '\r' || after == '\n' || after == '<' || after == '[') {
                        uint32_t oid = static_cast<uint32_t>(objId);
                        if (pdfObjs.find(oid) == pdfObjs.end()) {
                            parseObjAt(n1Start, oid);
                        }
                        auto it = pdfObjs.find(oid);
                        if (it != pdfObjs.end() && it->second.hasStream) {
                            p = it->second.streamStart + it->second.streamLen;
                            continue;
                        }
                    }
                }
            }
        }

        auto decodeStreamBytes = [&](const PdfObjSlice& obj, std::vector<uint8_t>& outBytes) -> bool {
            if (!obj.hasStream || obj.streamLen == 0 || obj.streamStart + obj.streamLen > workSize) return false;
            const uint8_t* sp = workData + obj.streamStart;
            if (obj.dict.find("/FlateDecode") != std::string_view::npos) {
                return DetailVectorAndRawImg::InflateZlibOrRaw(sp, obj.streamLen, outBytes, 16u * 1024u * 1024u);
            }
            outBytes.assign(sp, sp + obj.streamLen);
            return true;
        };

        // Unpack PDF 1.5+ /Type /ObjStm compressed object streams if any exist
        std::vector<uint32_t> objStmIds;
        for (const auto& kv : pdfObjs) {
            if (kv.second.hasStream && kv.second.dict.find("/ObjStm") != std::string_view::npos) {
                objStmIds.push_back(kv.first);
            }
        }
        for (uint32_t osId : objStmIds) {
            std::vector<uint8_t> dec;
            const auto& os = pdfObjs[osId];
            if (!decodeStreamBytes(os, dec) || dec.empty()) continue;
            auto parseDictInt = [&](std::string_view d, std::string_view key) -> int {
                size_t kp = d.find(key);
                if (kp == std::string_view::npos) return 0;
                return DetailVectorAndRawImg::ParseAsciiIntOrZero(d.substr(kp + key.size()));
            };
            int nObjs = parseDictInt(os.dict, "/N");
            int firstOff = parseDictInt(os.dict, "/First");
            if (nObjs <= 0 || nObjs > 4096 || firstOff <= 0 || static_cast<size_t>(firstOff) >= dec.size()) continue;
            // Keep uncompressed text backing in inflated buffer? Only needed for Page/Resources metadata:
            std::string_view headerSv(reinterpret_cast<const char*>(dec.data()), static_cast<size_t>(firstOff));
            std::vector<float> pairs(static_cast<size_t>(nObjs) * 2u, 0.0f);
            size_t got = DetailVectorAndRawImg::ParseFloatsFromSv(headerSv, pairs.data(), pairs.size());
            for (size_t i = 0; i + 1 < got; i += 2) {
                uint32_t subId = static_cast<uint32_t>(pairs[i]);
                size_t relOff = static_cast<size_t>(std::max(0.0f, pairs[i + 1]));
                size_t nextRel = (i + 3 < got) ? static_cast<size_t>(std::max(0.0f, pairs[i + 3])) : (dec.size() - static_cast<size_t>(firstOff));
                size_t absStart = static_cast<size_t>(firstOff) + relOff;
                size_t absEnd = std::min(dec.size(), static_cast<size_t>(firstOff) + nextRel);
                if (absStart < absEnd && pdfObjs.find(subId) == pdfObjs.end()) {
                    // Check for Page boxes directly
                    std::string_view subSv(reinterpret_cast<const char*>(dec.data()) + absStart, absEnd - absStart);
                    float pbox[4] = {};
                    if (!hasExplicitBox &&
                        (DetailVectorAndRawImg::ExtractPdfBox(subSv, "/ArtBox", pbox) ||
                         DetailVectorAndRawImg::ExtractPdfBox(subSv, "/CropBox", pbox) ||
                         DetailVectorAndRawImg::ExtractPdfBox(subSv, "/MediaBox", pbox)))
                    {
                        bx0 = pbox[0]; by0 = pbox[1]; bx1 = pbox[2]; by1 = pbox[3];
                        hasExplicitBox = true;
                    }
                }
            }
        }

        auto extractRefsFromValue = [&](std::string_view sv, std::string_view key, std::vector<uint32_t>& outRefs) {
            size_t kp = sv.find(key);
            if (kp == std::string_view::npos) return;
            size_t p = kp + key.size();
            while (p < sv.size() && (sv[p] == ' ' || sv[p] == '\t' || sv[p] == '\r' || sv[p] == '\n')) ++p;
            if (p >= sv.size()) return;
            std::string_view target = sv.substr(p, std::min<size_t>(sv.size() - p, 512u));
            if (target[0] == '[') {
                size_t rb = target.find(']');
                if (rb != std::string_view::npos) target = target.substr(1, rb - 1);
            } else if (target.size() >= 2 && target[0] == '<' && target[1] == '<') {
                int depth = 0;
                size_t endD = 0;
                for (; endD + 1 < target.size(); ++endD) {
                    if (target[endD] == '<' && target[endD + 1] == '<') { ++depth; ++endD; }
                    else if (target[endD] == '>' && target[endD + 1] == '>') {
                        --depth; ++endD;
                        if (depth <= 0) { ++endD; break; }
                    }
                }
                target = target.substr(0, endD);
            } else {
                // Single indirect ref: N G R
                size_t rPos = target.find('R');
                if (rPos != std::string_view::npos && rPos < 32) target = target.substr(0, rPos + 1);
                else return;
            }

            size_t q = 0;
            while (q < target.size()) {
                while (q < target.size() && (target[q] < '0' || target[q] > '9')) ++q;
                if (q >= target.size()) break;
                uint32_t n1 = static_cast<uint32_t>(DetailVectorAndRawImg::ParseAsciiIntOrZero(target.substr(q)));
                while (q < target.size() && target[q] >= '0' && target[q] <= '9') ++q;
                while (q < target.size() && (target[q] == ' ' || target[q] == '\t' || target[q] == '\r' || target[q] == '\n')) ++q;
                if (q >= target.size() || target[q] < '0' || target[q] > '9') continue;
                while (q < target.size() && target[q] >= '0' && target[q] <= '9') ++q;
                while (q < target.size() && (target[q] == ' ' || target[q] == '\t' || target[q] == '\r' || target[q] == '\n')) ++q;
                if (q < target.size() && target[q] == 'R' && n1 > 0) {
                    outRefs.push_back(n1);
                    ++q;
                }
            }
        };

        auto tryDecodeImageXObj = [&](const PdfObjSlice& obj) {
            if (pdfImageFallback.valid || !obj.hasStream || obj.streamLen == 0) return;
            const uint8_t* sp = workData + obj.streamStart;
            if (DetailLayeredAndHdrImg::DecodeEmbeddedWicBuffer(sp, obj.streamLen, label, pdfImageFallback)) {
                return;
            }
            std::vector<uint8_t> imgBytes;
            const uint8_t* rawPix = sp;
            size_t rawPixLen = obj.streamLen;
            if (obj.dict.find("/FlateDecode") != std::string_view::npos &&
                DetailVectorAndRawImg::InflateZlibOrRaw(sp, obj.streamLen, imgBytes, 32u * 1024u * 1024u))
            {
                rawPix = imgBytes.data();
                rawPixLen = imgBytes.size();
            }
            auto parseDictInt = [&](std::string_view key) -> int {
                size_t kp = obj.dict.find(key);
                if (kp == std::string_view::npos) return 0;
                return DetailVectorAndRawImg::ParseAsciiIntOrZero(obj.dict.substr(kp + key.size()));
            };
            int iw = parseDictInt("/Width");
            int ih = parseDictInt("/Height");
            int ibpc = parseDictInt("/BitsPerComponent");
            if (ibpc == 0) ibpc = 8;
            int ich = (obj.dict.find("/DeviceGray") != std::string_view::npos) ? 1 :
                      (obj.dict.find("/DeviceCMYK") != std::string_view::npos) ? 4 : 3;
            if (iw > 0 && ih > 0 && iw <= 4096 && ih <= 4096 && ibpc == 8 &&
                rawPixLen >= static_cast<size_t>(iw) * ih * ich)
            {
                pdfImageFallback.width = static_cast<uint32_t>(iw);
                pdfImageFallback.height = static_cast<uint32_t>(ih);
                pdfImageFallback.origWidth = static_cast<uint32_t>(iw);
                pdfImageFallback.origHeight = static_cast<uint32_t>(ih);
                pdfImageFallback.channels = 4;
                pdfImageFallback.bitsPerChannel = 8;
                pdfImageFallback.formatName = label;
                pdfImageFallback.bgraPixels.resize(static_cast<size_t>(iw) * ih * 4u);
                for (size_t px = 0; px < static_cast<size_t>(iw) * ih; ++px) {
                    uint8_t r = 0, g = 0, b = 0;
                    if (ich == 1) { r = g = b = rawPix[px]; }
                    else if (ich == 3) { r = rawPix[px * 3 + 0]; g = rawPix[px * 3 + 1]; b = rawPix[px * 3 + 2]; }
                    else {
                        uint32_t c = 255u - rawPix[px * 4 + 0], m = 255u - rawPix[px * 4 + 1];
                        uint32_t yv = 255u - rawPix[px * 4 + 2], k = 255u - rawPix[px * 4 + 3];
                        r = static_cast<uint8_t>((c * k) / 255u);
                        g = static_cast<uint8_t>((m * k) / 255u);
                        b = static_cast<uint8_t>((yv * k) / 255u);
                    }
                    pdfImageFallback.bgraPixels[px * 4 + 0] = b;
                    pdfImageFallback.bgraPixels[px * 4 + 1] = g;
                    pdfImageFallback.bgraPixels[px * 4 + 2] = r;
                    pdfImageFallback.bgraPixels[px * 4 + 3] = 255;
                }
                pdfImageFallback.valid = true;
            }
        };

        // Locate the first /Type /Page object (not /Pages!)
        const PdfObjSlice* pageObj = nullptr;
        uint32_t bestPageId = 0xFFFFFFFFu;
        for (const auto& kv : pdfObjs) {
            std::string_view d = kv.second.dict;
            size_t tp = 0;
            while ((tp = d.find("/Page", tp)) != std::string_view::npos) {
                char next = (tp + 5 < d.size()) ? d[tp + 5] : ' ';
                if (next != 's' && next != 'L' && next != 'M' && !((next >= 'a' && next <= 'z') || (next >= 'A' && next <= 'Z'))) {
                    if (kv.first < bestPageId) {
                        bestPageId = kv.first;
                        pageObj = &kv.second;
                    }
                    break;
                }
                tp += 5;
            }
        }

        auto extractBoxFromDictOrParent = [&](const PdfObjSlice* pg) {
            float pdfBox[4] = {};
            if (pg && (DetailVectorAndRawImg::ExtractPdfBox(pg->dict, "/ArtBox", pdfBox) ||
                       DetailVectorAndRawImg::ExtractPdfBox(pg->dict, "/CropBox", pdfBox) ||
                       DetailVectorAndRawImg::ExtractPdfBox(pg->dict, "/MediaBox", pdfBox)))
            {
                bx0 = pdfBox[0]; by0 = pdfBox[1]; bx1 = pdfBox[2]; by1 = pdfBox[3];
                hasExplicitBox = true;
                return;
            }
            if (DetailVectorAndRawImg::ExtractPdfBox(fullPdfSv, "/ArtBox", pdfBox) ||
                DetailVectorAndRawImg::ExtractPdfBox(fullPdfSv, "/CropBox", pdfBox) ||
                DetailVectorAndRawImg::ExtractPdfBox(fullPdfSv, "/MediaBox", pdfBox))
            {
                bx0 = pdfBox[0]; by0 = pdfBox[1]; bx1 = pdfBox[2]; by1 = pdfBox[3];
                hasExplicitBox = true;
            }
        };
        extractBoxFromDictOrParent(pageObj);

        std::vector<uint32_t> visitedObjs;
        auto markVisited = [&](uint32_t id) -> bool {
            if (std::find(visitedObjs.begin(), visitedObjs.end(), id) != visitedObjs.end()) return false;
            visitedObjs.push_back(id);
            return true;
        };

        std::function<void(uint32_t, int)> appendStreamOrForm = [&](uint32_t id, int depth) {
            if (depth > 6 || !markVisited(id) || inflatedPdfOps.size() >= 8u * 1024u * 1024u) return;
            auto it = pdfObjs.find(id);
            if (it == pdfObjs.end()) return;
            const PdfObjSlice& obj = it->second;
            if (!obj.hasStream) {
                // Could be an indirect array of content stream refs: [ 5 0 R 6 0 R ]
                std::vector<uint32_t> subRefs;
                size_t q = 0;
                while (q < obj.body.size()) {
                    while (q < obj.body.size() && (obj.body[q] < '0' || obj.body[q] > '9')) ++q;
                    if (q >= obj.body.size()) break;
                    uint32_t n1 = static_cast<uint32_t>(DetailVectorAndRawImg::ParseAsciiIntOrZero(obj.body.substr(q)));
                    while (q < obj.body.size() && obj.body[q] >= '0' && obj.body[q] <= '9') ++q;
                    while (q < obj.body.size() && (obj.body[q] == ' ' || obj.body[q] == '\t' || obj.body[q] == '\r' || obj.body[q] == '\n')) ++q;
                    while (q < obj.body.size() && obj.body[q] >= '0' && obj.body[q] <= '9') ++q;
                    while (q < obj.body.size() && (obj.body[q] == ' ' || obj.body[q] == '\t' || obj.body[q] == '\r' || obj.body[q] == '\n')) ++q;
                    if (q < obj.body.size() && obj.body[q] == 'R' && n1 > 0) {
                        subRefs.push_back(n1);
                        ++q;
                    }
                }
                for (uint32_t sr : subRefs) appendStreamOrForm(sr, depth + 1);
                return;
            }

            if (obj.dict.find("/Image") != std::string_view::npos && obj.dict.find("/Subtype") != std::string_view::npos) {
                tryDecodeImageXObj(obj);
                return;
            }
            if (obj.dict.find("/Metadata") != std::string_view::npos ||
                obj.dict.find("/ObjStm") != std::string_view::npos ||
                obj.dict.find("/XRef") != std::string_view::npos) {
                return;
            }

            bool isForm = (obj.dict.find("/Form") != std::string_view::npos && obj.dict.find("/Subtype") != std::string_view::npos);
            std::vector<uint8_t> dec;
            if (decodeStreamBytes(obj, dec) && !dec.empty()) {
                if (isForm) inflatedPdfOps.append("q\n");
                // Apply Form /Matrix [a b c d e f] if present!
                if (isForm) {
                    float fm[6] = {};
                    size_t mp = obj.dict.find("/Matrix");
                    if (mp != std::string_view::npos) {
                        size_t lb = obj.dict.find('[', mp);
                        size_t rb = (lb != std::string_view::npos) ? obj.dict.find(']', lb) : std::string_view::npos;
                        if (lb != std::string_view::npos && rb != std::string_view::npos &&
                            DetailVectorAndRawImg::ParseFloatsFromSv(obj.dict.substr(lb + 1, rb - lb - 1), fm, 6) == 6)
                        {
                            char matBuf[160];
                            std::snprintf(matBuf, sizeof(matBuf), "%.6f %.6f %.6f %.6f %.6f %.6f cm\n",
                                fm[0], fm[1], fm[2], fm[3], fm[4], fm[5]);
                            inflatedPdfOps.append(matBuf);
                        }
                    }
                }
                inflatedPdfOps.append(reinterpret_cast<const char*>(dec.data()), dec.size());
                inflatedPdfOps.push_back('\n');
                if (isForm) inflatedPdfOps.append("Q\n");
            }

            // Also inspect nested Form /Resources -> /XObject
            std::vector<uint32_t> xobjRefs;
            extractRefsFromValue(obj.dict, "/XObject", xobjRefs);
            for (uint32_t xr : xobjRefs) {
                auto xit = pdfObjs.find(xr);
                if (xit != pdfObjs.end() && !xit->second.hasStream) {
                    std::vector<uint32_t> innerRefs;
                    extractRefsFromValue(xit->second.dict, "", innerRefs);
                    for (uint32_t ir : innerRefs) appendStreamOrForm(ir, depth + 1);
                } else {
                    appendStreamOrForm(xr, depth + 1);
                }
            }
        };

        if (pageObj) {
            std::vector<uint32_t> contentRefs;
            extractRefsFromValue(pageObj->dict, "/Contents", contentRefs);
            for (uint32_t cid : contentRefs) appendStreamOrForm(cid, 0);

            // Inspect Page /Resources -> /XObject (both inline dict and indirect /Resources or /XObject dict)
            auto walkResourcesDict = [&](std::string_view resDict) {
                std::vector<uint32_t> xobjRefs;
                extractRefsFromValue(resDict, "/XObject", xobjRefs);
                for (uint32_t xr : xobjRefs) {
                    auto xit = pdfObjs.find(xr);
                    if (xit != pdfObjs.end() && !xit->second.hasStream) {
                        // xr is the XObject dictionary `<< /Fm0 7 0 R /Im0 8 0 R >>`
                        size_t q = 0;
                        std::string_view xd = xit->second.dict;
                        while (q < xd.size()) {
                            while (q < xd.size() && (xd[q] < '0' || xd[q] > '9')) ++q;
                            if (q >= xd.size()) break;
                            uint32_t n1 = static_cast<uint32_t>(DetailVectorAndRawImg::ParseAsciiIntOrZero(xd.substr(q)));
                            while (q < xd.size() && xd[q] >= '0' && xd[q] <= '9') ++q;
                            while (q < xd.size() && (xd[q] == ' ' || xd[q] == '\t' || xd[q] == '\r' || xd[q] == '\n')) ++q;
                            while (q < xd.size() && xd[q] >= '0' && xd[q] <= '9') ++q;
                            while (q < xd.size() && (xd[q] == ' ' || xd[q] == '\t' || xd[q] == '\r' || xd[q] == '\n')) ++q;
                            if (q < xd.size() && xd[q] == 'R' && n1 > 0) {
                                appendStreamOrForm(n1, 1);
                                ++q;
                            }
                        }
                    } else {
                        appendStreamOrForm(xr, 1);
                    }
                }
            };

            walkResourcesDict(pageObj->dict);
            std::vector<uint32_t> resRefs;
            extractRefsFromValue(pageObj->dict, "/Resources", resRefs);
            for (uint32_t rr : resRefs) {
                auto rit = pdfObjs.find(rr);
                if (rit != pdfObjs.end()) walkResourcesDict(rit->second.dict);
            }
        }

        // Fallback if PDF lacked an explicit `/Type /Page` object (e.g. minimal PDF stream fragment)
        if (inflatedPdfOps.empty() && !pdfImageFallback.valid) {
            for (const auto& kv : pdfObjs) {
                const PdfObjSlice& obj = kv.second;
                if (!obj.hasStream) continue;
                if (obj.dict.find("/Image") != std::string_view::npos && obj.dict.find("/Subtype") != std::string_view::npos) {
                    tryDecodeImageXObj(obj);
                } else if (obj.dict.find("/Metadata") == std::string_view::npos &&
                           obj.dict.find("/ObjStm") == std::string_view::npos &&
                           obj.dict.find("/XRef") == std::string_view::npos)
                {
                    std::vector<uint8_t> dec;
                    if (decodeStreamBytes(obj, dec) && !dec.empty()) {
                        inflatedPdfOps.append(reinterpret_cast<const char*>(dec.data()), dec.size());
                        inflatedPdfOps.push_back('\n');
                    }
                }
            }
        }
    }

    std::string_view rawSv(reinterpret_cast<const char*>(workData), std::min<size_t>(workSize, 8u * 1024u * 1024u));
    if (!isPdf) {
        if (rawSv.find("%!PS") == std::string_view::npos &&
            rawSv.find("%%BoundingBox") == std::string_view::npos &&
            rawSv.find("%AI") == std::string_view::npos)
        {
            return tryDosPreviewFallback();
        }

        auto parseBBoxAt = [&](size_t pos, std::string_view tag) -> bool {
            if (pos == std::string_view::npos) return false;
            size_t start = pos + tag.size();
            size_t eol = rawSv.find_first_of("\r\n", start);
            float vals[4] = {};
            if (DetailVectorAndRawImg::ParseFloatsFromSv(rawSv.substr(start, (eol == std::string_view::npos ? rawSv.size() : eol) - start), vals, 4) == 4 &&
                vals[2] > vals[0] && vals[3] > vals[1])
            {
                bx0 = vals[0]; by0 = vals[1]; bx1 = vals[2]; by1 = vals[3];
                hasExplicitBox = true;
                return true;
            }
            return false;
        };
        if (!parseBBoxAt(rawSv.find("%%HiResBoundingBox:"), "%%HiResBoundingBox:")) {
            if (!parseBBoxAt(rawSv.find("%%BoundingBox:"), "%%BoundingBox:")) {
                parseBBoxAt(rawSv.rfind("%%BoundingBox:"), "%%BoundingBox:");
            }
        }
    }

    std::string_view interpSv = (isPdf && !inflatedPdfOps.empty())
        ? std::string_view(inflatedPdfOps)
        : rawSv;

    // 3. PostScript & PDF Vector Interpreter (CTM, q/Q/gsave/grestore, RGB/CMYK/Gray, Bezier c/v/y, re, scanline fill + stroke)
    struct Mat2D {
        float a = 1.0f, b = 0.0f, c = 0.0f, d = 1.0f, tx = 0.0f, ty = 0.0f;
        DetailVectorAndRawImg::Pt2f apply(float x, float y) const {
            return { a * x + c * y + tx, b * x + d * y + ty };
        }
    };
    auto mulMat = [](const Mat2D& m1, const Mat2D& m2) -> Mat2D {
        // Pre-multiply: P' = m2(m1(P))
        return {
            m1.a * m2.a + m1.b * m2.c,
            m1.a * m2.b + m1.b * m2.d,
            m1.c * m2.a + m1.d * m2.c,
            m1.c * m2.b + m1.d * m2.d,
            m1.tx * m2.a + m1.ty * m2.c + m2.tx,
            m1.tx * m2.b + m1.ty * m2.d + m2.ty
        };
    };

    struct GState {
        Mat2D ctm;
        uint8_t fillR = 30, fillG = 41, fillB = 59;
        uint8_t strokeR = 30, strokeG = 41, strokeB = 59;
        float lineWidth = 1.0f;
    };

    struct SubPath {
        std::vector<DetailVectorAndRawImg::Pt2f> pts;
        bool closed = false;
    };

    struct PaintedItem {
        bool isFill = false;
        bool evenOdd = false;
        uint8_t r = 0, g = 0, b = 0;
        float lineWidth = 1.0f;
        std::vector<SubPath> paths;
    };

    GState gs;
    std::vector<GState> gsStack;
    std::vector<SubPath> curPath;
    std::vector<PaintedItem> displayList;
    std::vector<float> stack;
    float curX = 0.0f, curY = 0.0f, startX = 0.0f, startY = 0.0f;
    bool hasCurPt = false;

    struct PsMacro {
        std::string name;
        std::vector<std::string> body;
    };
    std::vector<PsMacro> macros;
    std::string pendingDefName;
    std::vector<std::string> pendingProc;
    bool hasPendingProc = false;

    auto updatePathBounds = [&](float& minX, float& minY, float& maxX, float& maxY) {
        for (const auto& item : displayList) {
            for (const auto& sp : item.paths) {
                for (const auto& p : sp.pts) {
                    minX = std::min(minX, p.x); maxX = std::max(maxX, p.x);
                    minY = std::min(minY, p.y); maxY = std::max(maxY, p.y);
                }
            }
        }
    };

    auto pop = [&]() -> float {
        if (stack.empty()) return 0.0f;
        float v = stack.back();
        stack.pop_back();
        return v;
    };

    auto ensureSubPath = [&]() {
        if (curPath.empty()) {
            SubPath sp;
            sp.pts.push_back(gs.ctm.apply(curX, curY));
            curPath.push_back(std::move(sp));
        }
    };

    auto addCubic = [&](float x1, float y1, float x2, float y2, float x3, float y3) {
        ensureSubPath();
        const int steps = 16;
        for (int s = 1; s <= steps; ++s) {
            float t = static_cast<float>(s) / static_cast<float>(steps);
            float it = 1.0f - t;
            float bx = it * it * it * curX + 3.0f * it * it * t * x1 + 3.0f * it * t * t * x2 + t * t * t * x3;
            float by = it * it * it * curY + 3.0f * it * it * t * y1 + 3.0f * it * t * t * y2 + t * t * t * y3;
            curPath.back().pts.push_back(gs.ctm.apply(bx, by));
        }
        curX = x3; curY = y3; hasCurPt = true;
    };

    auto cmykToRgb = [](float c, float m, float y, float k, uint8_t& outR, uint8_t& outG, uint8_t& outB) {
        c = std::clamp(c, 0.0f, 1.0f);
        m = std::clamp(m, 0.0f, 1.0f);
        y = std::clamp(y, 0.0f, 1.0f);
        k = std::clamp(k, 0.0f, 1.0f);
        outR = static_cast<uint8_t>(std::round((1.0f - c) * (1.0f - k) * 255.0f));
        outG = static_cast<uint8_t>(std::round((1.0f - m) * (1.0f - k) * 255.0f));
        outB = static_cast<uint8_t>(std::round((1.0f - y) * (1.0f - k) * 255.0f));
    };

    auto emitPaint = [&](bool doClose, bool doFill, bool evenOdd, bool doStroke) {
        if (curPath.empty()) return;
        if (doClose && !curPath.empty()) curPath.back().closed = true;
        bool nonTrivial = false;
        for (const auto& sp : curPath) {
            if (sp.pts.size() >= 2) { nonTrivial = true; break; }
        }
        if (nonTrivial) {
            if (doFill) {
                PaintedItem item;
                item.isFill = true;
                item.evenOdd = evenOdd;
                item.r = gs.fillR; item.g = gs.fillG; item.b = gs.fillB;
                item.paths = curPath;
                displayList.push_back(std::move(item));
            }
            if (doStroke) {
                float scaleApprox = std::sqrt(std::max(0.01f, std::abs(gs.ctm.a * gs.ctm.d - gs.ctm.b * gs.ctm.c)));
                PaintedItem item;
                item.isFill = false;
                item.r = gs.strokeR; item.g = gs.strokeG; item.b = gs.strokeB;
                item.lineWidth = gs.lineWidth * scaleApprox;
                item.paths = curPath;
                displayList.push_back(std::move(item));
            }
        }
        curPath.clear();
        hasCurPt = false;
    };

    auto execToken = [&](auto& self, std::string_view tok, int macroDepth) -> void {
        if (tok.empty()) return;

        if (tok[0] == '/') {
            pendingDefName.assign(tok.substr(1));
            return;
        }

        float numVal = 0.0f;
        if (DetailVectorAndRawImg::ParseAsciiFloatToken(tok, numVal)) {
            if (stack.size() > 96) stack.erase(stack.begin(), stack.begin() + 32);
            stack.push_back(numVal);
            return;
        }

        if (tok == "bind") return;
        if (tok == "def") {
            if (!pendingDefName.empty() && hasPendingProc && macros.size() < 64) {
                macros.push_back({ pendingDefName, pendingProc });
            }
            pendingDefName.clear();
            pendingProc.clear();
            hasPendingProc = false;
            stack.clear();
            return;
        }

        if (tok == "q" || tok == "gsave") {
            if (gsStack.size() < 64) gsStack.push_back(gs);
        } else if (tok == "Q" || tok == "grestore") {
            if (!gsStack.empty()) { gs = gsStack.back(); gsStack.pop_back(); }
        } else if ((tok == "cm" || tok == "concat") && stack.size() >= 6) {
            float f = pop(), e = pop(), d = pop(), c = pop(), b = pop(), a = pop();
            gs.ctm = mulMat({ a, b, c, d, e, f }, gs.ctm);
        } else if (tok == "translate" && stack.size() >= 2) {
            float ty = pop(), tx = pop();
            gs.ctm = mulMat({ 1.0f, 0.0f, 0.0f, 1.0f, tx, ty }, gs.ctm);
        } else if (tok == "scale" && stack.size() >= 2) {
            float sy = pop(), sx = pop();
            gs.ctm = mulMat({ sx, 0.0f, 0.0f, sy, 0.0f, 0.0f }, gs.ctm);
        } else if (tok == "rotate" && !stack.empty()) {
            float rad = pop() * 3.1415926535f / 180.0f;
            float cs = std::cos(rad), sn = std::sin(rad);
            gs.ctm = mulMat({ cs, sn, -sn, cs, 0.0f, 0.0f }, gs.ctm);
        } else if ((tok == "m" || tok == "moveto") && stack.size() >= 2) {
            curY = pop(); curX = pop();
            startX = curX; startY = curY; hasCurPt = true;
            SubPath sp;
            sp.pts.push_back(gs.ctm.apply(curX, curY));
            curPath.push_back(std::move(sp));
        } else if ((tok == "rm" || tok == "rmoveto") && stack.size() >= 2) {
            float dy = pop(), dx = pop();
            curX = (hasCurPt ? curX : 0.0f) + dx;
            curY = (hasCurPt ? curY : 0.0f) + dy;
            startX = curX; startY = curY; hasCurPt = true;
            SubPath sp;
            sp.pts.push_back(gs.ctm.apply(curX, curY));
            curPath.push_back(std::move(sp));
        } else if ((tok == "l" || tok == "L" || tok == "lineto") && stack.size() >= 2) {
            float ny = pop(), nx = pop();
            ensureSubPath();
            curPath.back().pts.push_back(gs.ctm.apply(nx, ny));
            curX = nx; curY = ny; hasCurPt = true;
        } else if ((tok == "rl" || tok == "rlineto") && stack.size() >= 2) {
            float dy = pop(), dx = pop();
            float nx = curX + dx, ny = curY + dy;
            ensureSubPath();
            curPath.back().pts.push_back(gs.ctm.apply(nx, ny));
            curX = nx; curY = ny; hasCurPt = true;
        } else if ((tok == "c" || tok == "C" || tok == "curveto") && stack.size() >= 6) {
            float y3 = pop(), x3 = pop(), y2 = pop(), x2 = pop(), y1 = pop(), x1 = pop();
            addCubic(x1, y1, x2, y2, x3, y3);
        } else if (tok == "rcurveto" && stack.size() >= 6) {
            float dy3 = pop(), dx3 = pop(), dy2 = pop(), dx2 = pop(), dy1 = pop(), dx1 = pop();
            addCubic(curX + dx1, curY + dy1, curX + dx2, curY + dy2, curX + dx3, curY + dy3);
        } else if ((tok == "v" || tok == "V") && stack.size() >= 4) {
            float y3 = pop(), x3 = pop(), y2 = pop(), x2 = pop();
            addCubic(curX, curY, x2, y2, x3, y3);
        } else if ((tok == "y" || tok == "Y") && stack.size() >= 4) {
            float y3 = pop(), x3 = pop(), y1 = pop(), x1 = pop();
            addCubic(x1, y1, x3, y3, x3, y3);
        } else if (tok == "re" && stack.size() >= 4) {
            float rh = pop(), rw = pop(), ry = pop(), rx = pop();
            SubPath sp;
            sp.pts.push_back(gs.ctm.apply(rx, ry));
            sp.pts.push_back(gs.ctm.apply(rx + rw, ry));
            sp.pts.push_back(gs.ctm.apply(rx + rw, ry + rh));
            sp.pts.push_back(gs.ctm.apply(rx, ry + rh));
            sp.closed = true;
            curPath.push_back(std::move(sp));
            curX = rx; curY = ry; startX = rx; startY = ry; hasCurPt = true;
        } else if ((tok == "arc" || tok == "arcn") && stack.size() >= 5) {
            float a2 = pop(), a1 = pop(), rad = pop(), cy = pop(), cx = pop();
            bool ccw = (tok == "arc");
            if (ccw) { while (a2 < a1) a2 += 360.0f; }
            else     { while (a2 > a1) a2 -= 360.0f; }
            if (curPath.empty()) curPath.emplace_back();
            for (int s = 0; s <= 24; ++s) {
                float ang = (a1 + (a2 - a1) * (static_cast<float>(s) / 24.0f)) * 3.1415926535f / 180.0f;
                float ax = cx + rad * std::cos(ang);
                float ay = cy + rad * std::sin(ang);
                curPath.back().pts.push_back(gs.ctm.apply(ax, ay));
                curX = ax; curY = ay;
            }
            hasCurPt = true;
        } else if (tok == "h" || tok == "closepath") {
            if (!curPath.empty()) curPath.back().closed = true;
            curX = startX; curY = startY;
        } else if (tok == "rectfill" && stack.size() >= 4) {
            float rh = pop(), rw = pop(), ry = pop(), rx = pop();
            SubPath sp;
            sp.pts.push_back(gs.ctm.apply(rx, ry));
            sp.pts.push_back(gs.ctm.apply(rx + rw, ry));
            sp.pts.push_back(gs.ctm.apply(rx + rw, ry + rh));
            sp.pts.push_back(gs.ctm.apply(rx, ry + rh));
            sp.closed = true;
            PaintedItem item;
            item.isFill = true;
            item.r = gs.fillR; item.g = gs.fillG; item.b = gs.fillB;
            item.paths.push_back(std::move(sp));
            displayList.push_back(std::move(item));
        } else if (tok == "rectstroke" && stack.size() >= 4) {
            float rh = pop(), rw = pop(), ry = pop(), rx = pop();
            SubPath sp;
            sp.pts.push_back(gs.ctm.apply(rx, ry));
            sp.pts.push_back(gs.ctm.apply(rx + rw, ry));
            sp.pts.push_back(gs.ctm.apply(rx + rw, ry + rh));
            sp.pts.push_back(gs.ctm.apply(rx, ry + rh));
            sp.closed = true;
            PaintedItem item;
            item.isFill = false;
            item.r = gs.strokeR; item.g = gs.strokeG; item.b = gs.strokeB;
            item.lineWidth = gs.lineWidth;
            item.paths.push_back(std::move(sp));
            displayList.push_back(std::move(item));
        } else if (tok == "setrgbcolor" && stack.size() >= 3) {
            float b = pop(), g = pop(), r = pop();
            gs.fillR = gs.strokeR = static_cast<uint8_t>(std::clamp(std::round(r * 255.0f), 0.0f, 255.0f));
            gs.fillG = gs.strokeG = static_cast<uint8_t>(std::clamp(std::round(g * 255.0f), 0.0f, 255.0f));
            gs.fillB = gs.strokeB = static_cast<uint8_t>(std::clamp(std::round(b * 255.0f), 0.0f, 255.0f));
        } else if ((tok == "rg" || tok == "Xa") && stack.size() >= 3) {
            float b = pop(), g = pop(), r = pop();
            gs.fillR = static_cast<uint8_t>(std::clamp(std::round(r * 255.0f), 0.0f, 255.0f));
            gs.fillG = static_cast<uint8_t>(std::clamp(std::round(g * 255.0f), 0.0f, 255.0f));
            gs.fillB = static_cast<uint8_t>(std::clamp(std::round(b * 255.0f), 0.0f, 255.0f));
        } else if ((tok == "RG" || tok == "XA") && stack.size() >= 3) {
            float b = pop(), g = pop(), r = pop();
            gs.strokeR = static_cast<uint8_t>(std::clamp(std::round(r * 255.0f), 0.0f, 255.0f));
            gs.strokeG = static_cast<uint8_t>(std::clamp(std::round(g * 255.0f), 0.0f, 255.0f));
            gs.strokeB = static_cast<uint8_t>(std::clamp(std::round(b * 255.0f), 0.0f, 255.0f));
        } else if (tok == "setcmykcolor" && stack.size() >= 4) {
            float k = pop(), y = pop(), m = pop(), c = pop();
            cmykToRgb(c, m, y, k, gs.fillR, gs.fillG, gs.fillB);
            gs.strokeR = gs.fillR; gs.strokeG = gs.fillG; gs.strokeB = gs.fillB;
        } else if (tok == "k" && stack.size() >= 4) {
            float k = pop(), y = pop(), m = pop(), c = pop();
            cmykToRgb(c, m, y, k, gs.fillR, gs.fillG, gs.fillB);
        } else if (tok == "K" && stack.size() >= 4) {
            float k = pop(), y = pop(), m = pop(), c = pop();
            cmykToRgb(c, m, y, k, gs.strokeR, gs.strokeG, gs.strokeB);
        } else if (tok == "setgray" && !stack.empty()) {
            uint8_t v = static_cast<uint8_t>(std::clamp(std::round(pop() * 255.0f), 0.0f, 255.0f));
            gs.fillR = gs.fillG = gs.fillB = gs.strokeR = gs.strokeG = gs.strokeB = v;
        } else if (tok == "g" && !stack.empty()) {
            uint8_t v = static_cast<uint8_t>(std::clamp(std::round(pop() * 255.0f), 0.0f, 255.0f));
            gs.fillR = gs.fillG = gs.fillB = v;
        } else if (tok == "G" && !stack.empty()) {
            uint8_t v = static_cast<uint8_t>(std::clamp(std::round(pop() * 255.0f), 0.0f, 255.0f));
            gs.strokeR = gs.strokeG = gs.strokeB = v;
        } else if ((tok == "sc" || tok == "scn") && !stack.empty()) {
            if (stack.size() >= 4) { float k = pop(), y = pop(), m = pop(), c = pop(); cmykToRgb(c, m, y, k, gs.fillR, gs.fillG, gs.fillB); }
            else if (stack.size() >= 3) { float b = pop(), g = pop(), r = pop(); gs.fillR = static_cast<uint8_t>(std::clamp(r * 255.0f, 0.0f, 255.0f)); gs.fillG = static_cast<uint8_t>(std::clamp(g * 255.0f, 0.0f, 255.0f)); gs.fillB = static_cast<uint8_t>(std::clamp(b * 255.0f, 0.0f, 255.0f)); }
            else { uint8_t v = static_cast<uint8_t>(std::clamp(pop() * 255.0f, 0.0f, 255.0f)); gs.fillR = gs.fillG = gs.fillB = v; }
        } else if ((tok == "SC" || tok == "SCN") && !stack.empty()) {
            if (stack.size() >= 4) { float k = pop(), y = pop(), m = pop(), c = pop(); cmykToRgb(c, m, y, k, gs.strokeR, gs.strokeG, gs.strokeB); }
            else if (stack.size() >= 3) { float b = pop(), g = pop(), r = pop(); gs.strokeR = static_cast<uint8_t>(std::clamp(r * 255.0f, 0.0f, 255.0f)); gs.strokeG = static_cast<uint8_t>(std::clamp(g * 255.0f, 0.0f, 255.0f)); gs.strokeB = static_cast<uint8_t>(std::clamp(b * 255.0f, 0.0f, 255.0f)); }
            else { uint8_t v = static_cast<uint8_t>(std::clamp(pop() * 255.0f, 0.0f, 255.0f)); gs.strokeR = gs.strokeG = gs.strokeB = v; }
        } else if ((tok == "w" || tok == "setlinewidth") && !stack.empty()) {
            gs.lineWidth = std::max(0.1f, pop());
        } else if (tok == "f" || tok == "F" || tok == "fill") {
            emitPaint(true, true, false, false);
            stack.clear();
        } else if (tok == "f*" || tok == "eofill") {
            emitPaint(true, true, true, false);
            stack.clear();
        } else if (tok == "S" || tok == "stroke") {
            emitPaint(false, false, false, true);
            stack.clear();
        } else if (tok == "s") {
            emitPaint(true, false, false, true);
            stack.clear();
        } else if (tok == "B") {
            emitPaint(false, true, false, true);
            stack.clear();
        } else if (tok == "B*") {
            emitPaint(false, true, true, true);
            stack.clear();
        } else if (tok == "b") {
            emitPaint(true, true, false, true);
            stack.clear();
        } else if (tok == "b*") {
            emitPaint(true, true, true, true);
            stack.clear();
        } else if (tok == "n" || tok == "N" || tok == "newpath") {
            curPath.clear();
            hasCurPt = false;
            stack.clear();
        } else if (macroDepth < 4) {
            for (const auto& mac : macros) {
                if (mac.name == tok) {
                    for (const auto& subTok : mac.body) {
                        self(self, subTok, macroDepth + 1);
                    }
                    break;
                }
            }
        }
    };

    size_t i = 0;
    while (i < interpSv.size() && displayList.size() < 200000) {
        char ch = interpSv[i];
        if (ch == '%') {
            while (i < interpSv.size() && interpSv[i] != '\n') ++i;
            continue;
        }
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\f') { ++i; continue; }
        if (ch == '(') {
            int depth = 1; ++i;
            while (i < interpSv.size() && depth > 0) {
                if (interpSv[i] == '\\') i += 2;
                else { if (interpSv[i] == '(') ++depth; else if (interpSv[i] == ')') --depth; ++i; }
            }
            continue;
        }
        if (ch == '<') {
            if (i + 1 < interpSv.size() && interpSv[i + 1] == '<') { i += 2; continue; }
            while (i < interpSv.size() && interpSv[i] != '>') ++i;
            if (i < interpSv.size()) ++i;
            continue;
        }
        if (ch == '>') { ++i; continue; }
        if (ch == '[' || ch == ']') { ++i; continue; }
        if (ch == '{') {
            int depth = 1; ++i;
            size_t bodyStart = i;
            while (i < interpSv.size() && depth > 0) {
                if (interpSv[i] == '{') ++depth;
                else if (interpSv[i] == '}') --depth;
                ++i;
            }
            size_t bodyEnd = (i > bodyStart) ? (i - 1) : bodyStart;
            pendingProc.clear();
            hasPendingProc = true;
            if (bodyEnd > bodyStart && bodyEnd - bodyStart < 512) {
                std::string_view bsv = interpSv.substr(bodyStart, bodyEnd - bodyStart);
                size_t bp = 0;
                while (bp < bsv.size() && pendingProc.size() < 32) {
                    while (bp < bsv.size() && (bsv[bp] == ' ' || bsv[bp] == '\t' || bsv[bp] == '\r' || bsv[bp] == '\n')) ++bp;
                    size_t ts = bp;
                    while (bp < bsv.size() && bsv[bp] != ' ' && bsv[bp] != '\t' && bsv[bp] != '\r' && bsv[bp] != '\n') ++bp;
                    if (bp > ts) pendingProc.emplace_back(bsv.substr(ts, bp - ts));
                }
            }
            continue;
        }

        size_t tokStart = i;
        if (ch == '/') ++i;
        while (i < interpSv.size() && interpSv[i] != ' ' && interpSv[i] != '\t' &&
               interpSv[i] != '\r' && interpSv[i] != '\n' && interpSv[i] != '\f' &&
               interpSv[i] != '%' && interpSv[i] != '(' && interpSv[i] != ')' &&
               interpSv[i] != '<' && interpSv[i] != '>' && interpSv[i] != '[' &&
               interpSv[i] != ']' && interpSv[i] != '{' && interpSv[i] != '}' &&
               interpSv[i] != '/')
        {
            ++i;
        }
        std::string_view tok = interpSv.substr(tokStart, i - tokStart);
        execToken(execToken, tok, 0);
    }

    if (displayList.empty()) {
        if (!isPdf && DetailVectorAndRawImg::DecodeEpsiHexPreview(rawSv, label, outInfo)) return true;
        if (DetailVectorAndRawImg::FindAndDecodeBestEmbeddedRaster(workData, workSize, label, outInfo)) return true;
        if (pdfImageFallback.valid) { outInfo = std::move(pdfImageFallback); return true; }
        return false;
    }

    if (!hasExplicitBox) {
        float minX = 1e30f, minY = 1e30f, maxX = -1e30f, maxY = -1e30f;
        updatePathBounds(minX, minY, maxX, maxY);
        if (minX <= maxX && minY <= maxY) {
            float padX = std::max(4.0f, (maxX - minX) * 0.08f);
            float padY = std::max(4.0f, (maxY - minY) * 0.08f);
            bx0 = minX - padX; by0 = minY - padY;
            bx1 = maxX + padX; by1 = maxY + padY;
        }
    }

    float docW = std::max(1.0f, bx1 - bx0);
    float docH = std::max(1.0f, by1 - by0);
    uint32_t imgW = 512;
    uint32_t imgH = std::clamp(static_cast<uint32_t>(std::round(512.0f * (docH / docW))), 64u, 768u);
    if (docH > docW) {
        imgH = 512;
        imgW = std::clamp(static_cast<uint32_t>(std::round(512.0f * (docW / docH))), 64u, 768u);
    }

    std::vector<uint8_t> canvas(static_cast<size_t>(imgW) * imgH * 4u, 255); // Crisp white artboard
    auto mapXf = [&](float x) -> float { return ((x - bx0) / docW) * static_cast<float>(imgW - 1u); };
    auto mapYf = [&](float y) -> float { return (1.0f - ((y - by0) / docH)) * static_cast<float>(imgH - 1u); };

    bool drewAny = false;
    for (const auto& item : displayList) {
        if (item.isFill) {
            std::vector<std::vector<DetailVectorAndRawImg::Pt2f>> rings;
            rings.reserve(item.paths.size());
            for (const auto& sp : item.paths) {
                if (sp.pts.size() < 3) continue;
                std::vector<DetailVectorAndRawImg::Pt2f> r;
                r.reserve(sp.pts.size());
                for (const auto& p : sp.pts) r.push_back({ mapXf(p.x), mapYf(p.y) });
                rings.push_back(std::move(r));
            }
            if (DetailVectorAndRawImg::FillPolygonRingsBGRA(canvas, imgW, imgH, rings, item.evenOdd, item.r, item.g, item.b)) {
                drewAny = true;
            }
        } else {
            int thick = std::clamp(static_cast<int>(std::round((item.lineWidth / docW) * static_cast<float>(imgW))), 1, 12);
            for (const auto& sp : item.paths) {
                if (sp.pts.size() < 2) continue;
                for (size_t k = 0; k + 1 < sp.pts.size(); ++k) {
                    DetailVectorAndRawImg::DrawLineBGRA(
                        canvas, imgW, imgH,
                        static_cast<int>(std::round(mapXf(sp.pts[k].x))),
                        static_cast<int>(std::round(mapYf(sp.pts[k].y))),
                        static_cast<int>(std::round(mapXf(sp.pts[k + 1].x))),
                        static_cast<int>(std::round(mapYf(sp.pts[k + 1].y))),
                        item.r, item.g, item.b, thick);
                    drewAny = true;
                }
                if (sp.closed && sp.pts.size() >= 2) {
                    DetailVectorAndRawImg::DrawLineBGRA(
                        canvas, imgW, imgH,
                        static_cast<int>(std::round(mapXf(sp.pts.back().x))),
                        static_cast<int>(std::round(mapYf(sp.pts.back().y))),
                        static_cast<int>(std::round(mapXf(sp.pts.front().x))),
                        static_cast<int>(std::round(mapYf(sp.pts.front().y))),
                        item.r, item.g, item.b, thick);
                    drewAny = true;
                }
            }
        }
    }

    if (!drewAny) {
        if (!isPdf && DetailVectorAndRawImg::DecodeEpsiHexPreview(rawSv, label, outInfo)) return true;
        if (tryDosPreviewFallback()) return true;
        if (pdfImageFallback.valid) { outInfo = std::move(pdfImageFallback); return true; }
        return false;
    }

    outInfo.width = imgW;
    outInfo.height = imgH;
    outInfo.origWidth = static_cast<uint32_t>(std::max(1.0f, std::round(docW)));
    outInfo.origHeight = static_cast<uint32_t>(std::max(1.0f, std::round(docH)));
    outInfo.channels = 4;
    outInfo.bitsPerChannel = 8;
    outInfo.formatName = label;
    outInfo.bgraPixels = std::move(canvas);
    outInfo.valid = true;
    return true;
}

} // namespace DetailVectorAndRawImg
} // namespace Formats
