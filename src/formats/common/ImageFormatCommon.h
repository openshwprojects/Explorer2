#pragma once
// ImageFormatCommon.h — the helpers the image readers share, one header per subject, in the order they build on each other.
// Included inside `namespace Explorer2` in `ImageFormatLoader.cpp` before `formats/*.h`.

#include "../../BrotliDecode.h"
#include "../../StreamCodecs.h"

namespace Explorer2_DetailForward {} // keep file self-documenting when included inside namespace Explorer2

#include "PngPureDecode.h"
#include "LayeredImageCommon.h"
#include "BasisUniversalCodec.h"

namespace Formats { namespace DetailBrotli = ::Explorer2::Brotli; }

#include "BaselineJpegRawChannels.h"
#include "DpxCineonCommon.h"
#include "ZipArtworkCommon.h"
#include "PaletteSwatchCommon.h"
#include "ColorLutCommon.h"

namespace Formats { inline bool DecodeWindowsWmf(const uint8_t* data, size_t size, uint32_t maxDimension, ExtendedImageInfo& outInfo); }

#include "ImageReadHelpers.h"
#include "BgraDrawing.h"
#include "EmbeddedRasterScan.h"
#include "LosslessJpegSof3.h"
#include "TiffTagCommon.h"
#include "RawSensorDevelop.h"
#include "RawVendorDecls.h"
#include "TiffRawIfdWalk.h"
#include "DibDecode.h"
#include "ZipThumbnail.h"
#include "AsciiNumberParse.h"
#include "RiffCdrPreview.h"
#include "PostScriptArtwork.h"
#include "EmbroideryStitches.h"
#include "AnsiSixelCommon.h"
#include "ConsoleGpuSurface.h"
#include "IsoBmffStillCommon.h"
#include "../images/AvifHeifDecode.h"
