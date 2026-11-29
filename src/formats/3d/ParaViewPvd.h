#pragma once
// ParaViewPvd.h — ParaView Data Multi-Block Collection (.pvd) Reader
#include "../common/MeshFormatCommon.h"
#include "VtkXmlUnstructured.h"
#include "VtkXmlPolyData.h"
#include "VtkXmlImageData.h"
#include "VtkXmlRectilinear.h"
#include "VtkXmlStructured.h"

namespace Formats {

E2_DRACO_NOINLINE inline bool ParseParaViewPvd(
    const uint8_t* data,
    size_t size,
    const std::wstring& fullPath,
    LoadedMesh3D& mesh,
    int pvdDepth = 0)
{
    using namespace VtkXmlDetail;
    if (!data || size < 32u || pvdDepth > 2) return false;

    const size_t nulScan = std::min<size_t>(size, 8192u);
    for (size_t i = 0; i < nulScan; ++i) {
        if (data[i] == 0u) return false;
    }

    std::string_view fullSv = ReaderText::StripUtf8Bom(
        std::string_view(reinterpret_cast<const char*>(data), size));
    const size_t vfPos = fullSv.find("<VTKFile");
    if (vfPos == std::string_view::npos || vfPos > 4096u) return false;
    const size_t vfGt = fullSv.find('>', vfPos);
    if (vfGt == std::string_view::npos) return false;
    const std::string_view vfTag = fullSv.substr(vfPos, vfGt - vfPos + 1u);

    const std::string rootType = GetXmlAttr(vfTag, "type");
    if (rootType != "Collection") return false;
    if (fullPath.empty()) return false;

    const std::wstring baseDir = PathUtils::GetParentPath(fullPath);
    const std::string_view collXml = FindXmlElementBody(fullSv, "Collection");
    if (collXml.empty()) return false;

    struct PvdEntry { double ts = 0.0; std::string file; };
    std::vector<PvdEntry> dsList;
    std::set<double> distinctTimesteps;

    size_t dp = 0;
    while ((dp = collXml.find("<DataSet", dp)) != std::string_view::npos && dsList.size() < 4096u) {
        const size_t gt = collXml.find('>', dp + 8u);
        if (gt == std::string_view::npos) break;
        const std::string_view dTag = collXml.substr(dp, gt - dp + 1u);
        std::string fAttr = GetXmlAttr(dTag, "file");
        const std::string tsAttr = GetXmlAttr(dTag, "timestep");
        double ts = 0.0;
        if (!tsAttr.empty()) {
            ReaderText::ParseDoubleSv(tsAttr, ts);
        }
        if (!fAttr.empty()) {
            // Reject path traversal (`..`, leading `/` or `\`, drive colons, control chars)
            if (!ReaderText::IsSafeRelativeSubFile(fAttr)) return false;
            dsList.push_back({ ts, std::move(fAttr) });
            distinctTimesteps.insert(ts);
        }
        dp = gt + 1u;
    }
    if (dsList.empty()) return false;

    mesh.vertices.clear();
    mesh.tris.clear();
    const double targetTs = dsList[0].ts;
    for (const auto& de : dsList) {
        if (std::fabs(de.ts - targetTs) > 1e-9) continue; // Load all multi-block parts of first timestep
        std::wstring wRel = PathUtils::Utf8ToWide(de.file);
        for (wchar_t& wc : wRel) {
            if (wc == L'/') wc = L'\\';
        }
        const std::wstring subPath = baseDir + L"\\" + wRel;
        std::vector<uint8_t> subBytes;
        if (!PathUtils::ReadFileBytes(subPath, 128ULL * 1024ULL * 1024ULL, subBytes) || subBytes.empty()) continue;

        LoadedMesh3D partMesh;
        const uint8_t* sd = subBytes.data();
        const size_t ss = subBytes.size();
        const bool subOk = ParseVtkXmlUnstructured(sd, ss, partMesh) ||
                           ParseVtkXmlPolyData(sd, ss, partMesh) ||
                           ParseVtkXmlImageData(sd, ss, partMesh) ||
                           ParseVtkXmlRectilinear(sd, ss, partMesh) ||
                           ParseVtkXmlStructured(sd, ss, partMesh) ||
                           ParseParaViewPvd(sd, ss, subPath, partMesh, pvdDepth + 1);
        if (subOk && !partMesh.vertices.empty() && !partMesh.tris.empty()) {
            const uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
            mesh.vertices.insert(mesh.vertices.end(), partMesh.vertices.begin(), partMesh.vertices.end());
            for (const auto& t : partMesh.tris) {
                mesh.tris.push_back({ base + t.i0, base + t.i1, base + t.i2, {} });
            }
        }
    }
    if (mesh.vertices.empty() || mesh.tris.empty()) return false;
    mesh.animFrameCount = distinctTimesteps.size();
    mesh.formatName = L"ParaView Data Multi-Block Collection (.pvd)";
    return true;
}

} // namespace Formats
