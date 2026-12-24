#pragma once
// DocFormatCommon.h — the helpers the document, data, GIS, media and security readers share, one header per subject.
// Included inside namespace Explorer2 in the DocReaders*.cpp files after Parquet.h, Kml.h, Sqlite.h, ContentLines.h, GpsTrackMap.h.
// E2_DOC_FORMAT_CORE_ONLY leaves out everything the small reader units do not use.

#ifndef E2_DOC_FORMAT_CORE_ONLY
#include "ContentLines.h"
#include "SpreadsheetXmlCommon.h"
#include "WordXmlCommon.h"
#include "PresentationXmlCommon.h"

#ifndef CERT_SHA256_HASH_PROP_ID
#define CERT_SHA256_HASH_PROP_ID 107
#endif
#endif // E2_DOC_FORMAT_CORE_ONLY

#ifndef E2_DOC_FORMAT_CORE_ONLY
#include "LegacyOfficeCommon.h"
#include "AudioHeaderCommon.h"
#endif // E2_DOC_FORMAT_CORE_ONLY

#include "BinarySysDocCommon.h"

#ifndef E2_DOC_FORMAT_CORE_ONLY
#include "X509Asn1Common.h"
#include "PacketDissect.h"
#endif // E2_DOC_FORMAT_CORE_ONLY

#include "ProtobufFlatbufferCommon.h"
#include "GeoSciCommon.h"
#include "LegacyTextDecode.h"

#ifndef E2_DOC_FORMAT_CORE_ONLY

#include "MediaDocTextCommon.h"
#include "MimeMessage.h"
#include "RtfLzfu.h"
#include "OggStreamCommon.h"
#endif // E2_DOC_FORMAT_CORE_ONLY

#include "StructuredDataCommon.h"

#ifndef E2_DOC_FORMAT_CORE_ONLY
#include "AppleIwaStream.h"
#include "AppleIWorkPackage.h"
#endif // E2_DOC_FORMAT_CORE_ONLY

#ifndef E2_DOC_FORMAT_CORE_ONLY
#include "CloudSecOpsCommon.h"
#include "DelimitedTextCommon.h"
#include "ZipPackageReader.h"
#endif // E2_DOC_FORMAT_CORE_ONLY
