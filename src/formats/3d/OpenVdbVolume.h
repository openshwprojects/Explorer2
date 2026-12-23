#pragma once
// OpenVdbVolume.h - OpenVDB sparse volumes (.vdb, file versions 221 to 225): grids packed with Blosc, zlib or not at all,
// with whole or half precision, with or without grid offsets. Shown is the surface: where a level set is zero, where smoke
// gets dense, or else the outline of the voxels in use. Volumes of more than about a million voxels are sampled coarser.
// Layout as in the OpenVDB sources (io/Archive.cc, io/Compression.h, tree/*.h). Blosc.h comes from the including file.
#include "../common/MeshFormatCommon.h"

namespace Formats {
namespace VdbDetail {

struct Cursor {
    const uint8_t* data = nullptr;
    size_t size = 0, pos = 0;

    const uint8_t* Take(uint64_t bytes) {
        if (bytes > size - pos) return nullptr;
        const uint8_t* p = data + pos;
        pos += static_cast<size_t>(bytes);
        return p;
    }
    bool U32(uint32_t& v) {
        const uint8_t* p = Take(4);
        if (p) v = ::Explorer2::ByteIO::RdU32LE(p);
        return p != nullptr;
    }
    bool Text(std::string& s) {
        uint32_t length = 0;
        if (!U32(length)) return false;
        const uint8_t* p = Take(length);
        if (p) s.assign(reinterpret_cast<const char*>(p), length);
        return p != nullptr;
    }
    bool Doubles(double* out, size_t count) {
        const uint8_t* p = Take(count * 8u);
        for (size_t i = 0; p && i < count; ++i) out[i] = ::Explorer2::ByteIO::RdF64LE(p + i * 8u);
        return p != nullptr;
    }
};

inline bool TestBit(const uint8_t* bits, size_t i) { return ((bits[i >> 3] >> (i & 7u)) & 1u) != 0; }

inline size_t CountBits(const uint8_t* bits, size_t bytes) {
    size_t n = 0;
    for (size_t i = 0; i < bytes; ++i) n += static_cast<size_t>(std::popcount(bits[i]));
    return n;
}

// Name, type and data pairs, of the file and of each grid. Only the class of a grid is of use here.
inline bool ReadMetadata(Cursor& in, std::string* gridClass) {
    uint32_t count = 0;
    if (!in.U32(count)) return false;
    std::string name, type, value;
    for (uint32_t i = 0; i < count; ++i) {
        if (!in.Text(name) || !in.Text(type) || !in.Text(value)) return false;
        if (gridClass && name == "class") *gridClass = value;
    }
    return true;
}

// Index to world space, as a row vector times this 4x4 matrix
struct Transform {
    double m[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };

    Vec3f Apply(double x, double y, double z) const {
        return { static_cast<float>(x * m[0] + y * m[4] + z * m[8] + m[12]), static_cast<float>(x * m[1] + y * m[5] + z * m[9] + m[13]),
                 static_cast<float>(x * m[2] + y * m[6] + z * m[10] + m[14]) };
    }
    bool Mirrors() const {
        return m[0] * (m[5] * m[10] - m[6] * m[9]) - m[1] * (m[4] * m[10] - m[6] * m[8]) + m[2] * (m[4] * m[9] - m[5] * m[8]) < 0.0;
    }
};

inline bool ReadTransform(Cursor& in, Transform& t, int depth = 0) {
    std::string type;
    if (depth > 2 || !in.Text(type)) return false;
    t = {};
    double v[18] = {};
    if (type == "UniformScaleMap" || type == "ScaleMap") {     // scale, voxel size and three derived vectors
        if (!in.Doubles(v, 15)) return false;
        for (int i = 0; i < 3; ++i) t.m[i * 5] = v[i];
    } else if (type == "UniformScaleTranslateMap" || type == "ScaleTranslateMap") {
        if (!in.Doubles(v, 18)) return false;
        for (int i = 0; i < 3; ++i) {
            t.m[12 + i] = v[i];
            t.m[i * 5] = v[3 + i];
        }
    } else if (type == "TranslationMap") {
        if (!in.Doubles(t.m + 12, 3)) return false;
    } else if (type == "AffineMap" || type == "UnitaryMap") {
        if (!in.Doubles(t.m, 16)) return false;
    } else if (type == "NonlinearFrustumMap") {                // box, taper, depth, then a map; shown without the taper
        if (!in.Doubles(v, 8) || !ReadTransform(in, t, depth + 1)) return false;
    } else {
        return false;
    }
    for (double x : t.m) {
        if (!std::isfinite(x)) return false;
    }
    return true;
}

struct ValueType {
    size_t bytes = 0, halfBytes = 0;                           // of one value in memory, and as stored with half precision
    enum class Scalar { None, Half, Float, Double } scalar = Scalar::None;
    bool plainLeaves = false;                                  // leaves hold values packed like those of the other nodes
};

inline bool FindValueType(const std::string& name, ValueType& t) {
    using S = ValueType::Scalar;
    struct Known { const char* name; ValueType type; };
    static const Known kTypes[] = {
        { "float", { 4, 2, S::Float, true } }, { "double", { 8, 2, S::Double, true } }, { "half", { 2, 2, S::Half, true } },
        { "vec3s", { 12, 6, S::None, true } }, { "vec3d", { 24, 6, S::None, true } },   { "vec3h", { 6, 6, S::None, true } },
        { "vec3i", { 12, 12, S::None, true } }, { "int32", { 4, 4, S::None, true } },   { "int64", { 8, 8, S::None, true } },
        { "bool", { 1, 1, S::None, false } },  { "mask", { 1, 1, S::None, false } },
        { "ptidx32", { 4, 4, S::None, false } }, { "ptdataidx32", { 4, 4, S::None, false } },
    };
    for (const Known& k : kTypes) {
        if (name == std::string("Tree_") + k.name + "_5_4_3") {
            t = k.type;
            return true;
        }
    }
    return false;
}

struct GridHeader {
    std::string name, type, parent, gridClass;
    int64_t gridPos = 0, blockPos = 0, endPos = 0;
    bool half = false;
    ValueType value;
};

struct Leaf {
    int32_t origin[3];
    uint8_t active[64];                                        // one bit per voxel, z runs fastest
};

// A node of 16^3 leaves or one of 32^3 nodes: an entry holds the index of a child, or the bits of the value of a tile
struct Node {
    int32_t origin[3];
    std::vector<uint32_t> entry;
    std::vector<uint8_t> child, active;
};

struct RootEntry {
    int64_t node = -1;
    float value = 0.0f;
    bool active = false;
};

struct Spot {
    int64_t leaf = -1;
    float value = 0.0f;
    bool active = false;
};

inline uint64_t KeyOf(int32_t x, int32_t y, int32_t z) {
    constexpr uint64_t kMask = (uint64_t{ 1 } << 21) - 1u;
    return (static_cast<uint64_t>(x) & kMask) << 42 | (static_cast<uint64_t>(y) & kMask) << 21 | (static_cast<uint64_t>(z) & kMask);
}

class Grid {
public:
    GridHeader head;
    Transform transform;
    uint64_t activeVoxels = 0;                                 // in leaves and tiles

    // Reads one grid from its packing flags to the end of its topology.
    bool ReadTopology(Cursor& in, uint32_t version, uint32_t fileFlags) {
        m_version = version;
        m_flags = fileFlags;
        if (version >= 222 && !in.U32(m_flags)) return false;
        if (!ReadMetadata(in, &head.gridClass) || !ReadTransform(in, transform)) return false;
        if (!head.parent.empty()) return true;                 // shares the tree of another grid
        uint32_t buffers = 0, tiles = 0, children = 0;
        if (!in.U32(buffers) || !ReadPlainValue(in, m_background) || !in.U32(tiles) || !in.U32(children)) return false;
        for (uint32_t i = 0; i < tiles; ++i) {
            int32_t at[3];
            RootEntry e;
            if (!ReadCorner(in, at) || !ReadPlainValue(in, e.value)) return false;
            const uint8_t* active = in.Take(1);
            if (!active) return false;
            e.active = *active != 0;
            m_root[KeyOf(at[0] >> 12, at[1] >> 12, at[2] >> 12)] = e;
        }
        if (children > 2048u) return false;
        for (uint32_t i = 0; i < children; ++i) {
            Node upper;
            if (!ReadCorner(in, upper.origin) || !ReadNode(in, upper, 32768, uint64_t{ 1 } << 21)) return false;
            for (uint32_t n = 0; n < 32768u; ++n) {
                if (!TestBit(upper.child.data(), n)) continue;
                Node lower;
                Place(lower.origin, upper.origin, n, 5, 128);
                if (m_lower.size() >= 65536u || !ReadNode(in, lower, 4096, 512)) return false;
                for (uint32_t k = 0; k < 4096u; ++k) {
                    if (!TestBit(lower.child.data(), k)) continue;
                    const uint8_t* mask = in.Take(64);
                    if (!mask) return false;
                    Leaf leaf;
                    Place(leaf.origin, lower.origin, k, 4, 8);
                    std::memcpy(leaf.active, mask, 64);
                    activeVoxels += CountBits(mask, 64);
                    lower.entry[k] = static_cast<uint32_t>(m_leaves.size());
                    m_leaves.push_back(leaf);
                }
                upper.entry[n] = static_cast<uint32_t>(m_lower.size());
                m_lower.push_back(std::move(lower));
            }
            RootEntry e;
            e.node = static_cast<int64_t>(m_upper.size());
            m_root[KeyOf(upper.origin[0] >> 12, upper.origin[1] >> 12, upper.origin[2] >> 12)] = e;
            m_upper.push_back(std::move(upper));
        }
        m_fileLeaves = m_leaves.size();
        return true;
    }

    // Reads the voxels, or only finds where they end when `keep` is off.
    bool ReadVoxels(Cursor& in, bool keep) {
        if (!head.parent.empty()) return true;
        if (keep) {
            LeavesFromTiles();
            for (m_step = 1; m_step < 8 && m_leaves.size() > size_t{ 16000 } * m_step * m_step * m_step; m_step *= 2) {}
            m_side = 8 / m_step;
            if (IsScalar()) m_values.assign(m_leaves.size() * PerLeaf(), m_background);
        }
        if (!IsScalar() && keep) return true;                  // the outline needs no values
        float voxels[512];
        for (size_t i = 0; i < m_fileLeaves; ++i) {
            const uint8_t* mask = in.Take(64);
            if (!mask) return false;
            uint8_t extra = 1;
            if (m_version < 222 || !head.value.plainLeaves) {
                if (!in.Take(12)) return false;                // the corner again
                if (head.value.plainLeaves) {
                    const uint8_t* n = in.Take(1);
                    if (!n) return false;
                    extra = *n;
                }
            }
            if (!head.value.plainLeaves) {
                if (head.type.find("_pt") != std::string::npos) return false;      // points: their end cannot be found
                if (head.type.find("_bool") != std::string::npos && !in.Take(64)) return false;
                continue;
            }
            if (!ReadValues(in, 512, mask, keep ? voxels : nullptr)) return false;
            for (uint8_t e = 1; e < extra; ++e) {
                if (!ReadPacked(in, 512, nullptr)) return false;
            }
            if (!keep) continue;
            float* out = &m_values[i * PerLeaf()];
            for (int x = 0; x < 8; x += m_step) {
                for (int y = 0; y < 8; y += m_step) {
                    for (int z = 0; z < 8; z += m_step) *out++ = voxels[x * 64 + y * 8 + z];
                }
            }
            for (size_t v = 0; v < 512; ++v) {
                if (!TestBit(mask, v) || !std::isfinite(voxels[v])) continue;
                m_low = std::min(m_low, voxels[v]);
                m_high = std::max(m_high, voxels[v]);
                m_sum += voxels[v];
                ++m_count;
            }
        }
        for (size_t i = m_fileLeaves; i < m_leaves.size() && !m_values.empty(); ++i) {
            std::fill_n(&m_values[i * PerLeaf()], PerLeaf(), m_tileValues[i - m_fileLeaves]);
        }
        return true;
    }

    bool IsScalar() const { return head.value.scalar != ValueType::Scalar::None; }
    bool IsLevelSet() const { return IsScalar() && head.gridClass == "level set"; }

    void Build(LoadedMesh3D& mesh) {
        if (m_leaves.empty()) return;
        const size_t before = mesh.tris.size();
        if (IsScalar()) {
            const bool distances = IsLevelSet() || (m_low < 0.0f && m_high > 0.0f && m_low >= -m_background && m_high <= m_background);
            if (distances) {
                Surface(mesh, 0.0f, true);
            } else if (m_count > 0 && m_low >= m_background) {
                Surface(mesh, static_cast<float>(m_background + (m_sum / static_cast<double>(m_count) - m_background) * 0.5), false);
            }
        }
        if (mesh.tris.size() == before) Outline(mesh);
    }

private:
    size_t PerLeaf() const { return static_cast<size_t>(m_side) * m_side * m_side; }

    static void Place(int32_t out[3], const int32_t corner[3], uint32_t index, int log2, int32_t width) {
        const uint32_t mask = (1u << log2) - 1u;
        for (int a = 0; a < 3; ++a) {
            const uint32_t step = (index >> ((2 - a) * log2)) & mask;
            out[a] = static_cast<int32_t>(static_cast<uint32_t>(corner[a]) + step * static_cast<uint32_t>(width));
        }
    }

    static bool ReadCorner(Cursor& in, int32_t at[3]) {
        const uint8_t* p = in.Take(12);
        for (int a = 0; p && a < 3; ++a) at[a] = ::Explorer2::ByteIO::RdI32LE(p + a * 4);
        return p != nullptr;
    }

    float Convert(const uint8_t* p, bool half) const {
        if (half || head.value.scalar == ValueType::Scalar::Half) return ::Explorer2::ByteIO::HalfToFloat(::Explorer2::ByteIO::RdU16LE(p));
        if (head.value.scalar == ValueType::Scalar::Double) return static_cast<float>(::Explorer2::ByteIO::RdF64LE(p));
        return ::Explorer2::ByteIO::RdF32LE(p);
    }

    bool ReadPlainValue(Cursor& in, float& v) const {
        const uint8_t* p = in.Take(head.value.bytes);
        if (p && IsScalar()) v = Convert(p, false);
        return p != nullptr;
    }

    // Packed values without their description; `out` may be null.
    bool ReadPacked(Cursor& in, size_t count, float* out) {
        const size_t each = head.half ? head.value.halfBytes : head.value.bytes, bytes = count * each;
        if (bytes == 0 && each != head.value.bytes) return true;               // halves: not even a length is stored
        const uint8_t* p = nullptr;
        if ((m_flags & 5u) != 0u) {
            const uint8_t* n = in.Take(8);
            if (!n) return false;
            const int64_t packed = ::Explorer2::ByteIO::RdI64LE(n);
            if (packed <= 0) {
                if (packed != -static_cast<int64_t>(bytes)) return false;
                p = in.Take(bytes);
            } else {
                p = in.Take(static_cast<uint64_t>(packed));
                if (p && out && bytes > 0) {
                    const bool ok = (m_flags & 4u) != 0u ? ::Explorer2::Blosc::Decompress(p, static_cast<size_t>(packed), m_work, bytes)
                                                         : ::Explorer2::ZipDeflate::InflateZlib(p, static_cast<size_t>(packed), m_work, bytes);
                    if (!ok || m_work.size() != bytes) return false;
                    p = m_work.data();
                }
            }
        } else {
            p = in.Take(bytes);
        }
        if (!p) return false;
        for (size_t i = 0; out && i < count; ++i) out[i] = Convert(p + i * each, head.half);
        return true;
    }

    // The values of one node: a byte that says how the inactive ones are given, then the active ones alone or all.
    bool ReadValues(Cursor& in, size_t count, const uint8_t* active, float* out) {
        uint8_t kind = 6;
        if (m_version >= 222) {
            const uint8_t* k = in.Take(1);
            if (!k || *k > 6) return false;
            kind = *k;
        }
        float off = kind == 0 ? m_background : -m_background, on = m_background;
        if ((kind == 2 || kind == 4 || kind == 5) && !ReadPlainValue(in, off)) return false;
        if (kind == 5 && !ReadPlainValue(in, on)) return false;
        const uint8_t* choice = nullptr;
        if (kind >= 3 && kind <= 5) {
            choice = in.Take(count / 8u);
            if (!choice) return false;
        }
        const bool onlyActive = (m_flags & 2u) != 0u && kind != 6;
        const size_t stored = onlyActive ? CountBits(active, count / 8u) : count;
        if (!ReadPacked(in, stored, out)) return false;
        if (!out || stored == count) return true;
        for (size_t i = count, from = stored; i-- > 0;) {      // spread them in place, from the end
            if (TestBit(active, i)) out[i] = out[--from];
            else out[i] = choice && TestBit(choice, i) ? on : off;
        }
        return true;
    }

    bool ReadNode(Cursor& in, Node& node, size_t count, uint64_t voxelsPerEntry) {
        const uint8_t* masks = in.Take(count / 4u);
        if (!masks) return false;
        node.child.assign(masks, masks + count / 8u);
        node.active.assign(masks + count / 8u, masks + count / 4u);
        for (size_t i = 0; i < count / 8u; ++i) {
            activeVoxels += voxelsPerEntry * static_cast<uint64_t>(std::popcount(static_cast<uint8_t>(node.active[i] & ~node.child[i])));
        }
        node.entry.assign(count, std::bit_cast<uint32_t>(m_background));
        std::vector<float> values(IsScalar() ? count : 0u);
        float* out = IsScalar() ? values.data() : nullptr;
        size_t stored = count;
        if (m_version < 222) stored = count - CountBits(masks, count / 8u);    // only what is no child, one after another
        if (!ReadValues(in, stored, node.active.data(), out)) return false;
        for (size_t i = 0, from = 0; out && i < count; ++i) {
            if (m_version >= 222) node.entry[i] = std::bit_cast<uint32_t>(out[i]);
            else if (!TestBit(masks, i)) node.entry[i] = std::bit_cast<uint32_t>(out[from++]);
        }
        return true;
    }

    Spot Find(int32_t x, int32_t y, int32_t z) const {
        Spot s;
        s.value = m_background;
        const auto r = m_root.find(KeyOf(x >> 12, y >> 12, z >> 12));
        if (r == m_root.end()) return s;
        s.value = r->second.value;
        s.active = r->second.active;
        if (r->second.node < 0) return s;
        const Node& upper = m_upper[static_cast<size_t>(r->second.node)];
        size_t i = static_cast<size_t>((x >> 7 & 31) << 10 | (y >> 7 & 31) << 5 | (z >> 7 & 31));
        if (!TestBit(upper.child.data(), i)) {
            s.value = std::bit_cast<float>(upper.entry[i]);
            s.active = TestBit(upper.active.data(), i);
            return s;
        }
        const Node& lower = m_lower[upper.entry[i]];
        i = static_cast<size_t>((x >> 3 & 15) << 8 | (y >> 3 & 15) << 4 | (z >> 3 & 15));
        if (TestBit(lower.child.data(), i)) {
            s.leaf = lower.entry[i];
        } else {
            s.value = std::bit_cast<float>(lower.entry[i]);
            s.active = TestBit(lower.active.data(), i);
        }
        return s;
    }

    // Whole active tiles become leaves where they border on something else, so that a surface can run along them.
    void LeavesFromTiles() {
        for (Node& upper : m_upper) {
            for (uint32_t n = 0; n < 32768u && m_lower.size() < 2048u; ++n) {
                if (TestBit(upper.child.data(), n) || !TestBit(upper.active.data(), n)) continue;
                Node lower;
                Place(lower.origin, upper.origin, n, 5, 128);
                lower.child.assign(512, 0);
                lower.active.assign(512, 0xFF);
                lower.entry.assign(4096, upper.entry[n]);
                upper.child[n >> 3] |= static_cast<uint8_t>(1u << (n & 7u));
                upper.entry[n] = static_cast<uint32_t>(m_lower.size());
                m_lower.push_back(std::move(lower));
            }
        }
        for (Node& lower : m_lower) {
            for (uint32_t k = 0; k < 4096u && m_tileValues.size() < 500000u; ++k) {
                if (TestBit(lower.child.data(), k) || !TestBit(lower.active.data(), k)) continue;
                Leaf leaf;
                Place(leaf.origin, lower.origin, k, 4, 8);
                bool border = false;
                for (int a = 0; a < 6 && !border; ++a) {
                    int32_t at[3] = { leaf.origin[0], leaf.origin[1], leaf.origin[2] };
                    at[a / 2] = static_cast<int32_t>(static_cast<uint32_t>(at[a / 2]) + (a % 2 ? 8u : ~7u));
                    const Spot s = Find(at[0], at[1], at[2]);
                    border = s.leaf < 0 && !s.active;
                }
                if (!border) continue;
                std::memset(leaf.active, 0xFF, 64);
                m_tileValues.push_back(std::bit_cast<float>(lower.entry[k]));
                lower.child[k >> 3] |= static_cast<uint8_t>(1u << (k & 7u));
                lower.entry[k] = static_cast<uint32_t>(m_leaves.size());
                m_leaves.push_back(leaf);
            }
        }
    }

    size_t InLeaf(int32_t x, int32_t y, int32_t z) const {
        return static_cast<size_t>(((x & 7) / m_step * m_side + (y & 7) / m_step) * m_side + (z & 7) / m_step);
    }

    float Value(int32_t x, int32_t y, int32_t z) const {
        const Spot s = Find(x, y, z);
        return s.leaf < 0 ? s.value : m_values[static_cast<size_t>(s.leaf) * PerLeaf() + InLeaf(x, y, z)];
    }

    // Is any voxel in use among those a sample of the outline stands for?
    bool Used(int32_t x, int32_t y, int32_t z) const {
        const Spot s = Find(x, y, z);
        if (s.leaf < 0) return s.active;
        const uint8_t* bits = m_leaves[static_cast<size_t>(s.leaf)].active;
        for (int a = 0; a < m_step; ++a) {
            for (int b = 0; b < m_step; ++b) {
                for (int c = 0; c < m_step; ++c) {
                    if (TestBit(bits, static_cast<size_t>(((x & 7) + a) << 6 | ((y & 7) + b) << 3 | ((z & 7) + c)))) return true;
                }
            }
        }
        return false;
    }

    // Quads around `edge` run counter-clockwise about axis `a`
    static void AddQuad(LoadedMesh3D& mesh, const uint32_t v[4], bool flip) {
        if (flip) {
            mesh.tris.push_back({ v[0], v[2], v[1], {} });
            mesh.tris.push_back({ v[0], v[3], v[2], {} });
        } else {
            mesh.tris.push_back({ v[0], v[1], v[2], {} });
            mesh.tris.push_back({ v[0], v[2], v[3], {} });
        }
    }

    // Surface nets: one corner in every cell the surface passes, one quad across every edge it cuts.
    void Surface(LoadedMesh3D& mesh, float level, bool insideIsBelow) {
        const int n = m_side, wide = n + 2;
        const auto inside = [&](float v) { return insideIsBelow ? v < level : v > level; };
        std::vector<uint32_t> cornerOf(m_values.size(), UINT32_MAX);
        std::unordered_map<uint64_t, uint32_t> looseCorners;   // of cells that start outside of all leaves
        const auto corner = [&](const int32_t at[3]) -> uint32_t {
            const Spot s = Find(at[0], at[1], at[2]);
            uint32_t& id = s.leaf >= 0 ? cornerOf[static_cast<size_t>(s.leaf) * PerLeaf() + InLeaf(at[0], at[1], at[2])]
                                       : looseCorners.try_emplace(KeyOf(at[0] / m_step, at[1] / m_step, at[2] / m_step), UINT32_MAX).first->second;
            if (id != UINT32_MAX) return id;
            float v[8];
            for (int c = 0; c < 8; ++c) v[c] = Value(at[0] + (c >> 2) * m_step, at[1] + (c >> 1 & 1) * m_step, at[2] + (c & 1) * m_step);
            double sum[3] = {};
            int cuts = 0;
            for (int a = 0; a < 3; ++a) {
                const int bit = 4 >> a;
                for (int c = 0; c < 8; ++c) {
                    if ((c & bit) != 0 || inside(v[c]) == inside(v[c | bit])) continue;
                    double t = (static_cast<double>(level) - v[c]) / (static_cast<double>(v[c | bit]) - v[c]);
                    if (!(t >= 0.0 && t <= 1.0)) t = 0.5;
                    for (int d = 0; d < 3; ++d) sum[d] += d == a ? t : ((c >> (2 - d)) & 1);
                    ++cuts;
                }
            }
            const double share = cuts > 0 ? static_cast<double>(m_step) / cuts : 0.0;
            id = static_cast<uint32_t>(mesh.vertices.size());
            mesh.vertices.push_back(transform.Apply(at[0] + sum[0] * share, at[1] + sum[1] * share, at[2] + sum[2] * share));
            return id;
        };

        const bool mirrored = transform.Mirrors();
        std::vector<float> box(static_cast<size_t>(wide) * wide * wide);
        const size_t strides[3] = { static_cast<size_t>(wide) * wide, static_cast<size_t>(wide), 1u };
        for (size_t leaf = 0; leaf < m_leaves.size() && mesh.tris.size() < kMaxTriangles; ++leaf) {
            const int32_t* o = m_leaves[leaf].origin;
            const float* own = &m_values[leaf * PerLeaf()];
            bool any = false, all = true;
            for (int x = -1; x <= n; ++x) {
                for (int y = -1; y <= n; ++y) {
                    for (int z = -1; z <= n; ++z) {
                        const bool within = x >= 0 && x < n && y >= 0 && y < n && z >= 0 && z < n;
                        const float v = within ? own[(x * n + y) * n + z] : Value(o[0] + x * m_step, o[1] + y * m_step, o[2] + z * m_step);
                        box[(static_cast<size_t>(x + 1) * wide + (y + 1)) * wide + (z + 1)] = v;
                        (inside(v) ? any : all) = inside(v);
                    }
                }
            }
            if (!any || all) continue;
            for (int a = 0; a < 3; ++a) {
                int32_t before[3] = { o[0], o[1], o[2] };
                before[a] -= 8;
                const int first = Find(before[0], before[1], before[2]).leaf < 0 ? -1 : 0;     // nobody else would do that edge
                const int b = (a + 1) % 3, c = (a + 2) % 3;
                int32_t at[3];
                for (at[a] = first; at[a] < n; ++at[a]) {
                    for (at[b] = 0; at[b] < n; ++at[b]) {
                        for (at[c] = 0; at[c] < n; ++at[c]) {
                            const size_t i = (at[0] + 1) * strides[0] + (at[1] + 1) * strides[1] + (at[2] + 1);
                            const bool in0 = inside(box[i]);
                            if (in0 == inside(box[i + strides[a]])) continue;
                            uint32_t v[4];
                            static constexpr int kAround[4][2] = { { 1, 1 }, { 0, 1 }, { 0, 0 }, { 1, 0 } };
                            for (int k = 0; k < 4; ++k) {
                                int32_t cell[3] = { at[0], at[1], at[2] };
                                cell[b] -= kAround[k][0];
                                cell[c] -= kAround[k][1];
                                for (int d = 0; d < 3; ++d) cell[d] = o[d] + cell[d] * m_step;
                                v[k] = corner(cell);
                            }
                            AddQuad(mesh, v, in0 == mirrored);
                        }
                    }
                }
            }
        }
    }

    // The outer sides of the voxels in use, as cubes
    void Outline(LoadedMesh3D& mesh) const {
        const bool mirrored = transform.Mirrors();
        for (size_t leaf = 0; leaf < m_leaves.size() && mesh.tris.size() < kMaxTriangles; ++leaf) {
            const int32_t* o = m_leaves[leaf].origin;
            for (int i = 0; i < 512; ++i) {
                const int32_t at[3] = { o[0] + (i >> 6), o[1] + (i >> 3 & 7), o[2] + (i & 7) };
                if (((i >> 6 | i >> 3 | i) & (m_step - 1)) != 0 || !Used(at[0], at[1], at[2])) continue;
                for (int a = 0; a < 3; ++a) {
                    const int b = (a + 1) % 3, c = (a + 2) % 3;
                    for (int side = 0; side < 2; ++side) {
                        int32_t next[3] = { at[0], at[1], at[2] };
                        next[a] += side != 0 ? m_step : -m_step;
                        if (Used(next[0], next[1], next[2])) continue;
                        uint32_t v[4];
                        static constexpr int kCorner[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
                        for (int k = 0; k < 4; ++k) {
                            double p[3];
                            p[a] = at[a] - 0.5 + side * m_step;
                            p[b] = at[b] - 0.5 + kCorner[k][0] * m_step;
                            p[c] = at[c] - 0.5 + kCorner[k][1] * m_step;
                            v[k] = static_cast<uint32_t>(mesh.vertices.size());
                            mesh.vertices.push_back(transform.Apply(p[0], p[1], p[2]));
                        }
                        AddQuad(mesh, v, (side == 0) != mirrored);
                    }
                }
            }
        }
    }

    static constexpr size_t kMaxTriangles = 12000000;

    uint32_t m_version = 0, m_flags = 0;
    float m_background = 0.0f;
    std::unordered_map<uint64_t, RootEntry> m_root;
    std::vector<Node> m_upper, m_lower;
    std::vector<Leaf> m_leaves;                                // first those of the file, then those made from tiles
    size_t m_fileLeaves = 0;
    std::vector<float> m_tileValues;                           // of the leaves that were tiles
    std::vector<float> m_values;                               // every m_step-th voxel along each axis
    std::vector<uint8_t> m_work;
    int m_step = 1, m_side = 8;
    float m_low = std::numeric_limits<float>::max(), m_high = std::numeric_limits<float>::lowest();
    double m_sum = 0.0;
    size_t m_count = 0;
};

// The name without the number that keeps names in a file apart
inline std::string PlainName(const std::string& name) { return name.substr(0, name.find('\x1e')); }

// Which grid to show first: surfaces, then the density of smoke, then other plain numbers, then the rest
inline int Rank(const Grid& g) {
    if (g.IsLevelSet()) return 0;
    const std::string name = ::Explorer2::PathUtils::ToLowerAscii(PlainName(g.head.name));
    if (g.IsScalar()) return name == "density" ? 1 : g.head.gridClass == "fog volume" ? 2 : 3;
    return 4;
}

} // namespace VdbDetail

inline bool ParseOpenVdbVolumeFile(const uint8_t* data, size_t size, LoadedMesh3D& mesh) {
    using namespace VdbDetail;
    static constexpr uint8_t kMagic[8] = { 0x20, 'B', 'D', 'V', 0, 0, 0, 0 };
    if (!data || size < 64 || std::memcmp(data, kMagic, 8) != 0) return false;
    Cursor in{ data, size, 8 };
    uint32_t version = 0, major = 0, minor = 0, flags = 3, count = 0;
    if (!in.U32(version) || !in.U32(major) || !in.U32(minor) || version < 221 || version >= 300) return false;
    const uint8_t* offsets = in.Take(1);
    if (!offsets) return false;
    if (version < 222) {                                       // later each grid says how it is packed
        const uint8_t* zipped = in.Take(1);
        if (!zipped) return false;
        flags = *zipped != 0 ? 1u : 0u;
    }
    if (!in.Take(36) || !ReadMetadata(in, nullptr) || !in.U32(count) || count == 0 || count > 65536) return false;

    const auto readHeader = [&](GridHeader& h) {
        const uint8_t* places = nullptr;
        if (!in.Text(h.name) || !in.Text(h.type) || !in.Text(h.parent) || (places = in.Take(24)) == nullptr) return false;
        h.gridPos = ::Explorer2::ByteIO::RdI64LE(places);
        h.blockPos = ::Explorer2::ByteIO::RdI64LE(places + 8);
        h.endPos = ::Explorer2::ByteIO::RdI64LE(places + 16);
        constexpr std::string_view kHalf = "_HalfFloat";
        if (h.type.size() > kHalf.size() && h.type.compare(h.type.size() - kHalf.size(), kHalf.size(), kHalf) == 0) {
            h.half = true;
            h.type.resize(h.type.size() - kHalf.size());
        }
        return true;
    };
    const auto placeOk = [&](int64_t p) { return p > 0 && static_cast<uint64_t>(p) <= size; };

    // The surfaces of all level sets are shown together, of other grids only the best one
    std::string shown;
    int best = 5;
    uint64_t bestVoxels = 0;
    for (uint32_t i = 0; i < count; ++i) {
        Grid grid;
        if (!readHeader(grid.head)) break;
        const bool known = FindValueType(grid.head.type, grid.head.value);
        const bool seekable = *offsets != 0 && placeOk(grid.head.gridPos) && placeOk(grid.head.endPos);
        if (seekable) in.pos = static_cast<size_t>(grid.head.gridPos);
        bool ok = known && grid.ReadTopology(in, version, flags);
        const int rank = Rank(grid);
        const bool wanted = ok && grid.head.parent.empty() && grid.activeVoxels > 0 &&
                            (rank < best || (rank == best && (rank == 0 || grid.activeVoxels > bestVoxels)));
        if (ok && seekable && placeOk(grid.head.blockPos)) in.pos = static_cast<size_t>(grid.head.blockPos);
        const size_t voxelsAt = in.pos;
        if (ok && (wanted || !seekable)) ok = grid.ReadVoxels(in, wanted);
        if (wanted && ok) {
            if (rank != 0 || best != 0) {
                mesh.vertices.clear();
                mesh.tris.clear();
                shown.clear();
            }
            grid.Build(mesh);
            best = rank;
            bestVoxels = grid.activeVoxels;
            shown += (shown.empty() ? "" : ", ") + PlainName(grid.head.name);
        }
        if (seekable) {
            in.pos = static_cast<size_t>(grid.head.endPos);
        } else if (wanted && ok && !grid.IsScalar()) {         // the voxels were not needed, but the next grid is behind them
            in.pos = voxelsAt;
            ok = grid.ReadVoxels(in, false);
        }
        if (!ok && !seekable) break;
    }
    if (mesh.vertices.empty() || mesh.tris.empty()) return false;
    mesh.formatName = L"OpenVDB Sparse Volume (.vdb";
    if (!shown.empty() && shown.size() < 80) mesh.formatName += L", " + ::Explorer2::PathUtils::Utf8ToWide(shown);
    if (count > 1) mesh.formatName += L", " + std::to_wstring(count) + L" grids";
    mesh.formatName += L")";
    return true;
}

} // namespace Formats
