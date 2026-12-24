#pragma once
#include "VtkGeometry.h"
// Vtk.h - the Visualization Toolkit's own older files (.vtk versions 1.0 to 5.1), as text or binary (big-endian): POLYDATA,
// UNSTRUCTURED_GRID, STRUCTURED_GRID, STRUCTURED_POINTS and RECTILINEAR_GRID.

namespace Formats {
namespace DetailVtk {

// Reads either VTK 1.0–4.2 legacy cell list (n i0 i1 ... per cell) OR VTK 5.0/5.1 OFFSETS + CONNECTIVITY!
inline bool ReadCellArrayVtk(
    const char*& cur, const char* end, bool isBinary,
    size_t hdrFirst, size_t hdrSecond, VtkCellList& out)
{
    out.offsets.clear();
    out.conn.clear();

    // Peek ahead (skipping whitespace) to see if VTK 5.x "OFFSETS" keyword follows
    const char* peek = cur;
    SkipWsVtk(peek, end);
    if (static_cast<size_t>(end - peek) >= 7 &&
        ToLowerVtk(std::string_view(peek, 7)) == "offsets" &&
        (peek + 7 == end || peek[7] == ' ' || peek[7] == '\t' || peek[7] == '\r' || peek[7] == '\n'))
    {
        cur = peek;
        std::string_view offLine;
        if (!ReadLineVtk(cur, end, offLine)) return false;
        std::vector<std::string_view> toks;
        SplitLineTokensVtk(offLine, toks);
        if (toks.size() < 2) return false;

        // Support both "OFFSETS <type>" (count = hdrFirst) and "OFFSETS <count> <type>"
        size_t numOffsets = hdrFirst;
        VtkScalarKind offKind = ParseVtkScalarKind(toks[1]);
        if (offKind == VtkScalarKind::Invalid && toks.size() >= 3) {
            uint64_t k = 0;
            auto [p1, ec1] = std::from_chars(toks[1].data(), toks[1].data() + toks[1].size(), k);
            if (ec1 != std::errc{}) return false;
            numOffsets = static_cast<size_t>(k);
            offKind = ParseVtkScalarKind(toks[2]);
        }
        if (offKind == VtkScalarKind::Invalid || numOffsets == 0) return false;

        std::vector<int64_t> rawOff;
        if (!ReadIntArrayVtk(cur, end, isBinary, numOffsets, offKind, rawOff)) return false;

        SkipWsVtk(cur, end);
        std::string_view connLine;
        if (!ReadLineVtk(cur, end, connLine)) return false;
        SplitLineTokensVtk(connLine, toks);
        if (toks.empty() || ToLowerVtk(toks[0]) != "connectivity" || toks.size() < 2) return false;

        size_t numConn = hdrSecond;
        VtkScalarKind connKind = ParseVtkScalarKind(toks[1]);
        if (connKind == VtkScalarKind::Invalid && toks.size() >= 3) {
            uint64_t m = 0;
            auto [p2, ec2] = std::from_chars(toks[1].data(), toks[1].data() + toks[1].size(), m);
            if (ec2 != std::errc{}) return false;
            numConn = static_cast<size_t>(m);
            connKind = ParseVtkScalarKind(toks[2]);
        }
        if (connKind == VtkScalarKind::Invalid) return false;

        std::vector<int64_t> rawConn;
        if (!ReadIntArrayVtk(cur, end, isBinary, numConn, connKind, rawConn)) return false;

        out.offsets.reserve(rawOff.size());
        for (int64_t o : rawOff) {
            if (o < 0 || static_cast<size_t>(o) > rawConn.size()) return false;
            if (!out.offsets.empty() && static_cast<size_t>(o) < out.offsets.back()) return false;
            out.offsets.push_back(static_cast<size_t>(o));
        }
        out.conn.reserve(rawConn.size());
        for (int64_t id : rawConn) {
            if (id < 0) return false;
            out.conn.push_back(static_cast<uint32_t>(id));
        }
        return true;
    }

    // Legacy VTK 1.0–4.2 format: hdrFirst = numCells, hdrSecond = total integer entries
    const size_t numCells = hdrFirst;
    out.offsets.reserve(std::min<size_t>(numCells + 1, 2000000));
    out.conn.reserve(std::min<size_t>(hdrSecond, 8000000));
    out.offsets.push_back(0);

    if (isBinary) {
        for (size_t c = 0; c < numCells; ++c) {
            if (static_cast<size_t>(end - cur) < 4) return false;
            uint32_t n = RdBE32Vtk(reinterpret_cast<const uint8_t*>(cur));
            cur += 4;
            if (n > 1000000u || static_cast<uint64_t>(end - cur) < static_cast<uint64_t>(n) * 4ULL) return false;
            for (uint32_t k = 0; k < n; ++k) {
                out.conn.push_back(RdBE32Vtk(reinterpret_cast<const uint8_t*>(cur)));
                cur += 4;
            }
            out.offsets.push_back(out.conn.size());
        }
    } else {
        for (size_t c = 0; c < numCells; ++c) {
            int64_t n = 0;
            if (!NextIntAsciiVtk(cur, end, n) || n < 0 || n > 1000000) return false;
            for (int64_t k = 0; k < n; ++k) {
                int64_t idx = 0;
                if (!NextIntAsciiVtk(cur, end, idx) || idx < 0) return false;
                out.conn.push_back(static_cast<uint32_t>(idx));
            }
            out.offsets.push_back(out.conn.size());
        }
    }
    return true;
}

// The numbers behind a header line; binary ones stay where they are
inline bool ReadValuesVtk(const char*& cur, const char* end, bool binary, uint64_t tuples, uint64_t comps, std::string_view type, VtkValues& out) {
    out = VtkValues{};
    const std::string t = ToLowerVtk(type);
    const uint64_t left = static_cast<uint64_t>(end - cur);
    out.kind = ParseVtkScalarKind(t);
    out.comps = static_cast<size_t>(std::max<uint64_t>(1, comps));
    if (out.kind == VtkScalarKind::Invalid || comps > 100000 || tuples > (1ull << 32)) return false;
    const uint64_t count = tuples * comps;
    if (!binary) {
        if (count > left) return false;
        out.text.resize(static_cast<size_t>(count));
        for (double& v : out.text) if (!NextDoubleAsciiVtk(cur, end, v)) return false;
        return true;
    }
    if (t == "bit") {                                           // eight values in a byte, the first one on top
        if ((count + 7) / 8 > left) return false;
        out.text.resize(static_cast<size_t>(count));
        for (size_t i = 0; i < out.text.size(); ++i) out.text[i] = static_cast<uint8_t>(cur[i / 8]) >> (7 - i % 8) & 1;
        cur += (count + 7) / 8;
        return true;
    }
    if (t == "long" || t == "unsigned_long") {
        // Eight bytes when written on Linux, four on Windows: the next line starts behind the right number of them
        const uint64_t n = count * 8;
        if (n <= left && (n == left || cur[n] == '\n' || cur[n] == '\r')) {
            const char* p = cur + n;
            SkipWsVtk(p, end);
            if (p == end || (std::isalpha(static_cast<unsigned char>(*p)) && (p + 1 == end || std::isalpha(static_cast<unsigned char>(p[1]))))) out.kind = t == "long" ? VtkScalarKind::I64 : VtkScalarKind::U64;
        }
    }
    const uint64_t bytes = count * VtkScalarByteSize(out.kind);
    if (bytes > left) return false;
    out.big = true;
    out.at = reinterpret_cast<const uint8_t*>(cur);
    out.bytes = static_cast<size_t>(bytes);
    cur += bytes;
    return true;
}

// Texts of a string array: one in a line, or each with its length before it
inline bool SkipStringsVtk(const char*& cur, const char* end, bool binary, uint64_t count) {
    std::string_view line;
    for (uint64_t i = 0; i < count; ++i) {
        if (!binary) { if (!ReadLineVtk(cur, end, line)) return false; continue; }
        if (cur >= end) return false;
        const uint8_t first = static_cast<uint8_t>(*cur);
        const size_t more = first >> 6 == 3 ? 0 : first >> 6 == 2 ? 1 : first >> 6 == 1 ? 3 : 7;
        if (static_cast<size_t>(end - cur) < more + 1) return false;
        uint64_t n = first & 0x3F;
        for (size_t k = 1; k <= more; ++k) n = n << 8 | static_cast<uint8_t>(cur[k]);
        cur += more + 1;
        if (n > static_cast<uint64_t>(end - cur)) return false;
        cur += n;
    }
    return true;
}

// Names are written with %20 for a space
inline std::string PlainVtkName(std::string_view s) {
    std::string out;
    const auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && hex(s[i + 1]) >= 0 && hex(s[i + 2]) >= 0) { out += static_cast<char>(hex(s[i + 1]) * 16 + hex(s[i + 2])); i += 2; }
        else out += s[i];
    }
    return out;
}

} // namespace DetailVtk

inline bool ParseVtkMesh(const uint8_t* data, size_t size, LoadedMesh3D& mesh) {
    using namespace DetailVtk;
    if (!data || size < 24) return false;
    const char* cur = reinterpret_cast<const char*>(data);
    const char* const end = cur + size;
    if (data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) cur += 3;

    // "# vtk DataFile Version 3.0", a title, ASCII or BINARY, DATASET and its type
    std::string_view line;
    while (ReadLineVtk(cur, end, line) && line.empty()) {}
    if (ToLowerVtk(line).find("# vtk datafile version") == std::string::npos) return false;
    if (!ReadLineVtk(cur, end, line)) return false;
    std::vector<std::string_view> toks;
    const auto nextLine = [&] {
        while (ReadLineVtk(cur, end, line)) { SplitLineTokensVtk(line, toks); if (!toks.empty()) return true; }
        return false;
    };
    if (!nextLine()) return false;
    const std::string form = ToLowerVtk(toks[0]);
    if (form != "binary" && form != "ascii") return false;
    const bool binary = form == "binary";

    const auto number = [&](size_t i, uint64_t& v) {
        v = 0;
        return i < toks.size() && std::from_chars(toks[i].data(), toks[i].data() + toks[i].size(), v).ec == std::errc{};
    };
    const auto real = [&](size_t i, double& v) {
        if (i >= toks.size()) return;
        const char* c = toks[i].data();
        NextDoubleAsciiVtk(c, c + toks[i].size(), v);
    };

    std::string dataset;
    std::vector<Vec3f> pts;
    VtkCellList polys, strips, lines, verts, cells;
    VtkValues types;
    uint64_t dims[3] = { 0, 0, 0 };
    double origin[3] = {}, spacing[3] = { 1.0, 1.0, 1.0 };
    std::vector<double> axis[3];
    struct Choice { VtkValues v; int rank = 99; } best[2];      // the values to show, of the points and of the cells
    int part = 0;                                               // 1 behind POINT_DATA, 2 behind CELL_DATA
    uint64_t each = 0;
    const auto offer = [&](VtkValues& v, std::string_view name, int rank) {
        if (part == 0 || rank >= best[part - 1].rank || v.Tuples() < each || each == 0 || IsVtkHelperArray(name)) return;
        v.name = PlainVtkName(name);
        best[part - 1] = { std::move(v), rank };
    };

    VtkValues v;
    while (nextLine()) {
        const std::string kw = ToLowerVtk(toks[0]);
        uint64_t a = 0, b = 0;
        const bool counted = number(1, a);
        if (kw == "dataset" && toks.size() >= 2) {
            if (!dataset.empty()) break;
            dataset = ToLowerVtk(toks[1]);
        } else if (kw == "points" && counted && toks.size() >= 3) {
            if (a > 100000000 || !ReadValuesVtk(cur, end, binary, a, 3, toks[2], v)) return false;
            pts.resize(static_cast<size_t>(a));
            for (size_t i = 0; i < pts.size(); ++i) pts[i] = { static_cast<float>(v.At(3 * i)), static_cast<float>(v.At(3 * i + 1)), static_cast<float>(v.At(3 * i + 2)) };
        } else if ((kw == "polygons" || kw == "triangle_strips" || kw == "lines" || kw == "vertices" || kw == "cells") && counted && number(2, b)) {
            VtkCellList& to = kw == "polygons" ? polys : kw == "triangle_strips" ? strips : kw == "lines" ? lines : kw == "vertices" ? verts : cells;
            if (!ReadCellArrayVtk(cur, end, binary, static_cast<size_t>(a), static_cast<size_t>(b), to)) return false;
        } else if (kw == "cell_types" && counted) {
            if (!ReadValuesVtk(cur, end, binary, a, 1, "int", types)) return false;
        } else if (kw == "dimensions" && counted) {
            if (!number(1, dims[0]) || !number(2, dims[1]) || !number(3, dims[2])) return false;
        } else if (kw == "origin") {
            for (size_t i = 0; i < 3; ++i) real(i + 1, origin[i]);
        } else if (kw == "spacing" || kw == "aspect_ratio") {
            for (size_t i = 0; i < 3; ++i) real(i + 1, spacing[i]);
        } else if ((kw == "x_coordinates" || kw == "y_coordinates" || kw == "z_coordinates") && counted && toks.size() >= 3) {
            if (!ReadValuesVtk(cur, end, binary, a, 1, toks[2], v)) return false;
            std::vector<double>& to = axis[kw[0] - 'x'];
            to.resize(v.Count());
            for (size_t i = 0; i < to.size(); ++i) to[i] = v.At(i);
        } else if (kw == "metadata") {                          // up to an empty line
            while (ReadLineVtk(cur, end, line)) if (line.find_first_not_of(" \t\r") == std::string_view::npos) break;
        } else if (kw == "point_data" || kw == "cell_data") {
            if (dataset == "polydata" || dataset == "unstructured_grid" || dataset == "structured_grid") {
                // Values are not shown on these; the cells may still follow in files of other programs
                if (dataset != "unstructured_grid" || (cells.Count() && types.Count())) break;
            }
            part = kw[0] == 'p' ? 1 : 2;
            each = a;
        } else if (kw == "scalars" && toks.size() >= 3) {
            const std::string name(toks[1]), type(toks[2]);
            if (!number(3, b) || b == 0) b = 1;
            const char* const back = cur;
            if (!nextLine()) break;
            if (ToLowerVtk(toks[0]) != "lookup_table") cur = back;
            if (!ReadValuesVtk(cur, end, binary, each, b, type, v)) break;
            offer(v, name, b == 1 ? 0 : 2);
        } else if (kw == "color_scalars" && number(2, b)) {
            if (!ReadValuesVtk(cur, end, binary, each, b, binary ? "unsigned_char" : "float", v)) break;
            offer(v, toks[1], 5);
        } else if (kw == "lookup_table" && number(2, b)) {
            if (!ReadValuesVtk(cur, end, binary, b, 4, binary ? "unsigned_char" : "float", v)) break;
        } else if ((kw == "vectors" || kw == "normals" || kw == "tensors" || kw == "tensors6" || kw == "global_ids" || kw == "pedigree_ids" || kw == "edge_flags") && toks.size() >= 3) {
            const uint64_t comps = kw == "vectors" || kw == "normals" ? 3 : kw == "tensors" ? 9 : kw == "tensors6" ? 6 : 1;
            if (!ReadValuesVtk(cur, end, binary, each, comps, toks[2], v)) break;
            if (kw == "vectors") offer(v, toks[1], 3);
        } else if (kw == "texture_coordinates" && toks.size() >= 4 && number(2, b)) {
            if (!ReadValuesVtk(cur, end, binary, each, b, toks[3], v)) break;
        } else if (kw == "field" && number(2, a)) {
            bool ok = true;
            for (uint64_t i = 0; ok && i < a;) {
                ok = nextLine();
                if (!ok) break;
                if (ToLowerVtk(toks[0]) == "metadata") {
                    while (ReadLineVtk(cur, end, line)) if (line.find_first_not_of(" \t\r") == std::string_view::npos) break;
                    continue;
                }
                ++i;
                uint64_t comps = 0, tuples = 0;
                ok = toks.size() >= 4 && number(1, comps) && number(2, tuples);
                if (!ok) break;
                if (ToLowerVtk(toks[3]) == "string") { ok = comps < 1000 && tuples < 100000000 && SkipStringsVtk(cur, end, binary, comps * tuples); continue; }
                const std::string name(toks[0]);
                ok = ReadValuesVtk(cur, end, binary, tuples, comps, toks[3], v);
                if (ok && tuples == each) offer(v, name, comps == 1 ? 1 : 4);
            }
            if (!ok) break;
        }
    }

    std::wstring said;
    const auto dim = [&](int k) { return static_cast<size_t>(dims[k]); };
    if (dataset == "polydata") {
        VtkCellMesher m(pts);
        const auto add = [&](const VtkCellList& l, int64_t type) { for (size_t c = 0; c < l.Count(); ++c) m.Add(type, l.conn.data() + l.offsets[c], l.offsets[c + 1] - l.offsets[c]); };
        add(polys, 7);
        add(strips, 6);
        add(lines, 4);
        add(verts, 2);
        m.Emit(mesh);
    } else if (dataset == "unstructured_grid") {
        if (types.Count() < cells.Count()) return false;
        VtkCellMesher m(pts);
        for (size_t c = 0; c < cells.Count(); ++c) {
            const uint32_t* const at = cells.conn.data() + cells.offsets[c];
            const size_t n = cells.offsets[c + 1] - cells.offsets[c];
            if (types.Int(c) == 42) m.AddPolyhedron(at, n); else m.Add(types.Int(c), at, n);
        }
        m.Emit(mesh);
    } else if (dims[0] == 0 || dims[1] == 0 || dims[2] == 0 || dims[0] > 100000000 || dims[1] > 100000000 || dims[2] > 100000000 || dims[0] * dims[1] > 1000000000 / dims[2]) {
        return false;
    } else if (dataset == "structured_grid") {
        if (pts.size() < dims[0] * dims[1] * dims[2]) return false;
        EmitStructuredBoundaryVtk(mesh, dim(0), dim(1), dim(2), [&](size_t i, size_t j, size_t k) { return pts[(k * dim(1) + j) * dim(0) + i]; });
    } else if (dataset == "structured_points" || dataset == "rectilinear_grid") {
        const bool free = dataset[0] == 'r';
        for (int k = 0; free && k < 3; ++k) if (axis[k].size() < dims[k]) return false;
        const auto at = [&](double x, double y, double z) -> Vec3f {
            if (free) return { static_cast<float>(EvalRectilinearCoordVtk(axis[0], dim(0), x)), static_cast<float>(EvalRectilinearCoordVtk(axis[1], dim(1), y)), static_cast<float>(EvalRectilinearCoordVtk(axis[2], dim(2), z)) };
            return { static_cast<float>(origin[0] + x * spacing[0]), static_cast<float>(origin[1] + y * spacing[1]), static_cast<float>(origin[2] + z * spacing[2]) };
        };
        const size_t n[3] = { dim(0), dim(1), dim(2) };
        VtkGridValues values(n);
        for (int c = 0; c < 2; ++c)
            if (best[c].rank < 99) values.Fill(c == 1, best[c].v);
        said = values.Emit(mesh, at);
    } else {
        return false;
    }
    mesh.formatName = binary ? L"Visualization Toolkit 3D (.vtk Binary" : L"Visualization Toolkit 3D (.vtk";
    mesh.formatName += (said.empty() ? L"" : L", " + said) + L")";
    return !mesh.vertices.empty() && !mesh.tris.empty();
}

} // namespace Formats
