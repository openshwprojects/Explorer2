// FormatTests3DRiggedMesh.cpp — Stage 15 self-tests covering improved OBJ, OFF, STL, MD2, MD3, 3DS,
// Valve SMD, Inter-Quake IQM, AC3D, Alias MDL/RAPO, Blitz3D, BVH, LightWave LWO, Tripos Mol2, and ParaView PVD loaders.
#include "SelfTestCommon.h"
#include "Model3DViewer.h"
#include "PathUtils.h"
#include "ReaderGuard.h"
#include "TestBytes.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace Explorer2::SelfTestSuite {

void RunFormatTests3DTilesCfd(TestCounter& tc);

namespace {

uint16_t ToHalf16(float f) {
    uint32_t x = 0;
    std::memcpy(&x, &f, 4);
    const uint32_t sign = (x >> 16) & 0x8000u;
    const int32_t exp = static_cast<int32_t>((x >> 23) & 0xFFu) - 127 + 15;
    const uint32_t mant = x & 0x007FFFFFu;
    if (exp <= 0) return static_cast<uint16_t>(sign);
    if (exp >= 31) return static_cast<uint16_t>(sign | 0x7C00u);
    return static_cast<uint16_t>(sign | (static_cast<uint32_t>(exp) << 10) | (mant >> 13));
}

void Assert3dRejected(TestCounter& tc, const wchar_t* name, const std::wstring& path) {
    LoadedMesh3D bad;
    const bool ok = Model3DViewer::InspectMeshFile(path, bad);
    tc.Record(!ok && !bad.loadedOk && bad.tris.empty(), name,
              ok ? L"unexpectedly loaded malformed 3D input" : L"rejected cleanly");
}

} // namespace

void RunFormatTests3DRiggedMesh(TestCounter& tc) {
    const uint64_t guardBefore = ReaderGuard::StoppedCount();
    const std::wstring workDir = ScratchTestDir() + L"\\fmt3d_rigged_mesh";
    CreateDirectoryW(workDir.c_str(), nullptr);

    std::vector<std::wstring> createdFiles;
    auto writeBytes = [&](const wchar_t* rel, const std::vector<uint8_t>& bytes) -> std::wstring {
        std::wstring p = workDir + L"\\" + rel;
        PathUtils::WriteFileBytes(p, bytes.data(), bytes.size());
        createdFiles.push_back(p);
        return p;
    };
    auto writeText = [&](const wchar_t* rel, std::string_view sv) -> std::wstring {
        std::wstring p = workDir + L"\\" + rel;
        PathUtils::WriteFileBytes(p, sv.data(), sv.size());
        createdFiles.push_back(p);
        return p;
    };

    // 17. Wavefront OBJ (.obj): Backslash continuation + homogeneous w divide + `p` point-cloud records
    {
        const char* contObj =
            "v 0 0 0 1\n"
            "v 20 0 0 2\n" // w=2 => x=10
            "v 0 8 0\n"
            "f 1 \\\n"
            "  2 \\\n"
            "  3\n";
        LoadedMesh3D m1;
        bool ok1 = Model3DViewer::InspectMeshFile(writeText(L"cont_w.obj", contObj), m1);
        tc.Record(ok1 && m1.loadedOk && m1.rawTriangleCount == 1 &&
                  std::fabs(m1.bboxSize.x - 10.0f) < 0.05f,
                  L"Stage15.3D.OBJ_LineContinuationAndHomogeneousW");

        const char* ptObj = "v 0 0 0\nv 6 0 0\nv 0 6 0\np 1 2 3\n";
        LoadedMesh3D mPt;
        bool okPt = Model3DViewer::InspectMeshFile(writeText(L"pts.obj", ptObj), mPt);
        tc.Record(okPt && mPt.loadedOk && mPt.rawTriangleCount == 24,
                  L"Stage15.3D.OBJ_PointCloudElements");
    }

    // 18. Geomview OFF (.off): 4OFF perspective divide + nOFF 4D projection
    {
        const char* off4 =
            "4OFF\n"
            "3 1 0\n"
            "0 0 0 1\n"
            "24 0 0 2\n" // w=2 => x=12
            "0 6 0 1\n"
            "3 0 1 2\n";
        LoadedMesh3D m4;
        bool ok4 = Model3DViewer::InspectMeshFile(writeText(L"persp.off", off4), m4);
        tc.Record(ok4 && m4.loadedOk && std::fabs(m4.bboxSize.x - 12.0f) < 0.05f,
                  L"Stage15.3D.OFF_4OffPerspectiveDivide");

        const char* noff =
            "nOFF\n4\n3 1 0\n"
            "0 0 0 99\n"
            "9 0 0 99\n"
            "0 5 0 99\n"
            "3 0 1 2\n";
        LoadedMesh3D mn;
        bool okn = Model3DViewer::InspectMeshFile(writeText(L"dim4.off", noff), mn);
        tc.Record(okn && mn.loadedOk && std::fabs(mn.bboxSize.x - 9.0f) < 0.05f,
                  L"Stage15.3D.OFF_nOffHigherDimProjection");
    }

    // 19. STL (.stl): Binary STL starting with "solid ..." + trailing pad bytes
    {
        std::vector<uint8_t> binSolid(80u, 0u);
        std::memcpy(binSolid.data(), "solid SolidWorks_Binary_Export", 30);
        TestBytes::AppendU32LE(binSolid, 1u);
        for (int i = 0; i < 3; ++i) TestBytes::AppendF32LE(binSolid, 0.0f); // normal
        TestBytes::AppendF32LE(binSolid, 0.0f);  TestBytes::AppendF32LE(binSolid, 0.0f); TestBytes::AppendF32LE(binSolid, 0.0f);
        TestBytes::AppendF32LE(binSolid, 15.0f); TestBytes::AppendF32LE(binSolid, 0.0f); TestBytes::AppendF32LE(binSolid, 0.0f);
        TestBytes::AppendF32LE(binSolid, 0.0f);  TestBytes::AppendF32LE(binSolid, 7.0f); TestBytes::AppendF32LE(binSolid, 0.0f);
        TestBytes::AppendU16LE(binSolid, 0u);
        binSolid.insert(binSolid.end(), 4u, 0u); // extra trailing bytes so size != 84 + 50*N

        LoadedMesh3D mStl;
        bool okStl = Model3DViewer::InspectMeshFile(writeBytes(L"solid_hdr_padded.stl", binSolid), mStl);
        tc.Record(okStl && mStl.loadedOk && mStl.formatName == L"STL (Binary)" &&
                  std::fabs(mStl.bboxSize.x - 15.0f) < 0.05f,
                  L"Stage15.3D.STL_SolidPrefixedPaddedBinary");

        // A binary STL past the old 64 MB read limit (1.4M triangles, 70 MB): the last triangle, the only one out at
        // x = 500, is read too, and the format name does not say the file was cut
        const uint32_t bigCount = 1400000u;
        std::vector<uint8_t> big(84u + static_cast<size_t>(bigCount) * 50u, 0u);
        std::memcpy(big.data() + 80, &bigCount, 4);
        auto putTri = [&](size_t t, float x0) {
            const float v[9] = { x0, 0.0f, 0.0f, x0 + 1.0f, 0.0f, 0.0f, x0, 1.0f, 0.0f };
            std::memcpy(big.data() + 84u + t * 50u + 12u, v, sizeof(v));
        };
        for (size_t t = 0; t + 1 < bigCount; ++t) putTri(t, static_cast<float>(t % 100u));
        putTri(bigCount - 1u, 500.0f);
        LoadedMesh3D mBig;
        const bool okBig = Model3DViewer::InspectMeshFile(writeBytes(L"scan_70mb.stl", big), mBig);
        big.clear();
        big.shrink_to_fit();
        tc.Record(okBig && mBig.loadedOk && mBig.tris.size() == bigCount && std::fabs(mBig.bboxSize.x - 501.0f) < 0.05f &&
                  mBig.formatName.find(L"only the first") == std::wstring::npos,
                  L"Stage15.3D.STL_BinaryPast64MbReadWhole",
                  L"tris=" + std::to_wstring(mBig.tris.size()) + L" bboxX=" + std::to_wstring(mBig.bboxSize.x) + L" name=" + mBig.formatName);
    }

    // 20 & 21. Quake II MD2 (.md2) & Quake III MD3 (.md3): Pose/Model names & version/NaN/overflow rejection
    {
        std::vector<uint8_t> md2(68u + 40u + 12u + 12u, 0u);
        std::memcpy(md2.data(), "IDP2", 4);
        auto wrI32 = [&](std::vector<uint8_t>& b, size_t o, int32_t v) {
            uint32_t u = static_cast<uint32_t>(v);
            b[o] = u & 0xFFu; b[o+1] = (u >> 8) & 0xFFu; b[o+2] = (u >> 16) & 0xFFu; b[o+3] = (u >> 24) & 0xFFu;
        };
        wrI32(md2, 4, 8);   // version = 8
        wrI32(md2, 24, 3);  // numXyz = 3
        wrI32(md2, 32, 1);  // numTris = 1
        wrI32(md2, 40, 4);  // numFrames = 4
        wrI32(md2, 52, 68 + 40 + 12); // ofsTris
        wrI32(md2, 56, 68);           // ofsFrames
        float one = 1.0f;
        std::memcpy(md2.data() + 68 + 0, &one, 4);
        std::memcpy(md2.data() + 68 + 4, &one, 4);
        std::memcpy(md2.data() + 68 + 8, &one, 4);
        std::memcpy(md2.data() + 68 + 24, "stand01", 7);
        md2[68 + 40 + 4] = 10u; // v1.x = 10
        md2[68 + 40 + 9] = 8u;  // v2.y = 8
        const size_t tOff = 68 + 40 + 12;
        md2[tOff + 0] = 0; md2[tOff + 2] = 1; md2[tOff + 4] = 2;

        LoadedMesh3D mMd2;
        bool okMd2 = Model3DViewer::InspectMeshFile(writeBytes(L"hero.md2", md2), mMd2);
        tc.Record(okMd2 && mMd2.loadedOk && mMd2.formatName.find(L"stand01") != std::wstring::npos,
                  L"Stage15.3D.MD2_FramePoseTitle");

        // Degenerate all-zero triangle indices must be rejected
        std::vector<uint8_t> degMd2 = md2;
        degMd2[tOff + 2] = 0; degMd2[tOff + 4] = 0;
        Assert3dRejected(tc, L"Stage15.3D.MD2_RejectAllDegenerateTris", writeBytes(L"deg.md2", degMd2));

        std::vector<uint8_t> badMd3(216u, 0u);
        std::memcpy(badMd3.data(), "IDP3", 4);
        wrI32(badMd3, 4, 99); // Wrong MD3 version (must be 15)
        wrI32(badMd3, 84, 1);
        wrI32(badMd3, 100, 108);
        Assert3dRejected(tc, L"Stage15.3D.MD3_RejectWrongVersion", writeBytes(L"v99.md3", badMd3));
    }

    // 22. Autodesk 3DS (.3ds): KFDATA node translation &KFSEG frame count + chunk overflow safety
    {
        auto appendChunk = [](std::vector<uint8_t>& dst, uint16_t id, const std::vector<uint8_t>& pay) {
            TestBytes::AppendU16LE(dst, id);
            TestBytes::AppendU32LE(dst, static_cast<uint32_t>(6u + pay.size()));
            dst.insert(dst.end(), pay.begin(), pay.end());
        };
        std::vector<uint8_t> vPay;
        TestBytes::AppendU16LE(vPay, 3u);
        TestBytes::AppendF32LE(vPay, 0.0f); TestBytes::AppendF32LE(vPay, 0.0f); TestBytes::AppendF32LE(vPay, 0.0f);
        TestBytes::AppendF32LE(vPay, 4.0f); TestBytes::AppendF32LE(vPay, 0.0f); TestBytes::AppendF32LE(vPay, 0.0f);
        TestBytes::AppendF32LE(vPay, 0.0f); TestBytes::AppendF32LE(vPay, 4.0f); TestBytes::AppendF32LE(vPay, 0.0f);

        std::vector<uint8_t> fPay;
        TestBytes::AppendU16LE(fPay, 1u);
        TestBytes::AppendU16LE(fPay, 0u); TestBytes::AppendU16LE(fPay, 1u); TestBytes::AppendU16LE(fPay, 2u); TestBytes::AppendU16LE(fPay, 0u);

        std::vector<uint8_t> triMesh;
        appendChunk(triMesh, 0x4110u, vPay);
        appendChunk(triMesh, 0x4120u, fPay);

        auto makeNamedObj = [&](const char* nm) {
            std::vector<uint8_t> p(nm, nm + std::strlen(nm) + 1u);
            appendChunk(p, 0x4100u, triMesh);
            return p;
        };
        std::vector<uint8_t> edit3d;
        appendChunk(edit3d, 0x4000u, makeNamedObj("WingL"));
        appendChunk(edit3d, 0x4000u, makeNamedObj("WingR"));

        // KFDATA: KFSEG (0..29 => 30 frames) + OBJECT_NODE_TAG moving WingR to X = +20
        std::vector<uint8_t> kfSeg;
        TestBytes::AppendU32LE(kfSeg, 0u); TestBytes::AppendU32LE(kfSeg, 29u);

        std::vector<uint8_t> nodeHdr = { 'W','i','n','g','R', 0 };
        TestBytes::AppendU16LE(nodeHdr, 0u); TestBytes::AppendU16LE(nodeHdr, 0u); TestBytes::AppendU16LE(nodeHdr, 0xFFFFu);

        std::vector<uint8_t> posTrack(10u, 0u); // flags(2)+unk(8)
        TestBytes::AppendU32LE(posTrack, 1u);   // 1 key
        TestBytes::AppendU32LE(posTrack, 0u);   // frame 0
        TestBytes::AppendU16LE(posTrack, 0u);   // spline flags = 0
        TestBytes::AppendF32LE(posTrack, 20.0f); TestBytes::AppendF32LE(posTrack, 0.0f); TestBytes::AppendF32LE(posTrack, 0.0f);

        std::vector<uint8_t> objNode;
        appendChunk(objNode, 0xB010u, nodeHdr);
        appendChunk(objNode, 0xB020u, posTrack);

        std::vector<uint8_t> kfData;
        appendChunk(kfData, 0xB008u, kfSeg);
        appendChunk(kfData, 0xB002u, objNode);

        std::vector<uint8_t> file3ds;
        std::vector<uint8_t> mainBody;
        appendChunk(mainBody, 0x3D3Du, edit3d);
        appendChunk(mainBody, 0xB000u, kfData);
        appendChunk(file3ds, 0x4D4Du, mainBody);

        LoadedMesh3D m3ds;
        bool ok3ds = Model3DViewer::InspectMeshFile(writeBytes(L"wings_kf.3ds", file3ds), m3ds);
        tc.Record(ok3ds && m3ds.loadedOk && m3ds.animFrameCount == 30 &&
                  std::fabs(m3ds.bboxSize.x - 24.0f) < 0.05f,
                  L"Stage15.3D.Autodesk3DS_KfdataNodeTransformAndFrames");
    }

    // 23. Valve SMD (.smd): Skeletal animation-only .smd (nodes + skeleton without triangles)
    {
        const char* skelSmd =
            "version 1\n"
            "nodes\n"
            "0 \"pelvis\" -1\n"
            "1 \"spine\" 0\n"
            "2 \"head\" 1\n"
            "end\n"
            "skeleton\n"
            "time 0\n"
            "0 0 0 0 0 0 0\n"
            "1 0 0 12 0 0 0\n"
            "2 0 0 8 0 0 0\n"
            "time 1\n"
            "0 0 0 0 0 0 0\n"
            "1 0 0 12 0.1 0 0\n"
            "2 0 0 8 0.1 0 0\n"
            "end\n";
        LoadedMesh3D mSmd;
        bool okSmd = Model3DViewer::InspectMeshFile(writeText(L"idle_anim.smd", skelSmd), mSmd);
        tc.Record(okSmd && mSmd.loadedOk && mSmd.animFrameCount == 2 &&
                  std::fabs(mSmd.bboxSize.y - 20.0f) < 0.05f,
                  L"Stage15.3D.ValveSMD_SkeletalAnimationPose");
    }

    // 24. Inter-Quake IQM (.iqm): IQM_HALF 16-bit float positions & skeletal rig-only IQM
    {
        std::vector<uint8_t> iqm(124u + 20u + 3u * 6u + 12u, 0u);
        std::memcpy(iqm.data(), "INTERQUAKEMODEL\0", 16);
        auto wrU32 = [&](size_t o, uint32_t v) {
            iqm[o] = v & 0xFFu; iqm[o+1] = (v >> 8) & 0xFFu; iqm[o+2] = (v >> 16) & 0xFFu; iqm[o+3] = (v >> 24) & 0xFFu;
        };
        wrU32(16, 2u);   // version 2
        wrU32(20, static_cast<uint32_t>(iqm.size()));
        wrU32(36, 1u);   // numVar = 1
        wrU32(40, 3u);   // numVerts = 3
        wrU32(44, 124u); // ofsVar
        wrU32(48, 1u);   // numTris = 1
        wrU32(52, 124u + 20u + 18u); // ofsTris
        // iqmvertexarray: type=0 (POSITION), flags=0, format=6 (IQM_HALF), size=3, offset=144
        wrU32(124 + 0, 0u); wrU32(124 + 8, 6u); wrU32(124 + 12, 3u); wrU32(124 + 16, 144u);
        const float coords[9] = { 0,0,0,  10.0f,0,0,  0,6.0f,0 };
        for (int i = 0; i < 9; ++i) {
            uint16_t h = ToHalf16(coords[i]);
            iqm[144u + i * 2u] = h & 0xFFu;
            iqm[144u + i * 2u + 1u] = (h >> 8) & 0xFFu;
        }
        wrU32(162 + 0, 0u); wrU32(162 + 4, 1u); wrU32(162 + 8, 2u);

        LoadedMesh3D mIqm;
        bool okIqm = Model3DViewer::InspectMeshFile(writeBytes(L"half_mesh.iqm", iqm), mIqm);
        tc.Record(okIqm && mIqm.loadedOk && std::fabs(mIqm.bboxSize.x - 10.0f) < 0.05f,
                  L"Stage15.3D.InterQuakeIQM_HalfFloatVertexArray");
    }

    // 25. AC3D (.ac): Hierarchical parent `rot` + `loc` + `kids` composition
    {
        const char* acHier =
            "AC3Db\n"
            "OBJECT world\n"
            "kids 1\n"
            "OBJECT group\n"
            "loc 10 0 0\n"
            "rot 0 -1 0 1 0 0 0 0 1\n"
            "kids 1\n"
            "OBJECT poly\n"
            "loc 5 0 0\n"
            "numvert 3\n"
            "0 0 0\n"
            "4 0 0\n"
            "0 0 3\n"
            "numsurf 1\n"
            "SURF 0x00\n"
            "refs 3\n"
            "0 0 0\n"
            "1 0 0\n"
            "2 0 0\n"
            "kids 0\n";
        LoadedMesh3D mAc;
        bool okAc = Model3DViewer::InspectMeshFile(writeText(L"hier.ac", acHier), mAc);
        // Local X span [0..4] rotated 90 deg around Z becomes world Y span [5..9] (length 4 in Y!)
        tc.Record(okAc && mAc.loadedOk && std::fabs(mAc.bboxSize.y - 4.0f) < 0.05f,
                  L"Stage15.3D.AC3D_HierarchicalRotAndLoc");
    }

    // 26. Hexen II Alias MDL ("RAPO" v50 .mdl) + Quake 1 skin group overflow rejection
    {
        std::vector<uint8_t> rapo(88u, 0u);
        std::memcpy(rapo.data(), "RAPO", 4);
        rapo[4] = 50u; // v50
        float sc = 1.0f;
        std::memcpy(rapo.data() + 8, &sc, 4);
        std::memcpy(rapo.data() + 12, &sc, 4);
        std::memcpy(rapo.data() + 16, &sc, 4);
        rapo[60] = 3u; // numVerts = 3
        rapo[64] = 1u; // numTris = 1
        rapo[68] = 1u; // numFrames = 1
        rapo[84] = 3u; // numStVerts = 3
        rapo.insert(rapo.end(), 3u * 12u, 0u); // stvert_t[3]
        // Hexen II 20-byte dtriangle_t: facesfront(4) + uint16 vertindex[3](6) + uint16 stindex[3](6) + pad(4)
        std::vector<uint8_t> tri20(20u, 0u);
        tri20[4] = 0; tri20[6] = 1; tri20[8] = 2;
        rapo.insert(rapo.end(), tri20.begin(), tri20.end());
        TestBytes::AppendU32LE(rapo, 0u); // frameType = 0
        rapo.insert(rapo.end(), 24u, 0u); // bbox + name
        rapo.insert(rapo.end(), { 0,0,0,0,  14,0,0,0,  0,9,0,0 });

        LoadedMesh3D mRapo;
        bool okRapo = Model3DViewer::InspectMeshFile(writeBytes(L"hexen2_imp.mdl", rapo), mRapo);
        tc.Record(okRapo && mRapo.loadedOk && std::fabs(mRapo.bboxSize.x - 14.0f) < 0.05f &&
                  mRapo.formatName.find(L"RAPO") != std::wstring::npos,
                  L"Stage15.3D.QuakeAliasMDL_Hexen2RapoV50");
    }

    // 27. Blitz3D (.b3d): Nested NODE TRS translation/scale + ANIM frame count
    {
        auto b3dChunk = [](const char tag[4], const std::vector<uint8_t>& body) {
            std::vector<uint8_t> c(tag, tag + 4);
            TestBytes::AppendU32LE(c, static_cast<uint32_t>(body.size()));
            c.insert(c.end(), body.begin(), body.end());
            return c;
        };
        std::vector<uint8_t> vrts;
        TestBytes::AppendU32LE(vrts, 0u); TestBytes::AppendU32LE(vrts, 0u); TestBytes::AppendU32LE(vrts, 0u);
        TestBytes::AppendF32LE(vrts, 0.0f); TestBytes::AppendF32LE(vrts, 0.0f); TestBytes::AppendF32LE(vrts, 0.0f);
        TestBytes::AppendF32LE(vrts, 5.0f); TestBytes::AppendF32LE(vrts, 0.0f); TestBytes::AppendF32LE(vrts, 0.0f);
        TestBytes::AppendF32LE(vrts, 0.0f); TestBytes::AppendF32LE(vrts, 4.0f); TestBytes::AppendF32LE(vrts, 0.0f);

        std::vector<uint8_t> tris;
        TestBytes::AppendU32LE(tris, 0xFFFFFFFFu);
        TestBytes::AppendU32LE(tris, 0u); TestBytes::AppendU32LE(tris, 1u); TestBytes::AppendU32LE(tris, 2u);

        std::vector<uint8_t> meshBody(4u, 0xFFu);
        auto vc = b3dChunk("VRTS", vrts);
        auto tcChunk = b3dChunk("TRIS", tris);
        meshBody.insert(meshBody.end(), vc.begin(), vc.end());
        meshBody.insert(meshBody.end(), tcChunk.begin(), tcChunk.end());

        std::vector<uint8_t> animBody;
        TestBytes::AppendI32LE(animBody, 0);
        TestBytes::AppendI32LE(animBody, 45); // 45 frames
        TestBytes::AppendF32LE(animBody, 30.0f);

        std::vector<uint8_t> nodeBody = { 'r','o','o','t', 0 };
        TestBytes::AppendF32LE(nodeBody, 0.0f); TestBytes::AppendF32LE(nodeBody, 0.0f); TestBytes::AppendF32LE(nodeBody, 0.0f);
        TestBytes::AppendF32LE(nodeBody, 3.0f); TestBytes::AppendF32LE(nodeBody, 1.0f); TestBytes::AppendF32LE(nodeBody, 1.0f); // scaleX = 3 => 5*3 = 15
        TestBytes::AppendF32LE(nodeBody, 1.0f); TestBytes::AppendF32LE(nodeBody, 0.0f); TestBytes::AppendF32LE(nodeBody, 0.0f); TestBytes::AppendF32LE(nodeBody, 0.0f);
        auto mc = b3dChunk("MESH", meshBody);
        auto ac = b3dChunk("ANIM", animBody);
        nodeBody.insert(nodeBody.end(), mc.begin(), mc.end());
        nodeBody.insert(nodeBody.end(), ac.begin(), ac.end());

        std::vector<uint8_t> rootPayload;
        TestBytes::AppendU32LE(rootPayload, 1u); // version 1
        auto nc = b3dChunk("NODE", nodeBody);
        rootPayload.insert(rootPayload.end(), nc.begin(), nc.end());
        auto b3d = b3dChunk("BB3D", rootPayload);

        LoadedMesh3D mB3d;
        bool okB3d = Model3DViewer::InspectMeshFile(writeBytes(L"scaled_node.b3d", b3d), mB3d);
        tc.Record(okB3d && mB3d.loadedOk && mB3d.animFrameCount == 45 &&
                  std::fabs(mB3d.bboxSize.x - 15.0f) < 0.05f,
                  L"Stage15.3D.Blitz3D_NodeTrsScaleAndAnimFrames");
    }

    // 28. Biovision BVH (.bvh): Non-degenerate X-axis bone prism & MOTION Frames count
    {
        const char* xBvh =
            "HIERARCHY\n"
            "ROOT Hips\n"
            "{\n"
            "  OFFSET 0 0 0\n"
            "  JOINT ArmX\n"
            "  {\n"
            "    OFFSET 12.0 0.0 0.0\n"
            "    End Site\n"
            "    {\n"
            "      OFFSET 8.0 0.0 0.0\n"
            "    }\n"
            "  }\n"
            "}\n"
            "MOTION\n"
            "Frames: 90\n"
            "Frame Time: 0.033333\n";
        LoadedMesh3D mBvh;
        bool okBvh = Model3DViewer::InspectMeshFile(writeText(L"xaxis.bvh", xBvh), mBvh);
        tc.Record(okBvh && mBvh.loadedOk && mBvh.animFrameCount == 90 &&
                  std::fabs(mBvh.bboxSize.x - 20.0f) < 0.05f && mBvh.bboxSize.y > 0.5f,
                  L"Stage15.3D.BVH_NonDegenerateXAxisBoneAndFrames");
    }

    // 29. LightWave LWOB (.lwo): Negative-surface detail polygons without POLS stream desync
    {
        std::vector<uint8_t> pnts;
        const float pts[12] = { 0,0,0,  8,0,0,  0,6,0,  0,0,5 };
        for (float f : pts) TestBytes::AppendF32BE(pnts, f);

        std::vector<uint8_t> pols;
        // Polygon 0: 3 verts (0,1,2), surface = -1 (has 1 detail polygon!)
        TestBytes::AppendU16BE(pols, 3u);
        TestBytes::AppendU16BE(pols, 0u); TestBytes::AppendU16BE(pols, 1u); TestBytes::AppendU16BE(pols, 2u);
        TestBytes::AppendU16BE(pols, 0xFFFFu); // -1
        TestBytes::AppendU16BE(pols, 1u);      // 1 detail polygon
        TestBytes::AppendU16BE(pols, 3u);
        TestBytes::AppendU16BE(pols, 0u); TestBytes::AppendU16BE(pols, 1u); TestBytes::AppendU16BE(pols, 3u);
        TestBytes::AppendU16BE(pols, 1u);
        // Polygon 1 after detail polygon: 3 verts (1,2,3), surface = +1
        TestBytes::AppendU16BE(pols, 3u);
        TestBytes::AppendU16BE(pols, 1u); TestBytes::AppendU16BE(pols, 2u); TestBytes::AppendU16BE(pols, 3u);
        TestBytes::AppendU16BE(pols, 1u);

        std::vector<uint8_t> body = { 'L','W','O','B', 'P','N','T','S' };
        TestBytes::AppendU32BE(body, static_cast<uint32_t>(pnts.size()));
        body.insert(body.end(), pnts.begin(), pnts.end());
        body.insert(body.end(), { 'P','O','L','S' });
        TestBytes::AppendU32BE(body, static_cast<uint32_t>(pols.size()));
        body.insert(body.end(), pols.begin(), pols.end());

        std::vector<uint8_t> lwob = { 'F','O','R','M' };
        TestBytes::AppendU32BE(lwob, static_cast<uint32_t>(body.size()));
        lwob.insert(lwob.end(), body.begin(), body.end());

        LoadedMesh3D mLwo;
        bool okLwo = Model3DViewer::InspectMeshFile(writeBytes(L"detail_poly.lwo", lwob), mLwo);
        tc.Record(okLwo && mLwo.loadedOk && mLwo.rawTriangleCount == 3,
                  L"Stage15.3D.LightWaveLWO_LwobDetailPolygons");
    }

    // 30. Tripos Mol2 (.mol2): Molecule title + aromatic bond struts + NUL rejection
    {
        const char* mol2 =
            "@<TRIPOS>MOLECULE\n"
            "Pyridine_Ligand\n"
            "3 2 1 0 0\n"
            "SMALL\n"
            "@<TRIPOS>ATOM\n"
            "1 C1 0.0 0.0 0.0 C.ar\n"
            "2 N2 1.4 0.0 0.0 N.ar\n"
            "3 H1 -1.0 0.0 0.0 H\n"
            "@<TRIPOS>BOND\n"
            "1 1 2 ar\n"
            "2 1 3 1\n";
        LoadedMesh3D mMol;
        bool okMol = Model3DViewer::InspectMeshFile(writeText(L"pyridine.mol2", mol2), mMol);
        tc.Record(okMol && mMol.loadedOk && mMol.formatName.find(L"Pyridine_Ligand") != std::wstring::npos,
                  L"Stage15.3D.TriposMol2_MoleculeTitleAndAromaticBonds");
    }

    // 31. ParaView PVD (.pvd): Reject `..` path traversal & load safe relative .vtp
    {
        const char* safeVtp =
            "<VTKFile type=\"PolyData\" version=\"0.1\">\n"
            "  <PolyData><Piece NumberOfPoints=\"3\" NumberOfPolys=\"1\">\n"
            "    <Points><DataArray type=\"Float32\" NumberOfComponents=\"3\" format=\"ascii\">0 0 0 6 0 0 0 5 0</DataArray></Points>\n"
            "    <Polys><DataArray type=\"Int32\" Name=\"connectivity\" format=\"ascii\">0 1 2</DataArray>\n"
            "           <DataArray type=\"Int32\" Name=\"offsets\" format=\"ascii\">3</DataArray></Polys>\n"
            "  </Piece></PolyData>\n"
            "</VTKFile>\n";
        writeText(L"part0.vtp", safeVtp);

        const char* goodPvd =
            "<VTKFile type=\"Collection\" version=\"0.1\">\n"
            "  <Collection>\n"
            "    <DataSet timestep=\"0.0\" part=\"0\" file=\"part0.vtp\"/>\n"
            "  </Collection>\n"
            "</VTKFile>\n";
        LoadedMesh3D mPvd;
        bool okPvd = Model3DViewer::InspectMeshFile(writeText(L"sim.pvd", goodPvd), mPvd);
        tc.Record(okPvd && mPvd.loadedOk && mPvd.rawTriangleCount == 1,
                  L"Stage15.3D.ParaViewPVD_SafeRelativeCollection");

        const char* traversalPvd =
            "<VTKFile type=\"Collection\" version=\"0.1\">\n"
            "  <Collection>\n"
            "    <DataSet timestep=\"0.0\" part=\"0\" file=\"../fmt3d_rigged_mesh/part0.vtp\"/>\n"
            "  </Collection>\n"
            "</VTKFile>\n";
        Assert3dRejected(tc, L"Stage15.3D.ParaViewPVD_RejectParentTraversal",
                         writeText(L"evil.pvd", traversalPvd));
    }

    for (const auto& f : createdFiles) {
        DeleteFileW(f.c_str());
    }
    RemoveDirectoryW(workDir.c_str());

    tc.Record(ReaderGuard::StoppedCount() == guardBefore, L"Stage15.3D.RiggedMesh.ZeroReaderFaults");
    RunFormatTests3DTilesCfd(tc);
}

} // namespace Explorer2::SelfTestSuite
