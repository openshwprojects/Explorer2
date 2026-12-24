#pragma once
// TiffRawIfdWalk.h — The IFD walk shared by the TIFF-based raw formats (CR2, NEF, ARW, DNG, ORF, RW2, PEF)
// Part of ImageFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailVectorAndRawImg {

// Parses TIFF-based RAW & DNG IFDs + SubIFDs (Canon CR2, Nikon NEF, Sony ARW, Adobe DNG, Olympus ORF, Panasonic RW2, Pentax PEF)
inline bool ParseTiffRawIfds(
    const uint8_t* data, size_t size,
    const std::wstring& fmtLabel,
    ExtendedImageInfo& outInfo)
{
    if (size < 16) return false;
    bool be = false;
    if (data[0] == 'I' && data[1] == 'I') be = false;
    else if (data[0] == 'M' && data[1] == 'M') be = true;
    else return false;

    uint16_t magic = Rd16(data + 2, be);
    // Standard TIFF=42, Olympus ORF=0x4F52 ('RO'/'OR') / 0x5352 ('RS'), Panasonic RW2=0x0055
    if (magic != 42 && magic != 0x4F52 && magic != 0x5352 && magic != 0x0055) return false;

    uint32_t firstIfd = Rd32(data + 4, be);
    if ((magic == 0x4F52 || magic == 0x5352) && (firstIfd < 8 || static_cast<uint64_t>(firstIfd) + 2ULL > size)) {
        firstIfd = 8;
    }

    struct RawIfdDesc {
        uint32_t subfileType = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        uint16_t bps = 8;
        uint16_t compression = 1;
        uint16_t photometric = 2;
        uint16_t orientation = 0;
        uint16_t spp = 1;
        uint32_t rowsPerStrip = 0xFFFFFFFFu;
        uint16_t planarConfig = 1;
        uint16_t predictor = 1;
        std::vector<uint32_t> stripOffsets;
        std::vector<uint32_t> stripByteCounts;
        uint32_t tileWidth = 0;
        uint32_t tileLength = 0;
        std::vector<uint32_t> tileOffsets;
        std::vector<uint32_t> tileByteCounts;
        uint32_t jpegOffset = 0;
        uint32_t jpegLength = 0;
        uint32_t rw2JpgOff = 0;
        uint32_t rw2JpgLen = 0;
        uint16_t cfaRows = 2;
        uint16_t cfaCols = 2;
        std::vector<uint8_t> cfaPattern;
        uint16_t blRows = 0;
        uint16_t blCols = 0;
        std::vector<float> blackLevels;
        float whiteLevel = 0.0f;
        bool hasNeutral = false;
        float neutral[3] = { 1.0f, 1.0f, 1.0f };
        bool hasActiveArea = false;
        uint32_t activeArea[4] = {};
        bool hasCr2Slices = false;
        uint16_t cr2Slices[3] = {};
        bool hasColorMatrix1 = false;
        float colorMatrix1[9] = {};
        bool hasCamCal1 = false;
        float camCal1[9] = {};
        bool panasonic = false; // the samples are described by panaMeta
    };

    std::vector<uint32_t> ifdQueue;
    std::vector<uint32_t> visitedOffsets;
    auto enqueueIfd = [&](uint32_t off) {
        if (off < 8 || static_cast<uint64_t>(off) + 2ULL > size) return;
        for (uint32_t v : visitedOffsets) if (v == off) return;
        for (uint32_t q : ifdQueue) if (q == off) return;
        ifdQueue.push_back(off);
    };

    enqueueIfd(firstIfd);
    // Canon CR2 header at bytes 8..15 ("CR\x02\x00" + rawIfdOffset)
    if (!be && size >= 16 && data[8] == 'C' && data[9] == 'R' && data[10] == 2) {
        enqueueIfd(Rd32(data + 12, false));
    }

    uint32_t bestRawW = 0, bestRawH = 0;
    uint16_t globalOrientation = 1;
    bool globalHasNeutral = false;
    float globalNeutral[3] = { 1.0f, 1.0f, 1.0f };
    bool globalHasCm1 = false;
    float globalCm1[9] = {};
    bool globalHasCc1 = false;
    float globalCc1[9] = {};
    NikonMetaParams nikonMeta;
    PentaxMetaParams pentaxMeta;
    SonyMetaParams sonyMeta;
    PanasonicMetaParams panaMeta;
    OlympusMetaParams olympusMeta;
    const bool isSony = fmtLabel.find(L"Sony") != std::wstring::npos;
    const bool isNikon = fmtLabel.find(L"Nikon") != std::wstring::npos;
    const bool isPentax = fmtLabel.find(L"Pentax") != std::wstring::npos;
    const bool isOlympus = magic == 0x4F52 || magic == 0x5352 || fmtLabel.find(L"Olympus") != std::wstring::npos;
    std::vector<uint8_t> exifCfaPattern;
    uint16_t exifCfaRows = 2, exifCfaCols = 2;

    std::vector<RawIfdDesc> candidates;

    while (!ifdQueue.empty() && visitedOffsets.size() < 64) {
        uint32_t ifdOff = ifdQueue.front();
        ifdQueue.erase(ifdQueue.begin());
        visitedOffsets.push_back(ifdOff);

        if (static_cast<uint64_t>(ifdOff) + 2ULL > size) continue;
        uint16_t numEntries = Rd16(data + ifdOff, be);
        if (numEntries == 0 || numEntries > 1024 ||
            static_cast<uint64_t>(ifdOff) + 2ULL + static_cast<uint64_t>(numEntries) * 12ULL > size) {
            continue;
        }

        RawIfdDesc d;
        std::vector<uint32_t> tmpU32;
        std::vector<float> tmpF32;

        for (uint16_t e = 0; e < numEntries; ++e) {
            const uint8_t* ent = data + ifdOff + 2u + static_cast<size_t>(e) * 12u;
            uint16_t tag = Rd16(ent + 0, be);
            uint16_t ftype = Rd16(ent + 2, be);
            uint32_t fcount = Rd32(ent + 4, be);
            uint32_t rawValOff = Rd32(ent + 8, be);
            if (magic == 0x0055 && tag < 0x0050u) {
                uint16_t pt = 0; uint32_t pc = 0;
                const uint8_t* pp = GetTiffTagPayload(data, size, ent, be, pt, pc);
                if (pp) ReadPanasonicTag(tag, pc, pp, static_cast<size_t>(data + size - pp), be, panaMeta);
            }

            switch (tag) {
                case 0x00FE: // NewSubfileType
                    if (ReadTiffU32Values(data, size, ent, be, tmpU32, 1)) d.subfileType = tmpU32[0];
                    break;
                case 0x0100: // ImageWidth
                    if (ReadTiffU32Values(data, size, ent, be, tmpU32, 1)) d.width = tmpU32[0];
                    break;
                case 0x0101: // ImageLength
                    if (ReadTiffU32Values(data, size, ent, be, tmpU32, 1)) d.height = tmpU32[0];
                    break;
                case 0x0102: // BitsPerSample
                    if (ReadTiffU32Values(data, size, ent, be, tmpU32, 8)) d.bps = static_cast<uint16_t>(tmpU32[0]);
                    break;
                case 0x0103: // Compression
                    if (ReadTiffU32Values(data, size, ent, be, tmpU32, 1)) d.compression = static_cast<uint16_t>(tmpU32[0]);
                    break;
                case 0x0106: // PhotometricInterpretation
                    if (ReadTiffU32Values(data, size, ent, be, tmpU32, 1)) {
                        d.photometric = static_cast<uint16_t>(tmpU32[0]);
                    }
                    break;
                case 0x0111: // StripOffsets
                    ReadTiffU32Values(data, size, ent, be, d.stripOffsets, 65536);
                    break;
                case 0x0112: // Orientation
                    if (ReadTiffU32Values(data, size, ent, be, tmpU32, 1) && tmpU32[0] >= 1 && tmpU32[0] <= 8) {
                        d.orientation = static_cast<uint16_t>(tmpU32[0]);
                        if (globalOrientation == 1) globalOrientation = d.orientation;
                    }
                    break;
                case 0x0115: // SamplesPerPixel
                    if (ReadTiffU32Values(data, size, ent, be, tmpU32, 1)) d.spp = static_cast<uint16_t>(std::max(1u, tmpU32[0]));
                    break;
                case 0x0116: // RowsPerStrip
                    if (ReadTiffU32Values(data, size, ent, be, tmpU32, 1) && tmpU32[0] > 0) d.rowsPerStrip = tmpU32[0];
                    break;
                case 0x0117: // StripByteCounts
                    ReadTiffU32Values(data, size, ent, be, d.stripByteCounts, 65536);
                    break;
                case 0x011C: // PlanarConfiguration
                    if (ReadTiffU32Values(data, size, ent, be, tmpU32, 1)) d.planarConfig = static_cast<uint16_t>(tmpU32[0]);
                    break;
                case 0x013D: // Predictor
                    if (ReadTiffU32Values(data, size, ent, be, tmpU32, 1)) d.predictor = static_cast<uint16_t>(tmpU32[0]);
                    break;
                case 0x0142: // TileWidth
                    if (ReadTiffU32Values(data, size, ent, be, tmpU32, 1)) d.tileWidth = tmpU32[0];
                    break;
                case 0x0143: // TileLength
                    if (ReadTiffU32Values(data, size, ent, be, tmpU32, 1)) d.tileLength = tmpU32[0];
                    break;
                case 0x0144: // TileOffsets
                    ReadTiffU32Values(data, size, ent, be, d.tileOffsets, 65536);
                    break;
                case 0x0145: // TileByteCounts
                    ReadTiffU32Values(data, size, ent, be, d.tileByteCounts, 65536);
                    break;
                case 0x014A: // SubIFDs (inline when count==1, offset array when count>1)
                    if (ReadTiffU32Values(data, size, ent, be, tmpU32, 64)) {
                        for (uint32_t subOff : tmpU32) enqueueIfd(subOff);
                    }
                    break;
                case 0x0110: // Model
                    if (isNikon && fcount > 4 && static_cast<uint64_t>(rawValOff) + fcount <= size) nikonMeta.named = data[rawValOff] == 'N';
                    break;
                case 0x0201: // JPEGInterchangeFormat
                    if (ReadTiffU32Values(data, size, ent, be, tmpU32, 1)) d.jpegOffset = tmpU32[0];
                    break;
                case 0x0202: // JPEGInterchangeFormatLength
                    if (ReadTiffU32Values(data, size, ent, be, tmpU32, 1)) d.jpegLength = tmpU32[0];
                    break;
                case 0x002E: // Panasonic RW2 JpgFromRaw
                    if (fcount > 32 && static_cast<uint64_t>(rawValOff) + fcount <= size) {
                        d.rw2JpgOff = rawValOff;
                        d.rw2JpgLen = fcount;
                    }
                    break;
                case 0x0009: // Panasonic RW2 CFAPattern (1=RGGB, 2=GRBG, 3=GBRG, 4=BGGR)
                    if (magic == 0x0055 && ReadTiffU32Values(data, size, ent, be, tmpU32, 1)) {
                        if (tmpU32[0] == 1)      d.cfaPattern = { 0, 1, 1, 2 };
                        else if (tmpU32[0] == 2) d.cfaPattern = { 1, 0, 2, 1 };
                        else if (tmpU32[0] == 3) d.cfaPattern = { 1, 2, 0, 1 };
                        else if (tmpU32[0] == 4) d.cfaPattern = { 2, 1, 1, 0 };
                    }
                    break;
                case 0x0118: // Panasonic RW2 RawDataOffset
                    if (magic == 0x0055 && ReadTiffU32Values(data, size, ent, be, tmpU32, 1)) {
                        panaMeta.dataOff = tmpU32[0];
                        d.panasonic = true;
                    }
                    break;
                case 0x927C: { // MakerNote (Nikon NEF / Pentax PEF Huffman & Linearization tables)
                    uint16_t pt = 0; uint32_t pc = 0;
                    const uint8_t* pp = GetTiffTagPayload(data, size, ent, be, pt, pc);
                    if (pp && pc >= 10) {
                        if (isNikon) ParseNikonMakerNote(pp, pc, nikonMeta);
                        if (isOlympus) ParseOlympusMakerNote(data, size, pp, pc, be, olympusMeta);
                        ParsePentaxMakerNote(data, size, pp, pc, be, pentaxMeta);
                    }
                    break;
                }
                case 0x7010: case 0x7038: case 0x7303: case 0x7310: case 0x7313: case 0x7800: case 0x787F:
                    if (isSony) {
                        uint16_t pt = 0; uint32_t pc = 0;
                        const uint8_t* pp = GetTiffTagPayload(data, size, ent, be, pt, pc);
                        if (pp) ReadSonyTag(tag, pt, pc, pp, static_cast<size_t>(data + size - pp), be, sonyMeta);
                    }
                    break;
                case 0xC634: // DNGPrivateData: in an ARW the offset of the SR2 data
                    if (isSony) ReadSonySr2Private(data, size, rawValOff, be, sonyMeta);
                    break;
                case 0xC621: // ColorMatrix1 (3x3 XYZ D50 -> Camera)
                    if (ReadTiffFloatValues(data, size, ent, be, tmpF32, 9) && tmpF32.size() == 9) {
                        d.hasColorMatrix1 = true;
                        for (int k = 0; k < 9; ++k) d.colorMatrix1[k] = tmpF32[k];
                        if (!globalHasCm1) {
                            globalHasCm1 = true;
                            for (int k = 0; k < 9; ++k) globalCm1[k] = tmpF32[k];
                        }
                    }
                    break;
                case 0xC623: // CameraCalibration1 (3x3)
                    if (ReadTiffFloatValues(data, size, ent, be, tmpF32, 9) && tmpF32.size() == 9) {
                        d.hasCamCal1 = true;
                        for (int k = 0; k < 9; ++k) d.camCal1[k] = tmpF32[k];
                        if (!globalHasCc1) {
                            globalHasCc1 = true;
                            for (int k = 0; k < 9; ++k) globalCc1[k] = tmpF32[k];
                        }
                    }
                    break;
                case 0x828D: // CFARepeatPatternDim [rows, cols]
                    if (ReadTiffU32Values(data, size, ent, be, tmpU32, 2) && tmpU32.size() == 2 && tmpU32[0] > 0 && tmpU32[1] > 0 && tmpU32[0] <= 16 && tmpU32[1] <= 16) {
                        d.cfaRows = static_cast<uint16_t>(tmpU32[0]);
                        d.cfaCols = static_cast<uint16_t>(tmpU32[1]);
                    }
                    break;
                case 0x828E: { // CFAPattern (TIFF-EP / DNG)
                    uint16_t pt = 0; uint32_t pc = 0;
                    const uint8_t* pp = GetTiffTagPayload(data, size, ent, be, pt, pc);
                    if (pp && pc >= 4 && pc <= 256) {
                        d.cfaPattern.assign(pp, pp + pc);
                    }
                    break;
                }
                case 0xA302: { // Exif CFAPattern: [cols:u16][rows:u16][pattern...]
                    uint16_t pt = 0; uint32_t pc = 0;
                    const uint8_t* pp = GetTiffTagPayload(data, size, ent, be, pt, pc);
                    if (pp && pc >= 8) {
                        uint16_t cols = Rd16(pp + 0, be);
                        uint16_t rows = Rd16(pp + 2, be);
                        if (cols > 0 && rows > 0 && cols <= 16 && rows <= 16 && 4u + static_cast<uint32_t>(cols) * rows <= pc) {
                            exifCfaCols = cols;
                            exifCfaRows = rows;
                            exifCfaPattern.assign(pp + 4, pp + 4 + static_cast<size_t>(cols) * rows);
                        }
                    }
                    break;
                }
                case 0x8769: // ExifIFD
                    if (ReadTiffU32Values(data, size, ent, be, tmpU32, 1)) enqueueIfd(tmpU32[0]);
                    break;
                case 0xC619: // BlackLevelRepeatDim [rows, cols]
                    if (ReadTiffU32Values(data, size, ent, be, tmpU32, 2) && tmpU32.size() == 2) {
                        d.blRows = static_cast<uint16_t>(tmpU32[0]);
                        d.blCols = static_cast<uint16_t>(tmpU32[1]);
                    }
                    break;
                case 0xC61A: // BlackLevel
                    ReadTiffFloatValues(data, size, ent, be, d.blackLevels, 64);
                    break;
                case 0xC61D: // WhiteLevel
                    if (ReadTiffFloatValues(data, size, ent, be, tmpF32, 4) && tmpF32[0] > 0.0f) {
                        d.whiteLevel = tmpF32[0];
                    }
                    break;
                case 0xC628: // AsShotNeutral
                    if (ReadTiffFloatValues(data, size, ent, be, tmpF32, 3) && tmpF32.size() >= 3) {
                        d.hasNeutral = true;
                        d.neutral[0] = tmpF32[0]; d.neutral[1] = tmpF32[1]; d.neutral[2] = tmpF32[2];
                        if (!globalHasNeutral) {
                            globalHasNeutral = true;
                            globalNeutral[0] = tmpF32[0]; globalNeutral[1] = tmpF32[1]; globalNeutral[2] = tmpF32[2];
                        }
                    }
                    break;
                case 0xC640: // CR2Slices [count, sliceWidth, lastSliceWidth]
                    if (ReadTiffU32Values(data, size, ent, be, tmpU32, 3) && tmpU32.size() == 3) {
                        d.hasCr2Slices = true;
                        d.cr2Slices[0] = static_cast<uint16_t>(tmpU32[0]);
                        d.cr2Slices[1] = static_cast<uint16_t>(tmpU32[1]);
                        d.cr2Slices[2] = static_cast<uint16_t>(tmpU32[2]);
                    }
                    break;
                case 0xC68D: // ActiveArea [top, left, bottom, right]
                    if (ReadTiffU32Values(data, size, ent, be, tmpU32, 4) && tmpU32.size() == 4) {
                        d.hasActiveArea = true;
                        for (int k = 0; k < 4; ++k) d.activeArea[k] = tmpU32[k];
                    }
                    break;
                default:
                    (void)ftype;
                    break;
            }
        }

        if (isOlympus && d.spp == 1 && d.bps >= 10) {
            d.photometric = 32803; // Olympus calls its sensor data a grey picture, or does not say what they are
        }

        // Panasonic: the size stands in tags of its own; the first cameras name the data only as a strip
        if (magic == 0x0055 && d.width == 0 && d.height == 0 && panaMeta.width > 0 && panaMeta.height > 0) {
            if (!d.panasonic && d.stripOffsets.size() == 1) {
                d.panasonic = panaMeta.old = true;
                panaMeta.dataOff = d.stripOffsets[0];
            }
            d.width = panaMeta.width;
            d.height = panaMeta.height;
            d.photometric = 32803;
            const uint32_t* b = panaMeta.border;
            if (b[2] <= d.height && b[3] <= d.width && b[0] + 16u <= b[2] && b[1] + 16u <= b[3]) {
                d.hasActiveArea = true;
                std::copy_n(b, 4, d.activeArea);
            }
        }

        if (d.width > 0 && d.height > 0 && d.width <= 32768 && d.height <= 32768 &&
            static_cast<uint64_t>(d.width) * d.height > static_cast<uint64_t>(bestRawW) * bestRawH)
        {
            bestRawW = d.width;
            bestRawH = d.height;
            if (d.panasonic && d.hasActiveArea) {
                bestRawW = d.activeArea[3] - d.activeArea[1];
                bestRawH = d.activeArea[2] - d.activeArea[0];
            }
        }

        if (!d.stripOffsets.empty() || !d.tileOffsets.empty() || d.panasonic ||
            (d.jpegOffset > 0 && d.jpegLength > 32) || (d.rw2JpgOff > 0 && d.rw2JpgLen > 32))
        {
            candidates.push_back(std::move(d));
        }

        size_t nextPtrPos = ifdOff + 2u + static_cast<size_t>(numEntries) * 12u;
        if (nextPtrPos + 4u <= size) {
            enqueueIfd(Rd32(data + nextPtrPos, be));
        }
    }

    for (auto& c : candidates) {
        if (c.orientation == 0) c.orientation = globalOrientation;
        if (c.cfaPattern.empty() && !exifCfaPattern.empty()) {
            c.cfaRows = exifCfaRows;
            c.cfaCols = exifCfaCols;
            c.cfaPattern = exifCfaPattern;
        }
        if (c.panasonic && !c.hasNeutral) {
            const float* wb = panaMeta.wb;
            const float old[3] = { panaMeta.oldWb[0], 256.0f, panaMeta.oldWb[1] };
            if (wb[0] <= 0.0f || wb[1] <= 0.0f || wb[2] <= 0.0f) wb = old;
            if (wb[0] > 0.0f && wb[2] > 0.0f) {
                c.hasNeutral = true;
                for (int k = 0; k < 3; ++k) c.neutral[k] = wb[1] / wb[k];
            }
        }
        const float* const level = panaMeta.black;
        if (c.panasonic && c.blackLevels.empty() && level[0] >= 0.0f && level[1] >= 0.0f && level[2] >= 0.0f) {
            const float more = panaMeta.old || panaMeta.version <= 4 ? 15.0f : 0.0f; // what these cameras leave out
            c.blRows = 2; c.blCols = 2;
            uint8_t p0 = c.cfaPattern.size() >= 4 ? c.cfaPattern[0] : 0;
            uint8_t p1 = c.cfaPattern.size() >= 4 ? c.cfaPattern[1] : 1;
            uint8_t p2 = c.cfaPattern.size() >= 4 ? c.cfaPattern[2] : 1;
            uint8_t p3 = c.cfaPattern.size() >= 4 ? c.cfaPattern[3] : 2;
            c.blackLevels = { level[p0 % 3] + more, level[p1 % 3] + more, level[p2 % 3] + more, level[p3 % 3] + more };
        }
        const float* const gains = isNikon ? nikonMeta.wb : isPentax ? pentaxMeta.wb : isOlympus ? olympusMeta.wb : sonyMeta.wb;
        if (!c.hasNeutral && gains[0] > 0.0f && gains[1] > 0.0f && gains[2] > 0.0f) {
            c.hasNeutral = true;
            for (int k = 0; k < 3; ++k) c.neutral[k] = gains[1] / gains[k];
        }
        const float* const blacks = isNikon ? nikonMeta.black : isPentax ? pentaxMeta.black : isOlympus ? olympusMeta.black : nullptr;
        if (blacks && c.photometric == 32803 && c.blackLevels.empty() && blacks[0] >= 0.0f) {
            const float unit = isNikon && c.bps == 12 ? 0.25f : isOlympus && olympusMeta.bits > 12 ? static_cast<float>(1 << (olympusMeta.bits - 12)) : 1.0f;
            c.blRows = c.blCols = 2;
            for (int k = 0; k < 4; ++k) c.blackLevels.push_back(blacks[k] * unit);
        }
        const uint32_t sonyCrop[4] = { 0, 0, sonyMeta.cropW, sonyMeta.cropH };
        const uint32_t* const crop = isNikon ? nikonMeta.crop : isPentax ? pentaxMeta.crop : isOlympus ? olympusMeta.crop : sonyCrop;
        if (!c.hasActiveArea && c.photometric == 32803 && crop[2] >= 16 && crop[3] >= 16 &&
            static_cast<uint64_t>(crop[0]) + crop[2] <= c.width && static_cast<uint64_t>(crop[1]) + crop[3] <= c.height) {
            c.hasActiveArea = true;
            c.activeArea[0] = crop[1];
            c.activeArea[1] = crop[0];
            c.activeArea[2] = crop[1] + crop[3];
            c.activeArea[3] = crop[0] + crop[2];
            if (c.cfaPattern.empty()) c.cfaPattern = { 0, 1, 1, 2 };
            if (c.cfaPattern.size() == 4 && c.cfaRows == 2) { // the pattern counts from the corner of the sensor
                const std::vector<uint8_t> whole = c.cfaPattern;
                for (uint32_t k = 0; k < 4; ++k) c.cfaPattern[k] = whole[(k / 2 + crop[1]) % 2 * 2 + (k + crop[0]) % 2];
            }
            if (bestRawW == c.width && bestRawH == c.height) {
                bestRawW = crop[2];
                bestRawH = crop[3];
            }
        }
        if (!c.hasNeutral && globalHasNeutral) {
            c.hasNeutral = true;
            c.neutral[0] = globalNeutral[0];
            c.neutral[1] = globalNeutral[1];
            c.neutral[2] = globalNeutral[2];
        }
        if (!c.hasColorMatrix1 && globalHasCm1) {
            c.hasColorMatrix1 = true;
            for (int k = 0; k < 9; ++k) c.colorMatrix1[k] = globalCm1[k];
        }
        if (!c.hasCamCal1 && globalHasCc1) {
            c.hasCamCal1 = true;
            for (int k = 0; k < 9; ++k) c.camCal1[k] = globalCc1[k];
        }
    }

    // Sort IFD candidates: full-res RAW CFA/LinearRaw/RGB first by area descending, then largest previews
    auto scoreCandidate = [](const RawIfdDesc& c) -> uint64_t {
        uint64_t area = static_cast<uint64_t>(c.width) * c.height;
        if (area == 0 && c.rw2JpgLen > 0) area = static_cast<uint64_t>(c.rw2JpgLen) * 8ull;
        if (area == 0 && c.jpegLength > 0) area = static_cast<uint64_t>(c.jpegLength) * 4ull;
        bool isFullResRaw = ((c.subfileType & 1u) == 0) &&
                            (c.photometric == 32803 || c.photometric == 34892 ||
                             c.photometric == 2 || c.photometric == 1 || c.photometric == 0);
        bool isSensorMode = (c.photometric == 32803 || c.photometric == 34892);
        uint64_t tier = isFullResRaw ? (isSensorMode ? 3ull : 2ull) : 1ull;
        return (tier << 56) | (area & 0x00FFFFFFFFFFFFFFull);
    };
    std::sort(candidates.begin(), candidates.end(), [&](const RawIfdDesc& a, const RawIfdDesc& b) {
        return scoreCandidate(a) > scoreCandidate(b);
    });

    // The camera's embedded JPEG previews are stored as the sensor sees the scene: turned upright here by the
    // Orientation tag of their IFD (IFD0's when they have none), as the sensor path does for the raw data
    auto orientPreview = [&](uint16_t orientation) {
        if (orientation < 2 || orientation > 8 || !outInfo.valid ||
            outInfo.bgraPixels.size() != static_cast<size_t>(outInfo.width) * outInfo.height * 4u) return;
        ApplyExifOrientationBGRA(orientation, outInfo.width, outInfo.height, outInfo.bgraPixels);
        if (orientation >= 5) std::swap(outInfo.origWidth, outInfo.origHeight);
    };
    auto tryDecodeIfd = [&](const RawIfdDesc& ifd) -> bool {
        float camToSrgb[9] = {};
        const float* camToSrgbPtr = nullptr;
        if (ifd.hasColorMatrix1) {
            float wbTmp[3] = { 1.0f, 1.0f, 1.0f };
            if (BuildCameraToSrgbMatrix(ifd.colorMatrix1, ifd.hasCamCal1, ifd.camCal1, wbTmp, camToSrgb)) {
                camToSrgbPtr = camToSrgb;
            }
        }
        if (!camToSrgbPtr && sonyMeta.hasMatrix && ifd.photometric == 32803) camToSrgbPtr = sonyMeta.camToSrgb;

        // 0. Panasonic RW2, in one of the packings of its cameras
        if (ifd.panasonic) {
            std::vector<uint16_t> rw2Samples;
            if (UnpackPanasonicSensor(data, size, panaMeta, rw2Samples)) {
                const uint16_t bits = std::clamp<uint16_t>(panaMeta.bits, 12, 16);
                const float most = static_cast<float>((1u << bits) - 1u), named = panaMeta.white;
                DemosaicAndToneMapSensor(
                    rw2Samples, ifd.width, ifd.height, 1, 32803, bits,
                    ifd.cfaRows, ifd.cfaCols, ifd.cfaPattern, ifd.blRows, ifd.blCols, ifd.blackLevels,
                    named > most * 0.25f && named <= most ? named : most,
                    ifd.hasNeutral, ifd.neutral, ifd.hasActiveArea, ifd.activeArea,
                    ifd.orientation, bestRawW, bestRawH, fmtLabel, outInfo, camToSrgbPtr);
                return true;
            }
        }

        // 1. Panasonic RW2 JpgFromRaw tag (0x002E)
        if (ifd.rw2JpgOff > 0 && ifd.rw2JpgLen > 32 &&
            static_cast<uint64_t>(ifd.rw2JpgOff) + ifd.rw2JpgLen <= size)
        {
            if (DetailLayeredAndHdrImg::DecodeEmbeddedWicBuffer(data + ifd.rw2JpgOff, ifd.rw2JpgLen, fmtLabel, outInfo)) {
                if (bestRawW > outInfo.origWidth) { outInfo.origWidth = bestRawW; outInfo.origHeight = bestRawH; }
                orientPreview(ifd.orientation);
                return true;
            }
        }

        // 2. Explicit JPEGInterchangeFormat (0x0201 / 0x0202)
        if (ifd.jpegOffset > 0 && ifd.jpegLength > 32 &&
            static_cast<uint64_t>(ifd.jpegOffset) + ifd.jpegLength <= size)
        {
            const uint8_t* jp = data + ifd.jpegOffset;
            LosslessJpegResult lj;
            if (ifd.width > 0 && ifd.height > 0 && DecodeLosslessJpegSOF3(jp, ifd.jpegLength, lj)) {
                if (lj.samples.size() >= static_cast<size_t>(ifd.width) * ifd.height * ifd.spp) {
                    DemosaicAndToneMapSensor(
                        lj.samples, ifd.width, ifd.height, ifd.spp, ifd.photometric, lj.precision,
                        ifd.cfaRows, ifd.cfaCols, ifd.cfaPattern, ifd.blRows, ifd.blCols, ifd.blackLevels,
                        ifd.whiteLevel, ifd.hasNeutral, ifd.neutral, ifd.hasActiveArea, ifd.activeArea,
                        ifd.orientation, bestRawW, bestRawH, fmtLabel, outInfo, camToSrgbPtr);
                    return true;
                }
            }
            if (DetailLayeredAndHdrImg::DecodeEmbeddedWicBuffer(jp, ifd.jpegLength, fmtLabel, outInfo)) {
                if (bestRawW > outInfo.origWidth) { outInfo.origWidth = bestRawW; outInfo.origHeight = bestRawH; }
                orientPreview(ifd.orientation);
                return true;
            }
        }

        if (ifd.width == 0 || ifd.height == 0 || ifd.width > 16384 || ifd.height > 16384) return false;
        if (static_cast<uint64_t>(ifd.width) * ifd.height > 64ull * 1024ull * 1024ull) return false;

        // Single-strip baseline/lossy JPEG preview (Compression 6 or 7) -> WIC directly
        if ((ifd.compression == 6 || ifd.compression == 7 || ifd.compression == 34892) &&
            ifd.stripOffsets.size() == 1 && ifd.tileOffsets.empty())
        {
            uint32_t sOff = ifd.stripOffsets[0];
            uint32_t sLen = ifd.stripByteCounts.empty()
                ? ((sOff < size) ? static_cast<uint32_t>(size - sOff) : 0u)
                : ifd.stripByteCounts[0];
            if (sOff > 0 && sLen > 16 && static_cast<uint64_t>(sOff) + sLen <= size &&
                data[sOff] == 0xFF && data[sOff + 1] == 0xD8)
            {
                LosslessJpegResult ljCheck;
                if (!DecodeLosslessJpegSOF3(data + sOff, sLen, ljCheck)) {
                    if (DetailLayeredAndHdrImg::DecodeEmbeddedWicBuffer(data + sOff, sLen, fmtLabel, outInfo)) {
                        if (bestRawW > outInfo.origWidth) { outInfo.origWidth = bestRawW; outInfo.origHeight = bestRawH; }
                        orientPreview(ifd.orientation);
                        return true;
                    }
                    return false;
                }
            }
        }

        // 3. Stripped or Tiled RAW/DNG/TIFF sample unpacking
        const bool isTiled = !ifd.tileOffsets.empty() && ifd.tileWidth > 0 && ifd.tileLength > 0;
        const bool isStripped = !isTiled && !ifd.stripOffsets.empty();
        if (!isTiled && !isStripped) return false;
        if (ifd.compression != 1 && ifd.compression != 7 && ifd.compression != 8 &&
            ifd.compression != 32946 && ifd.compression != 32773 && ifd.compression != 34892 &&
            ifd.compression != 32767 && ifd.compression != 34713 &&
            ifd.compression != 34316 && ifd.compression != 34826 &&
            ifd.compression != 65535 && ifd.compression != 32768)
        {
            return false;
        }

        // The smaller lossless sizes (M, S) of newer Sony cameras hold brightness and colour, not RGB: their JPEG is shown instead
        if (isSony && ifd.compression == 7 && ifd.spp == 3) return false;

        const uint16_t effSpp = std::clamp<uint16_t>(ifd.spp, 1, 4);
        const bool planar = (ifd.planarConfig == 2 && effSpp > 1);
        const uint16_t blockSpp = planar ? 1 : effSpp;
        uint16_t detectedNominalBps = ifd.bps;

        std::vector<uint16_t> fullSamples(static_cast<size_t>(ifd.width) * ifd.height * effSpp, 0);

        auto decodeBlock = [&](const uint8_t* cPtr, size_t cLen, uint32_t bw, uint32_t bh, std::vector<uint16_t>& blockOut) -> bool {
            if (cLen == 0) return false;
            if (isOlympus && blockSpp == 1 && ifd.bps >= 12 && cLen < static_cast<size_t>(bw) * bh * 2u &&
                (ifd.compression == 1 || ifd.compression == 32768 || ifd.compression == 65535)) {
                // Olympus calls its samples uncompressed, whatever they are: the size tells the plain packings
                detectedNominalBps = 12;
                if (UnpackOlympusPlain(cPtr, cLen, bw, bh, blockOut)) return true;
                detectedNominalBps = olympusMeta.bits;
                return UnpackOlympusOrfSensor(cPtr, cLen, bw, bh, olympusMeta, blockOut);
            }
            if (ifd.compression == 65535 && blockSpp == 1) { // Pentax PEF Lossless Huffman
                uint16_t effBps = (ifd.bps >= 8 && ifd.bps <= 16) ? ifd.bps : 12u;
                detectedNominalBps = effBps;
                return UnpackPentaxPefHuffmanSensor(cPtr, cLen, bw, bh, effBps, pentaxMeta, blockOut);
            }
            if (ifd.compression == 32767 && blockSpp == 1) {
                // Sony: a byte for each sample is ARW 2 (whatever BitsPerSample says), 12 bits are packed, else it is ARW 1
                const size_t count = static_cast<size_t>(bw) * bh;
                detectedNominalBps = 12;
                if (cLen == count || ifd.bps == 8 || (cLen > count && cLen < count + count / 64)) {
                    const bool curve = sonyMeta.curveLut.size() == 4096;
                    if (curve) detectedNominalBps = 14;
                    return UnpackSonyArw2Sensor(cPtr, cLen, bw, bh, curve ? sonyMeta.curveLut.data() : nullptr, blockOut);
                }
                if (cLen >= count + count / 2) return UnpackSony12BitSensor(cPtr, cLen, bw, bh, blockOut);
                return UnpackSonyArw1Sensor(cPtr, cLen, bw, bh, blockOut);
            }
            if (isNikon && blockSpp == 1 && (ifd.compression == 34713 || (ifd.compression == 1 && ifd.bps == 14))) {
                // Some cameras call plain samples compressed, and 14 bits can be packed from the lowest bit up
                if (ifd.compression == 34713 || cLen != static_cast<size_t>(bw) * bh * 2u) {
                    const int plain = UnpackNikonPlain(cPtr, cLen, bw, bh, ifd.bps, nikonMeta.named, blockOut);
                    if (plain >= 0) return plain == 1;
                }
            }
            if (ifd.compression == 34713 && blockSpp == 1) { // Nikon's differences
                return UnpackNikonNefHuffmanSensor(cPtr, cLen, bw, bh, ifd.bps, nikonMeta, blockOut);
            }
            if (ifd.compression == 1) {
                // Sony's uncompressed 14 bit samples stand in 16 bits each
                const size_t words = static_cast<size_t>(bw) * bh * blockSpp * 2u;
                if (isSony && ifd.bps > 8 && cLen > words) cLen = words;
                return UnpackRawSamplesFromBytes(cPtr, cLen, bw, bh, blockSpp, ifd.bps, be, ifd.predictor, blockOut);
            }
            if (ifd.compression == 8 || ifd.compression == 32946) {
                std::vector<uint8_t> inflated;
                size_t maxExpected = static_cast<size_t>(bw) * bh * blockSpp * 2u + 4096u;
                if (!InflateZlibOrRaw(cPtr, cLen, inflated, maxExpected)) return false;
                return UnpackRawSamplesFromBytes(inflated.data(), inflated.size(), bw, bh, blockSpp, ifd.bps, be, ifd.predictor, blockOut);
            }
            if (ifd.compression == 32773) {
                size_t expectedBytes = (ifd.bps == 8)
                    ? (static_cast<size_t>(bw) * bh * blockSpp)
                    : ((ifd.bps == 16) ? (static_cast<size_t>(bw) * bh * blockSpp * 2u)
                                       : ((static_cast<size_t>(bw) * blockSpp * ifd.bps + 7u) / 8u) * bh);
                std::vector<uint8_t> unpackedRle;
                if (!DecodePackBitsBuffer(cPtr, cLen, expectedBytes, unpackedRle)) return false;
                return UnpackRawSamplesFromBytes(unpackedRle.data(), unpackedRle.size(), bw, bh, blockSpp, ifd.bps, be, ifd.predictor, blockOut);
            }
            if (ifd.compression == 7 || ifd.compression == 34892) {
                LosslessJpegResult lj;
                if (DecodeLosslessJpegSOF3(cPtr, cLen, lj)) {
                    detectedNominalBps = lj.precision;
                    const size_t targetCount = static_cast<size_t>(bw) * bh * blockSpp;
                    // The components of a JPEG pixel can be a block of the sensor, 2x2 as a rule (DNG, lossless ARW)
                    const uint32_t mx = lj.width ? bw / lj.width : 0u, my = lj.height ? bh / lj.height : 0u;
                    if (blockSpp == 1 && my > 1u && mx * my == lj.components && mx * lj.width == bw && my * lj.height == bh &&
                        lj.samples.size() == targetCount)
                    {
                        blockOut.assign(targetCount, 0);
                        const uint16_t* q = lj.samples.data();
                        for (uint32_t qy = 0; qy < lj.height; ++qy)
                            for (uint32_t qx = 0; qx < lj.width; ++qx)
                                for (uint32_t k = 0; k < lj.components; ++k)
                                    blockOut[static_cast<size_t>(qy * my + k / mx) * bw + qx * mx + k % mx] = *q++;
                        return true;
                    }
                    if (lj.samples.size() == targetCount) {
                        blockOut = std::move(lj.samples);
                        return true;
                    }
                    if (lj.samples.size() > targetCount) {
                        // Padded SOF3 edge block
                        size_t sofRowElems = static_cast<size_t>(lj.width) * lj.components;
                        size_t dstRowElems = static_cast<size_t>(bw) * blockSpp;
                        if (sofRowElems >= dstRowElems && lj.height >= bh) {
                            blockOut.assign(targetCount, 0);
                            for (uint32_t ry = 0; ry < bh; ++ry) {
                                std::memcpy(&blockOut[static_cast<size_t>(ry) * dstRowElems],
                                            &lj.samples[static_cast<size_t>(ry) * sofRowElems],
                                            dstRowElems * sizeof(uint16_t));
                            }
                            return true;
                        }
                        blockOut.assign(lj.samples.begin(), lj.samples.begin() + targetCount);
                        return true;
                    }
                    return false;
                }
                if (lj.isLossyJpeg && blockSpp >= 1) {
                    ExtendedImageInfo tileImg;
                    if (DetailLayeredAndHdrImg::DecodeEmbeddedWicBuffer(cPtr, cLen, fmtLabel, tileImg) &&
                        tileImg.valid && tileImg.width >= bw && tileImg.height >= bh)
                    {
                        detectedNominalBps = 8;
                        blockOut.assign(static_cast<size_t>(bw) * bh * blockSpp, 0);
                        for (uint32_t ry = 0; ry < bh; ++ry) {
                            for (uint32_t rx = 0; rx < bw; ++rx) {
                                const uint8_t* spx = &tileImg.bgraPixels[(static_cast<size_t>(ry) * tileImg.width + rx) * 4u];
                                size_t di = (static_cast<size_t>(ry) * bw + rx) * blockSpp;
                                if (blockSpp >= 3) {
                                    blockOut[di + 0] = spx[2];
                                    blockOut[di + 1] = spx[1];
                                    blockOut[di + 2] = spx[0];
                                } else {
                                    blockOut[di] = spx[1];
                                }
                            }
                        }
                        return true;
                    }
                }
            }
            return false;
        };

        std::vector<uint16_t> blockBuf;
        if (isStripped) {
            uint32_t rps = (ifd.rowsPerStrip == 0 || ifd.rowsPerStrip > ifd.height) ? ifd.height : ifd.rowsPerStrip;
            uint32_t stripsPerPlane = (ifd.height + rps - 1u) / rps;
            uint32_t numPlanes = planar ? effSpp : 1u;
            if (ifd.stripOffsets.size() < static_cast<size_t>(stripsPerPlane) * numPlanes) return false;

            for (uint32_t pl = 0; pl < numPlanes; ++pl) {
                for (uint32_t s = 0; s < stripsPerPlane; ++s) {
                    size_t idx = static_cast<size_t>(pl) * stripsPerPlane + s;
                    uint32_t off = ifd.stripOffsets[idx];
                    uint32_t y0 = s * rps;
                    uint32_t sh = std::min(rps, ifd.height - y0);
                    uint32_t byteCnt = 0;
                    if (idx < ifd.stripByteCounts.size()) {
                        byteCnt = ifd.stripByteCounts[idx];
                    } else if (off < size) {
                        byteCnt = static_cast<uint32_t>(size - off);
                    }
                    if (off == 0 || byteCnt == 0 || static_cast<uint64_t>(off) + byteCnt > size) return false;
                    if (!decodeBlock(data + off, byteCnt, ifd.width, sh, blockBuf)) return false;

                    if (!planar) {
                        size_t rowElems = static_cast<size_t>(ifd.width) * effSpp;
                        std::memcpy(&fullSamples[static_cast<size_t>(y0) * rowElems],
                                    blockBuf.data(),
                                    static_cast<size_t>(sh) * rowElems * sizeof(uint16_t));
                    } else {
                        for (uint32_t ry = 0; ry < sh; ++ry) {
                            for (uint32_t rx = 0; rx < ifd.width; ++rx) {
                                fullSamples[((static_cast<size_t>(y0 + ry) * ifd.width + rx) * effSpp) + pl] =
                                    blockBuf[static_cast<size_t>(ry) * ifd.width + rx];
                            }
                        }
                    }
                }
            }
        } else {
            uint32_t tilesX = (ifd.width + ifd.tileWidth - 1u) / ifd.tileWidth;
            uint32_t tilesY = (ifd.height + ifd.tileLength - 1u) / ifd.tileLength;
            uint32_t tilesPerPlane = tilesX * tilesY;
            uint32_t numPlanes = planar ? effSpp : 1u;
            if (ifd.tileOffsets.size() < static_cast<size_t>(tilesPerPlane) * numPlanes ||
                ifd.tileByteCounts.size() < static_cast<size_t>(tilesPerPlane) * numPlanes)
            {
                return false;
            }
            for (uint32_t pl = 0; pl < numPlanes; ++pl) {
                for (uint32_t tyIdx = 0; tyIdx < tilesY; ++tyIdx) {
                    for (uint32_t txIdx = 0; txIdx < tilesX; ++txIdx) {
                        size_t idx = (static_cast<size_t>(pl) * tilesY + tyIdx) * tilesX + txIdx;
                        uint32_t off = ifd.tileOffsets[idx];
                        uint32_t byteCnt = ifd.tileByteCounts[idx];
                        if (off == 0 || byteCnt == 0 || static_cast<uint64_t>(off) + byteCnt > size) return false;
                        if (!decodeBlock(data + off, byteCnt, ifd.tileWidth, ifd.tileLength, blockBuf)) return false;

                        uint32_t x0 = txIdx * ifd.tileWidth;
                        uint32_t y0 = tyIdx * ifd.tileLength;
                        uint32_t copyW = std::min(ifd.tileWidth, ifd.width - x0);
                        uint32_t copyH = std::min(ifd.tileLength, ifd.height - y0);
                        for (uint32_t ry = 0; ry < copyH; ++ry) {
                            if (!planar) {
                                std::memcpy(
                                    &fullSamples[(static_cast<size_t>(y0 + ry) * ifd.width + x0) * effSpp],
                                    &blockBuf[static_cast<size_t>(ry) * ifd.tileWidth * effSpp],
                                    static_cast<size_t>(copyW) * effSpp * sizeof(uint16_t));
                            } else {
                                for (uint32_t rx = 0; rx < copyW; ++rx) {
                                    fullSamples[((static_cast<size_t>(y0 + ry) * ifd.width + (x0 + rx)) * effSpp) + pl] =
                                        blockBuf[static_cast<size_t>(ry) * ifd.tileWidth + rx];
                                }
                            }
                        }
                    }
                }
            }
        }

        // Canon .cr2 horizontal slice unslicing (tag 0xC640: [count, sliceWidth, lastSliceWidth])
        if (ifd.hasCr2Slices && (ifd.cr2Slices[0] > 0 || ifd.cr2Slices[2] > 0)) {
            UnsliceCanonCr2Sensor(ifd.width, ifd.height, effSpp, ifd.cr2Slices, fullSamples);
        }

        uint16_t blRows = ifd.blRows, blCols = ifd.blCols;
        std::vector<float> blackLevels = ifd.blackLevels;
        float whiteLevel = ifd.whiteLevel;
        if (isSony && ifd.photometric == 32803 && (detectedNominalBps == 12 || detectedNominalBps == 14)) {
            // The levels count in 14 bits also for 12 bit samples, where they would be too high to be levels of 12 bits
            const bool twelve = detectedNominalBps == 12;
            if (blackLevels.empty() && sonyMeta.black[0] >= 0.0f) {
                blRows = blCols = 2;
                for (const float b : sonyMeta.black) blackLevels.push_back(twelve && sonyMeta.black[0] >= 256.0f ? b * 0.25f : b);
            }
            if (whiteLevel <= 0.0f && sonyMeta.white > 0.0f) whiteLevel = twelve && sonyMeta.white > 4095.0f ? sonyMeta.white * 0.25f : sonyMeta.white;
        }
        DemosaicAndToneMapSensor(
            fullSamples, ifd.width, ifd.height, effSpp, ifd.photometric, detectedNominalBps,
            ifd.cfaRows, ifd.cfaCols, ifd.cfaPattern, blRows, blCols, blackLevels,
            whiteLevel, ifd.hasNeutral, ifd.neutral, ifd.hasActiveArea, ifd.activeArea,
            ifd.orientation, bestRawW, bestRawH, fmtLabel, outInfo, camToSrgbPtr);
        return true;
    };

    for (const auto& cand : candidates) {
        if (tryDecodeIfd(cand)) return true;
    }

    // Fallback scan for any embedded validated JPEG/PNG stream (e.g. Olympus MakerNote 0x2020 preview)
    if (FindAndDecodeBestEmbeddedRaster(data, size, fmtLabel, outInfo, 8)) {
        if (bestRawW > outInfo.origWidth) { outInfo.origWidth = bestRawW; outInfo.origHeight = bestRawH; }
        orientPreview(globalOrientation);
        return true;
    }

    // Final WIC fallback (e.g. Microsoft Raw Image Extension for proprietary vendor compressed streams)
    if (DetailLayeredAndHdrImg::DecodeEmbeddedWicBuffer(data, size, fmtLabel, outInfo)) {
        return true;
    }

    return false;
}

} // namespace DetailVectorAndRawImg
} // namespace Formats
