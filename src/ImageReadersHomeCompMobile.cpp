// ImageReadersHomeCompMobile.cpp — Modular Home-Computer, Handheld/Mobile OS & Modern Console GPU Texture Readers
#include "ImageFormatLoader.h"
#include "ImageExtensions.h"
#include "FormatSupport.h"
#include "PathUtils.h"
#include "ZipDeflate.h"
#include "StreamCodecs.h"
#include "ByteIO.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace Explorer2 {

namespace {
#include "formats/common/GpuTextureCodecs.h"
} // namespace

#include "formats/common/FormatPrologueCommon.h"
#include "formats/common/FormatLoaderDispatch.h"
#include "formats/common/ConsolePixelFormats.h"

#include "formats/images/FoxEngineFtexImage.h"
#include "formats/images/PlayStation4GnfImage.h"
#include "formats/images/AtariStNeoChrome.h"
#include "formats/images/MsxScreen2Sc2Image.h"
#include "formats/images/Commodore64ArtStudioOcp.h"
#include "formats/images/GemRasterImgImage.h"
#include "formats/images/MacPaintPntgImage.h"
#include "formats/images/SymbianEpocMbmImage.h"
#include "formats/images/PalmOsTbmpBitmap.h"
#include "formats/images/NokiaLogoNlmBitmap.h"

namespace {

bool SniffFtex(const uint8_t* data, size_t size) {
    return size >= 80u && std::memcmp(data, "FTEX", 4) == 0;
}

bool SniffPs4Gnf(const uint8_t* data, size_t size) {
    return size >= 48u && std::memcmp(data, "GNF ", 4) == 0;
}

bool SniffSymbianMbm(const uint8_t* data, size_t size) {
    return size >= 68u && ByteIO::RdU32LE(data) == 0x10000037u && ByteIO::RdU32LE(data + 4u) == 0x10000042u;
}

bool SniffNokiaNlm(const uint8_t* data, size_t size) {
    return size >= 11u && std::memcmp(data, "NLM ", 4) == 0 && data[4] == 1u && data[9] == 1u;
}

constexpr LoaderDispatch::ImageEntry kHomeCompMobileImageTable[] = {
    { L".ftex", Formats::DecodeFoxEngineFtexImage,       SniffFtex       },
    { L".gnf",  Formats::DecodePlayStation4GnfImage,     SniffPs4Gnf     },
    { L".neo",  Formats::DecodeAtariStNeoChrome                          },
    { L".sc2",  Formats::DecodeMsxScreen2Sc2Image                        },
    { L".ocp",  Formats::DecodeCommodore64ArtStudioOcp                   },
    { L".gem",  Formats::DecodeGemRasterImgImage                         },
    { L".pntg", Formats::DecodeMacPaintPntgImage                         },
    { L".mbm",  Formats::DecodeSymbianEpocMbmImage,      SniffSymbianMbm },
    { L".tbmp", Formats::DecodePalmOsTbmpBitmap                          },
    { L".nlm",  Formats::DecodeNokiaLogoNlmBitmap,       SniffNokiaNlm   },
};

} // namespace

namespace ImageExt {

bool IsHomeCompOrMobileImageExt(std::wstring_view extLower) {
    return LoaderDispatch::HasImageExt(kHomeCompMobileImageTable, extLower);
}

} // namespace ImageExt

bool TryDecodeHomeCompOrMobileImage(
    const uint8_t* data,
    size_t size,
    const std::wstring& extLower,
    uint32_t maxDimension,
    ExtendedImageInfo& outInfo)
{
    bool matched = false;
    return LoaderDispatch::DispatchImage(kHomeCompMobileImageTable, data, size, extLower, maxDimension, outInfo, matched);
}

} // namespace Explorer2
