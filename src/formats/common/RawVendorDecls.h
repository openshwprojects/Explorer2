#pragma once
// RawVendorDecls.h — What each camera maker's reader supplies to the shared TIFF walk (declarations)
// Part of ImageFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailVectorAndRawImg {

// Vendor-specific Camera RAW MakerNote / sensor unpacker forward declarations
// (implementations live in formats/SonyArw.h, NikonNef.h, PanasonicRw2.h, PentaxPef.h, OlympusOrf.h, CanonCr2.h)
struct NikonMetaParams {
    bool named = false;   // the model begins with NIKON
    uint16_t nefComp = 3; // 1 and 4 lossy, 3 lossless, 8 small, 13 and 14 high efficiency
    bool be = true;
    std::vector<uint8_t> linearization; // tag 0x96: predictors and value table
    float black[4] = { -1.0f, -1.0f, -1.0f, -1.0f }; // counts in 14 bits
    float wb[3] = {}; // gains of red, green, blue
    uint32_t crop[4] = {}; // left, top, width, height
};

struct PentaxMetaParams {
    std::vector<uint16_t> codes; // 4096: for the next 12 bits the length of the code, then its meaning
    float black[4] = { -1.0f, -1.0f, -1.0f, -1.0f };
    float wb[3] = {}; // gains of red, green, blue
    uint32_t crop[4] = {}; // left, top, width, height
};

struct OlympusMetaParams {
    // The constants of the packing, tags 0x0640 to 0x0653. These are what files of 12 bits say
    int32_t code[20] = { 0, 5, 0, 2, 5, 4, 3, 2, 3, 4, 0, 0, 0, 0, 0, 0, 7, 15, 12, 5 };
    uint16_t bits = 12;
    float black[4] = { -1.0f, -1.0f, -1.0f, -1.0f }; // counts in 12 bits
    float wb[3] = {}; // gains of red, green, blue
    uint32_t crop[4] = {}; // left, top, width, height
};

// What a Sony file says about its samples, in its raw IFD or in the encrypted SR2 data
struct SonyMetaParams {
    std::vector<uint16_t> curveLut; // 4096 values, from the four points of the tone curve
    float black[4] = { -1.0f, -1.0f, -1.0f, -1.0f }; // both levels count in 14 bits
    float white = 0.0f;
    float wb[3] = {}; // gains of red, green, blue
    bool hasMatrix = false;
    float camToSrgb[9] = {};
    uint32_t cropW = 0, cropH = 0;
};

// Panasonic's own tags of an RW2 file
struct PanasonicMetaParams {
    uint32_t width = 0, height = 0, dataOff = 0;
    bool old = false;          // the first cameras: the data stands at StripOffsets, in the order of the file
    uint16_t version = 4, bits = 12;
    uint32_t border[4] = {};   // top, left, bottom, right of the picture on the sensor
    float black[3] = { -1.0f, -1.0f, -1.0f };
    uint16_t white = 0;
    float wb[3] = {}, oldWb[2] = {};
    // Version 8
    bool plain = true;         // no tone curve, no shifts
    uint16_t first[4] = {}, codeLen[17] = {}, codeBits[17] = {};
    size_t codes = 0;
    std::vector<uint32_t> stripOff, stripPos, stripBits, stripW, stripH;
};

inline void ReadPanasonicTag(uint16_t tag, uint32_t count, const uint8_t* p, size_t avail, bool be, PanasonicMetaParams& out);
inline bool UnpackPanasonicSensor(const uint8_t* data, size_t size, const PanasonicMetaParams& m, std::vector<uint16_t>& out);

inline void ReadSonyTag(uint16_t tag, uint16_t type, uint32_t count, const uint8_t* p, size_t avail, bool be, SonyMetaParams& out);
inline void ReadSonySr2Private(const uint8_t* data, size_t size, uint32_t ifdOff, bool be, SonyMetaParams& out);

inline bool UnpackSonyArw2Sensor(
    const uint8_t* src, size_t srcLen, uint32_t width, uint32_t height,
    const uint16_t* optCurveLut4096,
    std::vector<uint16_t>& outSamples);

inline bool UnpackSonyArw1Sensor(
    const uint8_t* src, size_t srcLen, uint32_t width, uint32_t height,
    std::vector<uint16_t>& outSamples);

inline bool UnpackSony12BitSensor(
    const uint8_t* src, size_t srcLen, uint32_t width, uint32_t height,
    std::vector<uint16_t>& outSamples);

inline void ParseNikonMakerNote(const uint8_t* mn, size_t mnLen, NikonMetaParams& out);
inline int UnpackNikonPlain(const uint8_t* src, size_t srcLen, uint32_t width, uint32_t height, uint16_t bps, bool named, std::vector<uint16_t>& out);

inline bool UnpackNikonNefHuffmanSensor(
    const uint8_t* src, size_t srcLen,
    uint32_t width, uint32_t height, uint16_t bps,
    const NikonMetaParams& nm,
    std::vector<uint16_t>& outSamples);

inline void ParsePentaxMakerNote(
    const uint8_t* tiffData, size_t tiffSize,
    const uint8_t* mn, size_t mnLen,
    bool parentBe, PentaxMetaParams& out);

inline bool UnpackPentaxPefHuffmanSensor(
    const uint8_t* src, size_t srcLen,
    uint32_t width, uint32_t height, uint16_t bps,
    const PentaxMetaParams& pm,
    std::vector<uint16_t>& outSamples);

inline void ParseOlympusMakerNote(const uint8_t* data, size_t size, const uint8_t* mn, size_t mnLen, bool fileBe, OlympusMetaParams& out);
inline bool UnpackOlympusPlain(const uint8_t* src, size_t srcLen, uint32_t width, uint32_t height, std::vector<uint16_t>& out);

inline bool UnpackOlympusOrfSensor(
    const uint8_t* src, size_t srcLen, uint32_t width, uint32_t height,
    const OlympusMetaParams& m, std::vector<uint16_t>& outSamples);

inline void UnsliceCanonCr2Sensor(
    uint32_t width, uint32_t height, uint16_t effSpp,
    const uint16_t cr2Slices[3],
    std::vector<uint16_t>& fullSamples);

} // namespace DetailVectorAndRawImg
} // namespace Formats
