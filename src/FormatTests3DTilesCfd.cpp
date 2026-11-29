// FormatTests3DTilesCfd.cpp — Stage 15 self-tests for RenderWare ASCII (.rwx), Houdini Classic (.geo),
// TetGen PLC (.poly), Stanford SU2 CFD (.su2), NASA AFLR3 (.ugrid), Cesium 3D Tiles (.b3dm, .i3dm, .pnts),
// MagicaVoxel (.xraw), and INRIA Gamma3 / libMeshb (.meshb) 3D readers.
#include "SelfTestCommon.h"
#include "TestBytes.h"
#include "Model3DViewer.h"
#include "PathUtils.h"
#include "ReaderGuard.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace Explorer2::SelfTestSuite {

namespace {

std::vector<uint8_t> BuildMinimalSingleTriGlb() {
    using namespace TestBytes;
    std::string js =
        "{\"asset\":{\"version\":\"2.0\"},"
        "\"buffers\":[{\"byteLength\":36}],"
        "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36}],"
        "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"}],"
        "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0}}]}],"
        "\"nodes\":[{\"mesh\":0}],\"scenes\":[{\"nodes\":[0]}],\"scene\":0}";
    while ((js.size() & 3u) != 0u) js.push_back(' ');

    std::vector<uint8_t> bin;
    const float tri[9] = { 0.0f, 0.0f, 0.0f,  2.0f, 0.0f, 0.0f,  0.0f, 2.0f, 0.0f };
    for (float f : tri) AppendF32LE(bin, f);

    const uint32_t totalLen = static_cast<uint32_t>(12u + 8u + js.size() + 8u + bin.size());
    std::vector<uint8_t> glb;
    AppendU32LE(glb, 0x46546C67u); // "glTF"
    AppendU32LE(glb, 2u);
    AppendU32LE(glb, totalLen);
    AppendU32LE(glb, static_cast<uint32_t>(js.size()));
    AppendU32LE(glb, 0x4E4F534Au); // "JSON"
    AppendStr(glb, js);
    AppendU32LE(glb, static_cast<uint32_t>(bin.size()));
    AppendU32LE(glb, 0x004E4942u); // "BIN\0"
    glb.insert(glb.end(), bin.begin(), bin.end());
    return glb;
}

} // namespace

void RunFormatTests3DTilesCfd(TestCounter& tc) {
    using namespace TestBytes;
    const std::wstring workDir = ScratchTestDir() + L"\\fmt3d_tiles_cfd";
    CreateDirectoryW(workDir.c_str(), nullptr);
    std::vector<std::wstring> createdFiles;

    auto writeText = [&](const wchar_t* name, std::string_view sv) -> std::wstring {
        std::wstring p = workDir + L"\\" + name;
        PathUtils::WriteFileBytes(p, sv.data(), sv.size());
        createdFiles.push_back(p);
        return p;
    };
    auto writeBytes = [&](const wchar_t* name, const std::vector<uint8_t>& b) -> std::wstring {
        std::wstring p = workDir + L"\\" + name;
        PathUtils::WriteFileBytes(p, b.data(), b.size());
        createdFiles.push_back(p);
        return p;
    };
    auto assertRej = [&](const wchar_t* testName, const std::wstring& path) {
        LoadedMesh3D bad;
        const bool ok = Model3DViewer::InspectMeshFile(path, bad);
        tc.Record(!ok && !bad.loadedOk && bad.tris.empty(), testName);
    };

    const uint64_t guardBefore = ReaderGuard::StoppedCount();

    // 11. RenderWare 2.x ASCII Script (.rwx)
    {
        const char* rwx =
            "ModelBegin\n"
            "  ClumpBegin\n"
            "    Translate 1.0 2.0 3.0\n"
            "    Vertex 0 0 0\n"
            "    Vertex 4 0 0\n"
            "    Vertex 4 4 0\n"
            "    Vertex 0 4 0\n"
            "    Quad 1 2 3 4\n"
            "  ClumpEnd\n"
            "ModelEnd\n";
        LoadedMesh3D m;
        tc.Record(Model3DViewer::Is3DModelExtension(L".rwx") &&
                  Model3DViewer::InspectMeshFile(writeText(L"crate.rwx", rwx), m) &&
                  m.loadedOk && m.tris.size() == 2u,
                  L"Stage15.3D.RenderWareRwx_ValidClumpQuad");
        assertRej(L"Stage15.3D.RenderWareRwx_RejectPlainProse", writeText(L"bad.rwx", "not a renderware script\n"));
    }

    // 12. SideFX Houdini Classic PGEOMETRY (.geo)
    {
        const char* geo =
            "PGEOMETRY V5\n"
            "NPoints 4 NPrims 1\n"
            "NPointGroups 0 NPrimGroups 0\n"
            "NPointAttrib 0 NVertexAttrib 0 NPrimAttrib 0 NAttrib 0\n"
            "0 0 0 1\n"
            "5 0 0 1\n"
            "5 5 0 1\n"
            "0 5 0 1\n"
            "Run 1 Poly\n"
            " 4 < 0 1 2 3\n"
            "beginExtra\n"
            "endExtra\n";
        LoadedMesh3D m;
        tc.Record(Model3DViewer::Is3DModelExtension(L".geo") &&
                  Model3DViewer::InspectMeshFile(writeText(L"quad.geo", geo), m) &&
                  m.loadedOk && m.tris.size() == 2u,
                  L"Stage15.3D.HoudiniGeo_ValidPgeometryRunPoly");
        assertRej(L"Stage15.3D.HoudiniGeo_RejectWrongMagic", writeText(L"bad.geo", "GEO_JSON {}\n"));
    }

    // 13. Shewchuk TetGen 3D PLC (.poly)
    {
        const char* poly =
            "# Tetrahedron PLC\n"
            "4 3 0 0\n"
            "1 0.0 0.0 0.0\n"
            "2 3.0 0.0 0.0\n"
            "3 0.0 3.0 0.0\n"
            "4 0.0 0.0 3.0\n"
            "4 0\n"
            "1 0\n3 1 2 3\n"
            "1 0\n3 1 2 4\n"
            "1 0\n3 2 3 4\n"
            "1 0\n3 3 1 4\n"
            "0\n0\n";
        LoadedMesh3D m;
        tc.Record(Model3DViewer::Is3DModelExtension(L".poly") &&
                  Model3DViewer::InspectMeshFile(writeText(L"tet.poly", poly), m) &&
                  m.loadedOk && m.tris.size() == 4u,
                  L"Stage15.3D.TetGenPoly_ValidPlcBoundary");
        assertRej(L"Stage15.3D.TetGenPoly_Reject2D", writeText(L"bad2d.poly", "3 2 0 0\n1 0 0\n2 1 0\n3 0 1\n0\n"));
    }

    // 14. Stanford SU2 CFD Mesh (.su2)
    {
        const char* su2 =
            "% SU2 single tetrahedron\n"
            "NDIME= 3\n"
            "NELEM= 1\n"
            "10 0 1 2 3 0\n"
            "NPOIN= 4\n"
            "0.0 0.0 0.0 0\n"
            "2.0 0.0 0.0 1\n"
            "0.0 2.0 0.0 2\n"
            "0.0 0.0 2.0 3\n";
        LoadedMesh3D m;
        tc.Record(Model3DViewer::Is3DModelExtension(L".su2") &&
                  Model3DViewer::InspectMeshFile(writeText(L"wing.su2", su2), m) &&
                  m.loadedOk && m.tris.size() == 4u,
                  L"Stage15.3D.Su2Cfd_Valid3dTetMesh");
        assertRej(L"Stage15.3D.Su2Cfd_RejectOutOfBoundsIndex",
                  writeText(L"bad.su2", "NDIME= 3\nNELEM= 1\n10 0 1 2 99\nNPOIN= 4\n0 0 0\n1 0 0\n0 1 0\n0 0 1\n"));
    }

    // 15. NASA / MSU AFLR3 Unstructured Grid (.ugrid)
    {
        const char* ugrid =
            "4 1 0 1 0 0 0\n"
            "0.0 0.0 0.0\n"
            "2.0 0.0 0.0\n"
            "0.0 2.0 0.0\n"
            "0.0 0.0 2.0\n"
            "1 2 3\n"
            "1\n"
            "1 2 3 4\n";
        LoadedMesh3D m;
        tc.Record(Model3DViewer::Is3DModelExtension(L".ugrid") &&
                  Model3DViewer::InspectMeshFile(writeText(L"aflr.ugrid", ugrid), m) &&
                  m.loadedOk && m.tris.size() >= 4u,
                  L"Stage15.3D.AflrUgrid_ValidTetAndBoundary");
        assertRej(L"Stage15.3D.AflrUgrid_RejectZeroNodeId",
                  writeText(L"bad.ugrid", "3 1 0 0 0 0 0\n0 0 0\n1 0 0\n0 1 0\n0 1 2\n1\n"));
    }

    // 16. Cesium 3D Tiles Batched 3D Model (.b3dm)
    {
        const auto glb = BuildMinimalSingleTriGlb();
        std::string ftJson = "{\"BATCH_LENGTH\":4}";
        while ((ftJson.size() & 7u) != 4u) ftJson.push_back(' '); // 28 + ftJsonLen aligned to 8 bytes!
        const uint32_t totalLen = static_cast<uint32_t>(28u + ftJson.size() + glb.size());

        std::vector<uint8_t> b3dm;
        AppendStr(b3dm, "b3dm");
        AppendU32LE(b3dm, 1u);
        AppendU32LE(b3dm, totalLen);
        AppendU32LE(b3dm, static_cast<uint32_t>(ftJson.size()));
        AppendU32LE(b3dm, 0u);
        AppendU32LE(b3dm, 0u);
        AppendU32LE(b3dm, 0u);
        AppendStr(b3dm, ftJson);
        b3dm.insert(b3dm.end(), glb.begin(), glb.end());

        LoadedMesh3D m;
        tc.Record(Model3DViewer::Is3DModelExtension(L".b3dm") &&
                  Model3DViewer::InspectMeshFile(writeBytes(L"tile.b3dm", b3dm), m) &&
                  m.loadedOk && m.tris.size() == 1u && m.formatName.find(L"4 features") != std::wstring::npos,
                  L"Stage15.3D.CesiumB3dm_ValidEmbeddedGlb");

        auto bad = b3dm;
        PutU32LE(bad.data() + 12, 0xFFFFFF00u); // overflow ftJsonLen
        assertRej(L"Stage15.3D.CesiumB3dm_RejectOverflowFeatureTable", writeBytes(L"bad.b3dm", bad));
    }

    // 17. Cesium 3D Tiles Instanced 3D Model (.i3dm)
    {
        const auto glb = BuildMinimalSingleTriGlb();
        std::string ftJson = "{\"INSTANCES_LENGTH\":2,\"POSITION\":{\"byteOffset\":0}}";
        while ((ftJson.size() & 7u) != 0u) ftJson.push_back(' ');
        std::vector<uint8_t> ftBin;
        const float pos6[6] = { 0.0f, 0.0f, 0.0f,  10.0f, 0.0f, 0.0f };
        for (float f : pos6) AppendF32LE(ftBin, f);

        const uint32_t totalLen = static_cast<uint32_t>(32u + ftJson.size() + ftBin.size() + glb.size());
        std::vector<uint8_t> i3dm;
        AppendStr(i3dm, "i3dm");
        AppendU32LE(i3dm, 1u);
        AppendU32LE(i3dm, totalLen);
        AppendU32LE(i3dm, static_cast<uint32_t>(ftJson.size()));
        AppendU32LE(i3dm, static_cast<uint32_t>(ftBin.size()));
        AppendU32LE(i3dm, 0u);
        AppendU32LE(i3dm, 0u);
        AppendU32LE(i3dm, 1u); // gltfFormat = 1 (embedded GLB)
        AppendStr(i3dm, ftJson);
        i3dm.insert(i3dm.end(), ftBin.begin(), ftBin.end());
        i3dm.insert(i3dm.end(), glb.begin(), glb.end());

        LoadedMesh3D m;
        tc.Record(Model3DViewer::Is3DModelExtension(L".i3dm") &&
                  Model3DViewer::InspectMeshFile(writeBytes(L"trees.i3dm", i3dm), m) &&
                  m.loadedOk && m.tris.size() == 2u,
                  L"Stage15.3D.CesiumI3dm_ValidTwoInstances");

        auto bad = i3dm;
        PutU32LE(bad.data() + 16, 4u); // ftBinLen too small for 2 * 12B positions!
        assertRej(L"Stage15.3D.CesiumI3dm_RejectTruncatedPositionBin", writeBytes(L"bad.i3dm", bad));
    }

    // 18. Cesium 3D Tiles Point Cloud (.pnts)
    {
        std::string ftJson = "{\"POINTS_LENGTH\":3,\"POSITION\":{\"byteOffset\":0}}";
        while ((ftJson.size() & 7u) != 4u) ftJson.push_back(' ');
        std::vector<uint8_t> ftBin;
        const float pts[9] = { 0.0f,0.0f,0.0f,  5.0f,0.0f,0.0f,  0.0f,5.0f,2.0f };
        for (float f : pts) AppendF32LE(ftBin, f);
        const uint32_t totalLen = static_cast<uint32_t>(28u + ftJson.size() + ftBin.size());

        std::vector<uint8_t> pnts;
        AppendStr(pnts, "pnts");
        AppendU32LE(pnts, 1u);
        AppendU32LE(pnts, totalLen);
        AppendU32LE(pnts, static_cast<uint32_t>(ftJson.size()));
        AppendU32LE(pnts, static_cast<uint32_t>(ftBin.size()));
        AppendU32LE(pnts, 0u);
        AppendU32LE(pnts, 0u);
        AppendStr(pnts, ftJson);
        pnts.insert(pnts.end(), ftBin.begin(), ftBin.end());

        LoadedMesh3D m;
        tc.Record(Model3DViewer::Is3DModelExtension(L".pnts") &&
                  Model3DViewer::InspectMeshFile(writeBytes(L"lidar.pnts", pnts), m) &&
                  m.loadedOk && m.tris.size() == 24u, // 3 octahedra * 8 tris
                  L"Stage15.3D.CesiumPnts_ValidFloatPointCloud");

        auto bad = pnts;
        PutU32LE(bad.data() + 28u + static_cast<uint32_t>(ftJson.size()), 0x7FC00000u); // NaN point coord
        assertRej(L"Stage15.3D.CesiumPnts_RejectNanCoordinate", writeBytes(L"bad.pnts", bad));
    }

    // 19. MagicaVoxel Extended Raw Volume (.xraw)
    {
        std::vector<uint8_t> xraw;
        AppendStr(xraw, "XRAW");
        xraw.insert(xraw.end(), { 0u, 4u, 8u, 8u }); // u8, 4ch, 8bpc, 8-bit palette index
        AppendU32LE(xraw, 2u); // sx = 2
        AppendU32LE(xraw, 2u); // sy = 2
        AppendU32LE(xraw, 1u); // sz = 1
        AppendU32LE(xraw, 2u); // 2 palette entries (8 bytes)
        xraw.insert(xraw.end(), { 1u, 0u, 0u, 1u }); // 2 solid voxels out of 4
        xraw.insert(xraw.end(), 8u, 255u);           // 2 * 4B palette

        LoadedMesh3D m;
        tc.Record(Model3DViewer::Is3DModelExtension(L".xraw") &&
                  Model3DViewer::InspectMeshFile(writeBytes(L"vox.xraw", xraw), m) &&
                  m.loadedOk && m.tris.size() == 24u, // 2 non-adjacent cubes * 12 tris
                  L"Stage15.3D.MagicaVoxelXraw_ValidPalettedVolume");

        auto bad = xraw;
        bad.assign(xraw.begin(), xraw.begin() + 24);
        bad.insert(bad.end(), 4u, 0u); // all-empty volume + missing palette!
        assertRej(L"Stage15.3D.MagicaVoxelXraw_RejectEmptyTruncated", writeBytes(L"bad.xraw", bad));
    }

    // 20. INRIA Gamma3 / libMeshb Binary (.meshb)
    {
        std::vector<uint8_t> mb;
        AppendU32LE(mb, 1u);  // magic = 1 (LE)
        AppendU32LE(mb, 1u);  // version = 1 (float32 coords, 32-bit positions & counts)
        // GmfDimension (kw=3): [3][nextPos=20][dim=3]
        AppendU32LE(mb, 3u);
        AppendU32LE(mb, 20u);
        AppendU32LE(mb, 3u);
        // GmfVertices (kw=4) @ +20: [4][nextPos=80][count=3] + 3 * (3*f32 + 1*u32 ref = 16B) = 48B -> ends @ 80!
        AppendU32LE(mb, 4u);
        AppendU32LE(mb, 80u);
        AppendU32LE(mb, 3u);
        const float v[9] = { 0,0,0,  3,0,0,  0,3,0 };
        for (int i = 0; i < 3; ++i) {
            AppendF32LE(mb, v[i * 3 + 0]);
            AppendF32LE(mb, v[i * 3 + 1]);
            AppendF32LE(mb, v[i * 3 + 2]);
            AppendU32LE(mb, 1u); // domain ref
        }
        // GmfTriangles (kw=6) @ +80: [6][nextPos=108][count=1] + (1, 2, 3, ref=1 = 16B) -> ends @ 108!
        AppendU32LE(mb, 6u);
        AppendU32LE(mb, 108u);
        AppendU32LE(mb, 1u);
        AppendU32LE(mb, 1u); AppendU32LE(mb, 2u); AppendU32LE(mb, 3u); AppendU32LE(mb, 1u);
        // GmfEnd (kw=54) @ +108
        AppendU32LE(mb, 54u);

        LoadedMesh3D m;
        tc.Record(Model3DViewer::Is3DModelExtension(L".meshb") &&
                  Model3DViewer::InspectMeshFile(writeBytes(L"tri.meshb", mb), m) &&
                  m.loadedOk && m.tris.size() == 1u,
                  L"Stage15.3D.GammaInriaMeshb_ValidV1BinaryMesh");

        auto bad = mb;
        PutU32LE(bad.data() + 92, 99u); // out-of-range 1-based vertex index!
        assertRej(L"Stage15.3D.GammaInriaMeshb_RejectOutOfBoundsVertexRef", writeBytes(L"bad.meshb", bad));
    }

    for (const auto& f : createdFiles) DeleteFileW(f.c_str());
    RemoveDirectoryW(workDir.c_str());

    tc.Record(ReaderGuard::StoppedCount() == guardBefore, L"Stage15.3D.TilesCfd_ZeroReaderFaults");
}

} // namespace Explorer2::SelfTestSuite
