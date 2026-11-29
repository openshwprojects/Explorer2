// Mesh3DReadersTilesCfd.cpp — Modular OGC 3D Tiles, Multiphysics CFD/FEM, Houdini/RenderWare & XRAW Voxel Readers
#include "Mesh3DReaders.h"
#include "FormatSupport.h"
#include "PathUtils.h"
#include "JsonDom.h"
#include "ByteIO.h"
#include "ReaderTextUtils.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <numeric>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Explorer2 {

namespace MeshReaders {
bool ParseEmbeddedGlbSlice(const uint8_t* data, size_t size, LoadedMesh3D& outMesh);
} // namespace MeshReaders

#include "formats/common/FormatPrologueCommon.h"
#include "formats/common/FormatLoaderDispatch.h"
#include "formats/common/MeshBuild3D.h"
#include "formats/common/VoxelMesh3D.h"
#include "formats/common/FemSolidSurfaceCommon.h"

#include "formats/3d/RenderWareAsciiRwx.h"
#include "formats/3d/HoudiniClassicGeoMesh.h"
#include "formats/3d/TetGenPolyBoundary.h"
#include "formats/3d/Su2CfdMesh.h"
#include "formats/3d/AflrUgridMesh.h"
#include "formats/3d/Cesium3DTilesB3dm.h"
#include "formats/3d/Cesium3DTilesI3dm.h"
#include "formats/3d/Cesium3DTilesPnts.h"
#include "formats/3d/MagicaVoxelXraw.h"
#include "formats/3d/GammaInriaMeshb.h"

namespace MeshReaders {

namespace {
constexpr LoaderDispatch::MeshEntry kTilesCfdMeshTable[] = {
    { L".rwx",   Formats::ParseRenderWareAsciiRwx    },
    { L".geo",   Formats::ParseHoudiniClassicGeoMesh },
    { L".poly",  Formats::ParseTetGenPolyBoundary    },
    { L".su2",   Formats::ParseSu2CfdMesh            },
    { L".ugrid", Formats::ParseAflrUgridMesh         },
    { L".b3dm",  Formats::ParseCesium3DTilesB3dm     },
    { L".i3dm",  Formats::ParseCesium3DTilesI3dm     },
    { L".pnts",  Formats::ParseCesium3DTilesPnts     },
    { L".xraw",  Formats::ParseMagicaVoxelXraw       },
    { L".meshb", Formats::ParseGammaInriaMeshb       },
};
} // namespace

bool IsTilesOrCfd3DExtension(const std::wstring& extLower) {
    return LoaderDispatch::HasMeshExt(kTilesCfdMeshTable, extLower);
}

bool TryParseTilesOrCfdMesh(
    const std::wstring& extLower,
    const uint8_t* data,
    size_t size,
    const std::wstring& fullPath,
    LoadedMesh3D& outMesh)
{
    bool matched = false;
    return LoaderDispatch::DispatchMesh(kTilesCfdMeshTable, extLower, data, size, fullPath, outMesh, matched);
}

} // namespace MeshReaders

} // namespace Explorer2
