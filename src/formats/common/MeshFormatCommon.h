#pragma once
// MeshFormatCommon.h — the helpers the 3D model and CAD readers share, one header per subject.
// Included inside `namespace Explorer2` by the Mesh3DReaders*.cpp files and by the format headers that need it.

#include "../../ByteIO.h"
#include "../../Lz4Block.h"
#include "MeshBuild3D.h"
#include "FemSolidSurfaceCommon.h"
#include "../cad/Scad.h"
#include "../cad/StepCad.h"

#ifndef E2_DRACO_NOINLINE
#if defined(_MSC_VER)
#define E2_DRACO_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define E2_DRACO_NOINLINE __attribute__((noinline))
#else
#define E2_DRACO_NOINLINE
#endif
#endif

namespace Formats { bool ParseCadKernelArchiveOrStream(const uint8_t* data, size_t size, const std::wstring& ext, LoadedMesh3D& mesh); }

#include "BrushCsgCommon.h"
#include "DccSceneCommon.h"
#include "UsdCrateCompression.h"
#include "MayaMeshCommon.h"
#include "AutoCadDwgCommon.h"
#include "PointCloudGlyphs.h"
#include "AcisParasolidCommon.h"
#include "GameAxisCommon.h"
#include "CadPackageCommon.h"
#include "Cal3DSkeletonCommon.h"
#include "DccSculptCommon.h"
#include "GaussianSplatCommon.h"
#include "UsdAlembicMath.h"
#include "CadAxisCommon.h"
#include "MeshoptCodec.h"
#include "IdTech3SkelCommon.h"
#include "MmdCommon.h"
#include "IdTech4Md5Common.h"
#include "ActorXCommon.h"
#include "GodotResourceCommon.h"
#include "DemTerrainCommon.h"
