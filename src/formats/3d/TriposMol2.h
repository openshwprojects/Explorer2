#pragma once
// TriposMol2.h — Tripos Sybyl 3D Molecular Structure (.mol2) Reader
#include "../common/MeshFormatCommon.h"

namespace Formats {

inline bool ParseTriposMol2(const uint8_t* data, size_t size, const std::wstring& ext, LoadedMesh3D& mesh) {
    if (!data || size < 16 || ext != L".mol2") return false;
    const size_t nulScan = std::min<size_t>(size, 8192u);
    for (size_t i = 0; i < nulScan; ++i) {
        if (data[i] == 0u) return false;
    }

    std::string_view sv = ReaderText::StripUtf8Bom(
        std::string_view(reinterpret_cast<const char*>(data), size));
    const size_t atomSec = sv.find("@<TRIPOS>ATOM");
    if (atomSec == std::string_view::npos) return false;

    std::string molTitle;
    const size_t molSec = sv.find("@<TRIPOS>MOLECULE");
    if (molSec != std::string_view::npos) {
        size_t mp = molSec;
        std::string_view hdrLn, nameLn;
        if (ReaderText::NextLineSv(sv, mp, hdrLn)) {
            while (mp < sv.size()) {
                if (!ReaderText::NextLineSv(sv, mp, nameLn)) break;
                nameLn = ReaderText::TrimCrTabSpace(nameLn);
                if (nameLn.empty() || nameLn.front() == '#') continue;
                if (nameLn.front() != '@' && nameLn != "****") {
                    molTitle.assign(nameLn.data(), std::min<size_t>(nameLn.size(), 64u));
                }
                break;
            }
        }
    }

    mesh.vertices.clear();
    mesh.tris.clear();
    mesh.formatName = molTitle.empty()
        ? L"Tripos Sybyl 3D Molecule (.mol2)"
        : (L"Tripos Sybyl 3D Molecule (.mol2 \u2014 " + PathUtils::Utf8ToWide(molTitle) + L")");

    auto elementRadius = [](std::string_view atomTypeOrName) -> float {
        const size_t dot = atomTypeOrName.find('.');
        if (dot != std::string_view::npos) atomTypeOrName = atomTypeOrName.substr(0, dot);
        if (atomTypeOrName.empty()) return 0.34f;
        const char c0 = static_cast<char>(std::toupper(static_cast<unsigned char>(atomTypeOrName[0])));
        const char c1 = (atomTypeOrName.size() >= 2u) ? static_cast<char>(std::tolower(static_cast<unsigned char>(atomTypeOrName[1]))) : '\0';
        if (c0 == 'H' && (c1 == '\0' || (c1 >= '0' && c1 <= '9'))) return 0.22f;
        if (c0 == 'P' || c0 == 'S' || (c0 == 'C' && c1 == 'l') || (c0 == 'B' && c1 == 'r') ||
            (c0 == 'F' && c1 == 'e') || (c0 == 'Z' && c1 == 'n') || c0 == 'I')
        {
            return 0.42f;
        }
        return 0.34f;
    };

    std::vector<Vec3f> atoms;
    size_t pos = atomSec;
    std::string_view dummyHdr;
    if (!ReaderText::NextLineSv(sv, pos, dummyHdr)) return false;

    while (pos < sv.size() && atoms.size() < 50000u) {
        std::string_view ln;
        if (!ReaderText::NextLineSv(sv, pos, ln)) break;
        ln = ReaderText::TrimCrTabSpace(ln);
        if (ln.empty() || ln.front() == '#') continue;
        if (ln.front() == '@') break;

        std::string_view tId, tName, tx, ty, tz, tType;
        int id = 0;
        float x = 0, y = 0, z = 0;
        if (ReaderText::NextTokenSv(ln, tId) && ReaderText::ParseIntSv(tId, id) &&
            ReaderText::NextTokenSv(ln, tName) &&
            ReaderText::NextTokenSv(ln, tx) && ReaderText::ParseFloatSv(tx, x) &&
            ReaderText::NextTokenSv(ln, ty) && ReaderText::ParseFloatSv(ty, y) &&
            ReaderText::NextTokenSv(ln, tz) && ReaderText::ParseFloatSv(tz, z))
        {
            ReaderText::NextTokenSv(ln, tType);
            atoms.push_back({ x, y, z });
            const float r = elementRadius(tType.empty() ? tName : tType);
            DetailMeshSciCad::AddOctaSphere(mesh, x, y, z, r);
        }
    }

    const size_t bondSec = sv.find("@<TRIPOS>BOND");
    if (bondSec != std::string_view::npos && !atoms.empty()) {
        size_t bp = bondSec;
        if (ReaderText::NextLineSv(sv, bp, dummyHdr)) {
            size_t bondCount = 0;
            while (bp < sv.size() && bondCount < 100000u) {
                std::string_view bln;
                if (!ReaderText::NextLineSv(sv, bp, bln)) break;
                bln = ReaderText::TrimCrTabSpace(bln);
                if (bln.empty() || bln.front() == '#') continue;
                if (bln.front() == '@') break;

                std::string_view tBid, tA1, tA2, tOrder;
                int bid = 0, a1 = 0, a2 = 0;
                if (ReaderText::NextTokenSv(bln, tBid) && ReaderText::ParseIntSv(tBid, bid) &&
                    ReaderText::NextTokenSv(bln, tA1)  && ReaderText::ParseIntSv(tA1, a1) &&
                    ReaderText::NextTokenSv(bln, tA2)  && ReaderText::ParseIntSv(tA2, a2))
                {
                    if (a1 >= 1 && a2 >= 1 && a1 != a2 &&
                        static_cast<size_t>(a1) <= atoms.size() && static_cast<size_t>(a2) <= atoms.size())
                    {
                        ReaderText::NextTokenSv(bln, tOrder);
                        const float strutRad = (tOrder == "3") ? 0.16f :
                                               (tOrder == "2" || ReaderText::AsciiEqCI(tOrder, "ar")) ? 0.13f : 0.095f;
                        DetailMeshSciCad::AddStrut3D(mesh, atoms[static_cast<size_t>(a1 - 1)], atoms[static_cast<size_t>(a2 - 1)], strutRad);
                        ++bondCount;
                    }
                }
            }
        }
    }

    return !mesh.vertices.empty() && !mesh.tris.empty();
}

} // namespace Formats
