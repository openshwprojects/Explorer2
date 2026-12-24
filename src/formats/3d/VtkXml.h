#pragma once
#include "VtkGeometry.h"
// VtkXml.h - the XML files of the Visualization Toolkit and ParaView: .vtu, .vtp, .vti, .vtr and .vts with one part or
// many, the parallel files .pvtu, .pvtp, .pvti, .pvtr and .pvts whose parts lie in files of their own, blocks of files
// (.vtm, .vtmb, .vtpd, .vtpc, .vth, .vthb) and collections over time (.pvd).

namespace Formats {
namespace VtkXmlDetail {

using namespace DetailVtk;

// ------------------------------------------------------------------------------------------------------- the document

struct Node {
    std::string_view name, attrs, text;                         // text: what stands before the first child
    std::vector<Node> kids;

    std::string Attr(std::string_view key) const {
        std::string_view v;
        return ::Explorer2::XmlTagScan::FindAttr(attrs, key, v, false) ? ::Explorer2::XmlTagScan::DecodeText(v) : std::string();
    }
    const Node* Kid(std::string_view key) const {
        for (const Node& k : kids) if (k.name == key) return &k;
        return nullptr;
    }
};

enum class Packing : uint8_t { None, Zlib, Lz4, Lzma };

struct Document {
    Node root;                                                  // <VTKFile>
    std::string type;
    Packing packing = Packing::None;
    bool big = false, wide = false;                             // byte order; words of 64 bits in front of the data
    bool raw = false;                                           // how the appended data are written
    const uint8_t* tail = nullptr;                              // behind the underscore which starts them
    size_t tailSize = 0;

    bool Parse(const uint8_t* data, size_t size) {
        if (!data || size < 32) return false;
        const std::string_view all(reinterpret_cast<const char*>(data), size);
        if (all.substr(0, 4096).find("<VTKFile") == std::string_view::npos) return false;
        std::vector<Node*> open;
        ::Explorer2::XmlTagScan::XmlTag tag;
        size_t at = 0, count = 0;
        while (::Explorer2::XmlTagScan::NextTag(all, at, tag)) {
            if (open.empty()) {
                if (tag.localName != "VTKFile" || tag.isClosing || tag.isSelfClosing) return false;
                root.name = tag.localName;
                root.attrs = tag.attrs;
                open.push_back(&root);
                continue;
            }
            if (tag.isClosing) {
                if (tag.localName != open.back()->name) return false;
                open.pop_back();
                if (open.empty()) break;
                continue;
            }
            if (tag.localName == "AppendedData") {              // may hold any bytes
                std::string_view enc;
                ::Explorer2::XmlTagScan::FindAttr(tag.attrs, "encoding", enc);
                raw = ToLowerVtk(enc) == "raw";
                const size_t from = all.find('_', tag.afterTag);
                if (from == std::string_view::npos) break;
                size_t to = all.rfind("</AppendedData");
                if (to == std::string_view::npos || to <= from) to = size;
                tail = data + from + 1;
                tailSize = to - from - 1;
                break;
            }
            if (++count > 2000000 || open.size() > 64) return false;
            Node& kid = open.back()->kids.emplace_back();
            kid.name = tag.localName;
            kid.attrs = tag.attrs;
            if (tag.isSelfClosing) continue;
            const size_t end = all.find('<', tag.afterTag);
            kid.text = all.substr(tag.afterTag, end == std::string_view::npos ? end : end - tag.afterTag);
            open.push_back(&kid);
        }
        type = root.Attr("type");
        big = ToLowerVtk(root.Attr("byte_order")) == "bigendian";
        wide = ToLowerVtk(root.Attr("header_type")) == "uint64";
        const std::string by = ToLowerVtk(root.Attr("compressor"));
        if (by.find("zlib") != std::string::npos) packing = Packing::Zlib;
        else if (by.find("lz4") != std::string::npos) packing = Packing::Lz4;
        else if (by.find("lzma") != std::string::npos) packing = Packing::Lzma;
        else if (!by.empty()) return false;
        return !type.empty();
    }
};

// -------------------------------------------------------------------------------------------------------------- arrays

// Bytes from the file as they are or from base64 text; there each run may end with its own filling
class Source {
public:
    Source(const uint8_t* at, size_t n, bool raw) : m_at(at), m_left(n), m_raw(raw) {}
    bool Take(uint64_t n, std::vector<uint8_t>& keep, const uint8_t*& p) {
        if (m_raw) {
            if (n > m_left) return false;
            p = m_at;
            m_at += n;
            m_left -= static_cast<size_t>(n);
            return true;
        }
        if (n > m_left) return false;                           // four letters for three bytes
        keep.clear();
        keep.reserve(static_cast<size_t>(n));
        while (keep.size() < n) {
            if (m_left == 0) return false;
            const int v = Letter(*m_at);
            const bool fill = *m_at == '=';
            ++m_at;
            --m_left;
            if (fill) { m_acc = 0; m_bits = 0; continue; }
            if (v < 0) continue;
            m_acc = m_acc << 6 | static_cast<uint32_t>(v);
            m_bits += 6;
            if (m_bits >= 8) { m_bits -= 8; keep.push_back(static_cast<uint8_t>(m_acc >> m_bits)); }
        }
        p = keep.data();
        return true;
    }

private:
    static int Letter(uint8_t c) {
        return c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
    }
    const uint8_t* m_at;
    size_t m_left;
    bool m_raw;
    uint32_t m_acc = 0;
    int m_bits = 0;
};

// The bytes of one array: a word with their number in front, or the sizes of the packed blocks
inline bool Unpack(const Document& d, Source in, VtkValues& out) {
    constexpr uint64_t kMost = 1ull << 30;
    const size_t w = d.wide ? 8 : 4;
    std::vector<uint8_t> keep;
    const uint8_t* p = nullptr;
    const auto word = [&](size_t i) -> uint64_t {
        uint64_t v = 0;
        for (size_t k = 0; k < w; ++k) v = v << 8 | p[i * w + (d.big ? k : w - 1 - k)];
        return v;
    };
    if (d.packing == Packing::None) {
        if (!in.Take(w, keep, p)) return false;
        const uint64_t n = word(0);
        if (n > kMost || !in.Take(n, out.raw, p)) return false;
        if (p != out.raw.data()) { out.at = p; out.bytes = static_cast<size_t>(n); }
        return true;
    }
    if (!in.Take(3 * w, keep, p)) return false;
    const uint64_t blocks = word(0), size = word(1), last = word(2);
    if (blocks == 0) return true;
    if (blocks > (1u << 24) || size > (1u << 28) || last > size) return false;
    std::vector<uint8_t> sizes, block;
    const uint8_t* s = nullptr;
    if (!in.Take(blocks * w, sizes, s)) return false;
    std::vector<uint64_t> packed(static_cast<size_t>(blocks));
    p = s;
    for (size_t i = 0; i < packed.size(); ++i) packed[i] = word(i);
    for (size_t i = 0; i < packed.size(); ++i) {
        const size_t want = static_cast<size_t>(i + 1 < packed.size() || last == 0 ? size : last);
        if (out.raw.size() + want > kMost || !in.Take(packed[i], keep, p)) return false;
        const size_t n = static_cast<size_t>(packed[i]);
        const bool ok = d.packing == Packing::Zlib ? ::Explorer2::ZipDeflate::InflateZlib(p, n, block, want)
                      : d.packing == Packing::Lz4  ? ::Explorer2::Lz4::DecodeBlockExact(p, n, want, block)
                                                   : ::Explorer2::StreamCodecs::DecompressXzStream(p, n, block, want);
        if (!ok || block.size() < want) return false;
        out.raw.insert(out.raw.end(), block.begin(), block.begin() + static_cast<ptrdiff_t>(want));
    }
    return true;
}

inline VtkScalarKind XmlKind(std::string_view type) {
    const std::string t = ToLowerVtk(type);
    if (t == "float32") return VtkScalarKind::F32;
    if (t == "float64") return VtkScalarKind::F64;
    if (t == "int8") return VtkScalarKind::I8;
    if (t == "uint8" || t == "bit") return VtkScalarKind::U8;
    if (t == "int16") return VtkScalarKind::I16;
    if (t == "uint16") return VtkScalarKind::U16;
    if (t == "int32") return VtkScalarKind::I32;
    if (t == "uint32") return VtkScalarKind::U32;
    if (t == "int64") return VtkScalarKind::I64;
    if (t == "uint64") return VtkScalarKind::U64;
    return VtkScalarKind::Invalid;
}

inline bool Load(const Document& d, const Node& array, VtkValues& out) {
    out = VtkValues{};
    const std::string type = array.Attr("type"), format = ToLowerVtk(array.Attr("format"));
    out.kind = XmlKind(type);
    if (out.kind == VtkScalarKind::Invalid) return false;
    out.big = d.big;
    out.name = array.Attr("Name");
    const std::string comps = array.Attr("NumberOfComponents");
    if (!comps.empty()) out.comps = static_cast<size_t>(std::clamp(std::atoi(comps.c_str()), 1, 100000));
    if (format.empty() || format == "ascii") {
        const char* cur = array.text.data();
        const char* const end = cur + array.text.size();
        double v = 0.0;
        while (NextDoubleAsciiVtk(cur, end, v)) out.text.push_back(v);
        return !out.text.empty();
    }
    bool ok = false;
    if (format == "binary") {
        ok = Unpack(d, Source(reinterpret_cast<const uint8_t*>(array.text.data()), array.text.size(), false), out);
    } else if (format == "appended") {
        const std::string offset = array.Attr("offset");
        const uint64_t at = std::strtoull(offset.c_str(), nullptr, 10);
        ok = !offset.empty() && at < d.tailSize && Unpack(d, Source(d.tail + at, d.tailSize - static_cast<size_t>(at), d.raw), out);
    }
    if (ok && ToLowerVtk(type) == "bit") {                      // eight values in a byte, the first one on top
        const uint8_t* const p = out.at ? out.at : out.raw.data();
        const size_t n = out.at ? out.bytes : out.raw.size();
        if (n > (1u << 25)) return false;
        out.text.resize(n * 8);
        for (size_t i = 0; i < out.text.size(); ++i) out.text[i] = p[i / 8] >> (7 - i % 8) & 1;
    }
    return ok && out.Count() > 0;
}

inline bool Load(const Document& d, const Node* section, std::string_view name, VtkValues& out) {
    if (section)
        for (const Node& a : section->kids)
            if (a.name == "DataArray" && ToLowerVtk(a.Attr("Name")) == name) return Load(d, a, out);
    return false;
}

inline bool LoadPoints(const Document& d, const Node& piece, std::vector<Vec3f>& out) {
    out.clear();
    const Node* const section = piece.Kid("Points");
    VtkValues v;
    if (!section) return false;
    for (const Node& a : section->kids) {
        if (a.name != "DataArray" || !Load(d, a, v)) continue;
        if (a.Attr("NumberOfComponents").empty()) v.comps = 3;
        out.resize(v.Tuples());
        for (size_t i = 0; i < out.size(); ++i)
            out[i] = { static_cast<float>(v.At(i * v.comps)), v.comps > 1 ? static_cast<float>(v.At(i * v.comps + 1)) : 0.0f, v.comps > 2 ? static_cast<float>(v.At(i * v.comps + 2)) : 0.0f };
        return !out.empty();
    }
    return false;
}

// Which of the arrays is worth showing: the one named in the section, else the first with one number each
inline const Node* PickArray(const Node& section, std::string& wanted) {
    const Node* best = nullptr;
    int rank = 9;
    const std::string scalars = section.Attr("Scalars"), vectors = section.Attr("Vectors");
    for (const Node& a : section.kids) {
        if (a.name != "DataArray" || XmlKind(a.Attr("type")) == VtkScalarKind::Invalid) continue;
        const std::string name = a.Attr("Name"), comps = a.Attr("NumberOfComponents");
        if (!wanted.empty()) { if (name == wanted) return &a; continue; }
        if (IsVtkHelperArray(name)) continue;
        const int r = !scalars.empty() && name == scalars ? 0 : comps.empty() || comps == "1" || comps == "0" ? 1 : !vectors.empty() && name == vectors ? 2 : 3;
        if (r < rank) { rank = r; best = &a; }
    }
    if (best) wanted = best->Attr("Name");
    return best;
}

inline bool Numbers(std::string_view s, double* to, size_t n) {
    const char* cur = s.data();
    const char* const end = cur + s.size();
    for (size_t i = 0; i < n; ++i) if (!NextDoubleAsciiVtk(cur, end, to[i])) return false;
    return true;
}

// Which points along the axes a part holds; empty parts say "0 -1"
struct Extent {
    int64_t lo[3] = {}, hi[3] = { -1, -1, -1 };
    bool Read(const std::string& s) {
        double v[6];
        if (!Numbers(s, v, 6)) return false;
        for (int k = 0; k < 3; ++k) {
            if (!(std::fabs(v[2 * k]) < 1e9) || !(v[2 * k + 1] >= v[2 * k]) || !(v[2 * k + 1] < 1e9)) return false;
            lo[k] = static_cast<int64_t>(v[2 * k]);
            hi[k] = static_cast<int64_t>(v[2 * k + 1]);
        }
        return true;
    }
    size_t Count(int k) const { return static_cast<size_t>(hi[k] - lo[k] + 1); }
};

// ------------------------------------------------------------------------------------------------------------- datasets

// One dataset, whose parts may come from several files
class Dataset {
public:
    // type without the P of the parallel files, head: the element of the same name
    bool Begin(std::string_view type, const Node& head) {
        m_type = type;
        if (m_type == "UnstructuredGrid" || m_type == "PolyData") return true;
        if (m_type != "ImageData" && m_type != "RectilinearGrid" && m_type != "StructuredGrid") return false;
        if (!m_whole.Read(head.Attr("WholeExtent"))) return false;
        for (int k = 0; k < 3; ++k) m_n[k] = m_whole.Count(k);
        if (m_type == "StructuredGrid") return true;
        m_values = std::make_unique<VtkGridValues>(m_n);
        double v[9];
        if (Numbers(head.Attr("Origin"), v, 3)) std::copy(v, v + 3, m_origin);
        if (Numbers(head.Attr("Spacing"), v, 3)) std::copy(v, v + 3, m_spacing);
        if (Numbers(head.Attr("Direction"), v, 9)) std::copy(v, v + 9, m_direction);
        return true;
    }

    void Add(const Document& d, const Node& head, LoadedMesh3D& mesh) {
        for (const Node& piece : head.kids) {
            if (piece.name != "Piece") continue;
            if (m_type == "UnstructuredGrid") Cells(d, piece, mesh);
            else if (m_type == "PolyData") Faces(d, piece, mesh);
            else Grid(d, piece, mesh);
        }
    }

    std::wstring Finish(LoadedMesh3D& mesh) {
        if (m_type == "StructuredGrid") { Points(mesh); return {}; }
        if (!m_values) return {};
        for (int k = 0; m_type[0] == 'R' && k < 3; ++k) {
            if (m_axis[k].size() != m_n[k]) return {};
            for (const double v : m_axis[k]) if (!std::isfinite(v)) return {};
        }
        const auto at = [&](double x, double y, double z) -> Vec3f {
            if (m_type[0] == 'R') return { static_cast<float>(EvalRectilinearCoordVtk(m_axis[0], m_n[0], x)), static_cast<float>(EvalRectilinearCoordVtk(m_axis[1], m_n[1], y)), static_cast<float>(EvalRectilinearCoordVtk(m_axis[2], m_n[2], z)) };
            const double g[3] = { (x + static_cast<double>(m_whole.lo[0])) * m_spacing[0], (y + static_cast<double>(m_whole.lo[1])) * m_spacing[1], (z + static_cast<double>(m_whole.lo[2])) * m_spacing[2] };
            float p[3];
            for (int k = 0; k < 3; ++k) p[k] = static_cast<float>(m_origin[k] + m_direction[3 * k] * g[0] + m_direction[3 * k + 1] * g[1] + m_direction[3 * k + 2] * g[2]);
            return { p[0], p[1], p[2] };
        };
        return m_values->Emit(mesh, at);
    }

private:
    std::string m_type;
    Extent m_whole;
    size_t m_n[3] = { 1, 1, 1 };
    double m_origin[3] = {}, m_spacing[3] = { 1, 1, 1 }, m_direction[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
    std::vector<double> m_axis[3];
    std::unique_ptr<VtkGridValues> m_values;
    std::string m_wanted[2];                                    // names of the arrays shown, of the points and of the cells
    struct Part { Extent e; std::vector<Vec3f> points; };
    std::vector<Part> m_parts;

    struct List {
        std::vector<size_t> ends;
        std::vector<uint32_t> ids;
        size_t Start(size_t c) const { return c == 0 ? 0 : ends[c - 1]; }
    };
    // "connectivity" and "offsets"; an offset tells where a cell ends, some programs write the first start as well
    static bool ReadList(const Document& d, const Node* section, List& out, const char* ids = "connectivity", const char* ends = "offsets", size_t cells = 0) {
        out = List{};
        VtkValues a, b;
        if (!Load(d, section, ids, a) || !Load(d, section, ends, b)) return false;
        const size_t n = b.Count(), first = n > 1 && n == cells + 1 && b.Int(0) == 0 ? 1 : 0;
        out.ids.resize(a.Count());
        for (size_t i = 0; i < out.ids.size(); ++i) { const int64_t v = a.Int(i); out.ids[i] = v < 0 || v >= kNoVtkPoint ? kNoVtkPoint : static_cast<uint32_t>(v); }
        size_t before = 0;
        for (size_t i = first; i < n; ++i) {
            const int64_t e = b.Int(i);
            if (e < static_cast<int64_t>(before) || static_cast<uint64_t>(e) > out.ids.size()) return false;
            out.ends.push_back(before = static_cast<size_t>(e));
        }
        return true;
    }
    static size_t CountOf(const Node& n, std::string_view key) { return static_cast<size_t>(std::strtoull(n.Attr(key).c_str(), nullptr, 10)); }

    // Copies of cells which belong to another part, and cells which are switched off
    static std::vector<bool> Unseen(const Document& d, const Node& piece, size_t count) {
        std::vector<bool> out(count, false);
        const Node* const section = piece.Kid("CellData");
        VtkValues v;
        const bool kind = Load(d, section, "vtkghosttype", v);
        if (!kind && !Load(d, section, "vtkghostlevels", v)) return out;
        if (v.Tuples() < count) return out;
        for (size_t i = 0; i < count; ++i) { const int64_t g = v.Int(i * v.comps); out[i] = kind ? (g & 33) != 0 : g > 0; }
        return out;
    }

    void Cells(const Document& d, const Node& piece, LoadedMesh3D& mesh) {
        std::vector<Vec3f> points;
        List cells, faces;
        VtkValues types, stream, starts, cellFaces, cellEnds;
        const Node* const section = piece.Kid("Cells");
        if (!LoadPoints(d, piece, points) || !Load(d, section, "types", types) || !ReadList(d, section, cells, "connectivity", "offsets", types.Count())) return;
        const size_t count = std::min(cells.ends.size(), types.Count());
        const std::vector<bool> unseen = Unseen(d, piece, count);
        // Solids of any shape have lists of faces, in older files as one stream of numbers
        const bool old = Load(d, section, "faces", stream) && Load(d, section, "faceoffsets", starts) && starts.Count() >= count;
        const bool now = !old && ReadList(d, section, faces, "face_connectivity", "face_offsets") && Load(d, section, "polyhedron_to_faces", cellFaces) && Load(d, section, "polyhedron_offsets", cellEnds) && cellEnds.Count() >= count;
        VtkCellMesher m(points);
        size_t at = 0;
        std::vector<uint32_t> block;
        for (size_t c = 0; c < count; ++c) {
            const int64_t type = types.Int(c);
            size_t from = at;
            if (old || now) {
                const int64_t e = old ? starts.Int(c) : cellEnds.Int(c);
                const size_t most = old ? stream.Count() : cellFaces.Count();
                if (e >= static_cast<int64_t>(at) && static_cast<uint64_t>(e) <= most) at = static_cast<size_t>(e);
                else if (e >= 0) from = at;
            }
            if (unseen[c]) continue;
            if (type != 42) { m.Add(type, cells.ids.data() + cells.Start(c), cells.ends[c] - cells.Start(c)); continue; }
            if (old) {
                block.clear();
                for (size_t i = from; i < at; ++i) { const int64_t v = stream.Int(i); block.push_back(v < 0 || v >= kNoVtkPoint ? kNoVtkPoint : static_cast<uint32_t>(v)); }
                if (!block.empty()) m.AddPolyhedron(block.data(), block.size());
            } else if (now) {
                std::vector<std::vector<uint32_t>> list;
                for (size_t i = from; i < at; ++i) {
                    int64_t f = cellFaces.Int(i);
                    if (f < 0) f = -(f + 1);                    // seen from the other side
                    if (static_cast<uint64_t>(f) >= faces.ends.size()) continue;
                    const size_t k = static_cast<size_t>(f);
                    list.emplace_back(faces.ids.begin() + static_cast<ptrdiff_t>(faces.Start(k)), faces.ids.begin() + static_cast<ptrdiff_t>(faces.ends[k]));
                }
                m.AddPolyhedron(list);
            }
        }
        m.Emit(mesh);
    }

    void Faces(const Document& d, const Node& piece, LoadedMesh3D& mesh) {
        std::vector<Vec3f> points;
        if (!LoadPoints(d, piece, points)) return;
        VtkCellMesher m(points);
        // The numbers of cells of all kinds follow one another in this order
        static constexpr struct { const char *section, *count; int type; } kKinds[] = { { "Verts", "NumberOfVerts", 2 }, { "Lines", "NumberOfLines", 4 }, { "Strips", "NumberOfStrips", 6 }, { "Polys", "NumberOfPolys", 7 } };
        List lists[4];
        size_t total = 0;
        for (int k = 0; k < 4; ++k) {
            const size_t n = CountOf(piece, kKinds[k].count);
            ReadList(d, piece.Kid(kKinds[k].section), lists[k], "connectivity", "offsets", n);
            total += lists[k].ends.size();
        }
        const std::vector<bool> unseen = Unseen(d, piece, total);
        size_t before = 0;
        for (const int k : { 0, 1, 3, 2 }) {                    // values are kept in the order points, lines, faces, strips
            for (size_t c = 0; c < lists[k].ends.size(); ++c, ++before)
                if (!unseen[before]) m.Add(kKinds[k].type, lists[k].ids.data() + lists[k].Start(c), lists[k].ends[c] - lists[k].Start(c));
        }
        m.Emit(mesh);
    }

    void Grid(const Document& d, const Node& piece, LoadedMesh3D&) {
        Extent e;
        const std::string own = piece.Attr("Extent");
        if (own.empty()) e = m_whole;
        else if (!e.Read(own)) return;
        size_t from[3], n[3];
        for (int k = 0; k < 3; ++k) {
            if (e.lo[k] < m_whole.lo[k] || e.hi[k] > m_whole.hi[k]) return;
            from[k] = static_cast<size_t>(e.lo[k] - m_whole.lo[k]);
            n[k] = e.Count(k);
        }
        if (m_type == "StructuredGrid") {
            Part part;
            part.e = e;
            if (LoadPoints(d, piece, part.points) && n[0] <= part.points.size() && n[1] <= part.points.size() / n[0] && n[2] <= part.points.size() / n[0] / n[1]) m_parts.push_back(std::move(part));
            return;
        }
        VtkValues v;
        if (m_type == "RectilinearGrid") {
            const Node* const section = piece.Kid("Coordinates");
            int k = 0;
            if (section)
                for (const Node& a : section->kids) {
                    if (a.name != "DataArray" || k == 3) continue;
                    // The whole axis is as long as the parts make it
                    if (Load(d, a, v) && v.Count() >= n[k] && (m_axis[k].size() == m_n[k] || (m_n[k] <= 64 * v.Count() + 100000))) {
                        m_axis[k].resize(m_n[k], std::nan(""));
                        for (size_t i = 0; i < n[k]; ++i) m_axis[k][from[k] + i] = v.At(i);
                    }
                    ++k;
                }
        }
        for (int c = 0; c < 2; ++c) {
            const Node* const section = piece.Kid(c ? "CellData" : "PointData");
            const Node* const array = section ? PickArray(*section, m_wanted[c]) : nullptr;
            if (array && Load(d, *array, v)) m_values->Fill(c == 1, v, from, n);
        }
    }

    void Points(LoadedMesh3D& mesh) {
        size_t have = 0;
        for (const Part& p : m_parts) have += p.points.size();
        if (m_n[0] > 4 * have || m_n[1] > 4 * have / m_n[0] || m_n[2] > 4 * have / m_n[0] / m_n[1]) return;
        std::vector<Vec3f> all;
        if (m_parts.size() == 1 && have == m_n[0] * m_n[1] * m_n[2]) {
            all = std::move(m_parts[0].points);
        } else {
            const float no = std::nanf("");
            all.assign(m_n[0] * m_n[1] * m_n[2], { no, no, no });
            for (const Part& p : m_parts) {
                size_t i = 0;
                for (int64_t z = p.e.lo[2]; z <= p.e.hi[2]; ++z)
                    for (int64_t y = p.e.lo[1]; y <= p.e.hi[1]; ++y) {
                        const size_t row = (static_cast<size_t>(z - m_whole.lo[2]) * m_n[1] + static_cast<size_t>(y - m_whole.lo[1])) * m_n[0] + static_cast<size_t>(p.e.lo[0] - m_whole.lo[0]);
                        for (size_t x = 0; x < p.e.Count(0); ++x) all[row + x] = p.points[i++];
                    }
            }
        }
        EmitStructuredBoundaryVtk(mesh, m_n[0], m_n[1], m_n[2], [&](size_t i, size_t j, size_t k) { return all[(k * m_n[1] + j) * m_n[0] + i]; });
    }
};

// --------------------------------------------------------------------------------------------------------------- files

struct Files {                                                  // what files which name other files may still open
    int count = 4096;
    uint64_t bytes = 2ull << 30;
    std::set<double> times;
    std::vector<std::wstring> open;                             // one inside the other
};

// The element which holds the dataset has the name of the type
inline bool ReadOther(const std::wstring& path, Files& files, std::vector<uint8_t>& bytes, Document& d) {
    uint64_t size = 0;
    if (files.count-- <= 0 || !::Explorer2::PathUtils::ReadFileBytes(path, 512u << 20, bytes, &size) || bytes.size() < size || size > files.bytes) return false;
    files.bytes -= size;
    return d.Parse(bytes.data(), bytes.size());
}

inline std::wstring Beside(const std::wstring& path, const std::string& name) {
    std::wstring rel = ::Explorer2::PathUtils::Utf8ToWide(name);
    while (rel.rfind(L"./", 0) == 0) rel.erase(0, 2);
    for (wchar_t& c : rel) if (c == L'/') c = L'\\';
    return ::Explorer2::PathUtils::GetParentPath(path) + L"\\" + rel;
}

struct Reference { std::string file; double time = 0.0; };

// All files named somewhere below; false when one of them lies outside the folder
inline bool Collect(const Node& n, std::vector<Reference>& out, size_t limit = 4096) {
    for (const Node& k : n.kids) {
        if (k.name == "DataSet" || k.name == "Piece") {
            Reference r;
            r.file = k.Attr("file");
            if (!r.file.empty()) {
                if (!::Explorer2::ReaderText::IsSafeRelativeSubFile(r.file)) return false;
                const std::string t = k.Attr("timestep");
                if (!t.empty()) ::Explorer2::ReaderText::ParseDoubleSv(t, r.time);
                if (out.size() < limit) out.push_back(std::move(r));
            }
        }
        if (!Collect(k, out, limit)) return false;
    }
    return true;
}

inline bool Draw(const Document& d, const std::wstring& path, Files& files, int depth, LoadedMesh3D& mesh, std::wstring& said) {
    const Node* const head = d.root.Kid(d.type);
    if (!head || depth > 4) return false;
    const size_t before = mesh.tris.size();

    // One dataset, in this file or in one file for each part
    std::string_view type = d.type;
    const bool parallel = type[0] == 'P' && type != "PolyData";
    if (parallel) type.remove_prefix(1);
    Dataset set;
    if (set.Begin(type, *head)) {
        if (!parallel) {
            set.Add(d, *head, mesh);
        } else {
            for (const Node& piece : head->kids) {
                if (piece.name != "Piece" || path.empty()) continue;
                const std::string name = piece.Attr("Source");
                if (!::Explorer2::ReaderText::IsSafeRelativeSubFile(name)) return false;
                std::vector<uint8_t> bytes;
                Document part;
                if (!ReadOther(Beside(path, name), files, bytes, part) || part.type != type) continue;
                if (const Node* const own = part.root.Kid(part.type)) set.Add(part, *own, mesh);
            }
        }
        said = set.Finish(mesh);
        return mesh.tris.size() > before;
    }

    // Blocks and steps of time in other files; of the steps the first one is shown
    std::vector<Reference> list;
    if (path.empty() || !Collect(*head, list) || list.empty()) return false;
    const bool collection = d.type == "Collection";
    files.open.push_back(path);
    for (const Reference& r : list) {
        if (collection && depth == 0) files.times.insert(r.time);
        if (collection && std::fabs(r.time - list[0].time) > 1e-9) continue;
        std::vector<uint8_t> bytes;
        Document part;
        std::wstring ignored;
        const std::wstring other = Beside(path, r.file);
        if (std::find(files.open.begin(), files.open.end(), other) != files.open.end()) continue;
        if (ReadOther(other, files, bytes, part)) Draw(part, other, files, depth + 1, mesh, ignored);
    }
    files.open.pop_back();
    return mesh.tris.size() > before;
}

} // namespace VtkXmlDetail

E2_DRACO_NOINLINE inline bool ParseVtkXml(const uint8_t* data, size_t size, const std::wstring& ext, const std::wstring& fullPath, LoadedMesh3D& mesh) {
    using namespace VtkXmlDetail;
    Document d;
    if (!d.Parse(data, size)) return false;
    mesh.vertices.clear();
    mesh.tris.clear();
    Files files;
    std::wstring said;
    if (!Draw(d, fullPath, files, 0, mesh, said)) return false;
    if (!files.times.empty()) mesh.animFrameCount = files.times.size();
    static constexpr struct { const char* type; const wchar_t* name; } kNames[] = {
        { "UnstructuredGrid", L"VTK XML Unstructured Grid FEM" }, { "PolyData", L"VTK XML PolyData Surface" }, { "ImageData", L"VTK XML ImageData Volume" },
        { "RectilinearGrid", L"VTK XML RectilinearGrid" }, { "StructuredGrid", L"VTK XML StructuredGrid" }, { "Collection", L"ParaView Data Multi-Block Collection" },
    };
    const bool parallel = d.type[0] == 'P' && d.type != "PolyData";
    mesh.formatName = parallel ? L"VTK XML Parallel Dataset" : L"VTK XML Multi-Block Dataset";
    for (const auto& n : kNames) {
        if (d.type == n.type) mesh.formatName = n.name;
        else if (parallel && d.type.substr(1) == n.type) mesh.formatName = std::wstring(n.name) + L", parallel";
    }
    mesh.formatName += L" (" + ext + (said.empty() ? L")" : L", " + said + L")");
    return !mesh.vertices.empty() && !mesh.tris.empty();
}

} // namespace Formats
