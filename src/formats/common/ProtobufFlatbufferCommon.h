#pragma once
// ProtobufFlatbufferCommon.h — Protobuf and FlatBuffers readers and the tree-to-sheets view of the AI model and data inspectors
// Part of DocFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace AiDataDetail {

using ::Explorer2::ByteIO::RdU16LE;
using ::Explorer2::ByteIO::RdU16BE;
using ::Explorer2::ByteIO::RdI16LE;
using ::Explorer2::ByteIO::RdI16BE;
using ::Explorer2::ByteIO::RdU32LE;
using ::Explorer2::ByteIO::RdU32BE;
using ::Explorer2::ByteIO::RdI32LE;
using ::Explorer2::ByteIO::RdI32BE;
using ::Explorer2::ByteIO::RdU64LE;
using ::Explorer2::ByteIO::RdU64BE;
using ::Explorer2::ByteIO::RdI64LE;
using ::Explorer2::ByteIO::RdI64BE;
using ::Explorer2::ByteIO::RdF32LE;
using ::Explorer2::ByteIO::RdF32BE;
using ::Explorer2::ByteIO::RdF64LE;
using ::Explorer2::ByteIO::RdF64BE;

using ::Explorer2::ByteIO::HalfToFloat;

using ::Explorer2::ByteIO::BFloat16ToFloat;

inline std::wstring FmtDouble(double v) {
    if (std::isnan(v)) return L"NaN";
    if (std::isinf(v)) return v < 0 ? L"-Inf" : L"Inf";
    wchar_t buf[64] = {};
    double av = std::fabs(v);
    if (av == 0.0) return L"0";
    if (av >= 1e-4 && av < 1e9 && std::floor(v) == v) {
        swprintf_s(buf, L"%.0f", v);
    } else {
        swprintf_s(buf, L"%.6g", v);
    }
    return buf;
}

inline std::wstring CleanAsciiFixed(const uint8_t* p, size_t n) {
    size_t end = n;
    while (end > 0 && (p[end - 1] == 0 || p[end - 1] == ' ' || p[end - 1] == '\r' || p[end - 1] == '\n')) {
        --end;
    }
    std::string s;
    s.reserve(end);
    for (size_t i = 0; i < end; ++i) {
        if (p[i] == 0) break;
        s.push_back(p[i] >= 32 || p[i] == '\t' ? static_cast<char>(p[i]) : '?');
    }
    return PathUtils::Utf8ToWide(s);
}


// ============================================================================
// Minimal Protobuf Wire Reader (for .onnx and .orc)
// ============================================================================
struct PbReader {
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t pos = 0;

    PbReader(const uint8_t* d, size_t s) : data(d), size(s), pos(0) {}

    bool ReadVarint(uint64_t& out) {
        out = 0;
        int shift = 0;
        while (pos < size && shift < 70) {
            uint8_t b = data[pos++];
            out |= static_cast<uint64_t>(b & 0x7Fu) << shift;
            if ((b & 0x80u) == 0) return true;
            shift += 7;
        }
        return false;
    }

    bool ReadTag(uint32_t& fieldNum, uint8_t& wireType) {
        uint64_t tag = 0;
        if (!ReadVarint(tag) || tag == 0) return false;
        wireType = static_cast<uint8_t>(tag & 0x07u);
        fieldNum = static_cast<uint32_t>(tag >> 3);
        return fieldNum > 0;
    }

    bool ReadLengthDelimited(const uint8_t*& ptr, size_t& len) {
        uint64_t n = 0;
        if (!ReadVarint(n) || n > size - pos) return false;
        ptr = data + pos;
        len = static_cast<size_t>(n);
        pos += len;
        return true;
    }

    bool ReadString(std::string& out) {
        const uint8_t* p = nullptr;
        size_t n = 0;
        if (!ReadLengthDelimited(p, n)) return false;
        out.assign(reinterpret_cast<const char*>(p), n);
        return true;
    }

    bool SkipField(uint8_t wireType) {
        if (wireType == 0) {
            uint64_t v = 0;
            return ReadVarint(v);
        }
        if (wireType == 1) {
            if (pos + 8 > size) return false;
            pos += 8;
            return true;
        }
        if (wireType == 2) {
            const uint8_t* p = nullptr;
            size_t n = 0;
            return ReadLengthDelimited(p, n);
        }
        if (wireType == 5) {
            if (pos + 4 > size) return false;
            pos += 4;
            return true;
        }
        return false;
    }
};

// ============================================================================
// Minimal Bounds-Checked FlatBuffers Table Reader (for .tflite & .arrow/.feather)
// ============================================================================
struct FbTable {
    const uint8_t* buf = nullptr;
    size_t len = 0;
    size_t tablePos = 0;
    size_t vtablePos = 0;
    uint16_t vtableSize = 0;

    bool Init(const uint8_t* b, size_t l, size_t tPos) {
        buf = b;
        len = l;
        tablePos = tPos;
        if (!buf || tablePos + 4 > len) return false;
        int32_t vtRel = RdI32LE(buf + tablePos);
        int64_t vtAbs = static_cast<int64_t>(tablePos) - static_cast<int64_t>(vtRel);
        if (vtAbs < 0 || static_cast<size_t>(vtAbs) + 4 > len) return false;
        vtablePos = static_cast<size_t>(vtAbs);
        vtableSize = RdU16LE(buf + vtablePos);
        if (vtableSize < 4 || vtablePos + vtableSize > len) return false;
        return true;
    }

    size_t FieldPos(uint16_t slot) const {
        uint32_t vtOff = 4u + static_cast<uint32_t>(slot) * 2u;
        if (vtOff + 2 > vtableSize) return 0;
        uint16_t fieldRel = RdU16LE(buf + vtablePos + vtOff);
        if (fieldRel == 0 || tablePos + fieldRel > len) return 0;
        return tablePos + fieldRel;
    }

    uint8_t GetU8(uint16_t slot, uint8_t def = 0) const {
        size_t p = FieldPos(slot);
        return (p && p + 1 <= len) ? buf[p] : def;
    }
    int8_t GetI8(uint16_t slot, int8_t def = 0) const {
        return static_cast<int8_t>(GetU8(slot, static_cast<uint8_t>(def)));
    }
    uint16_t GetU16(uint16_t slot, uint16_t def = 0) const {
        size_t p = FieldPos(slot);
        return (p && p + 2 <= len) ? RdU16LE(buf + p) : def;
    }
    int16_t GetI16(uint16_t slot, int16_t def = 0) const {
        return static_cast<int16_t>(GetU16(slot, static_cast<uint16_t>(def)));
    }
    uint32_t GetU32(uint16_t slot, uint32_t def = 0) const {
        size_t p = FieldPos(slot);
        return (p && p + 4 <= len) ? RdU32LE(buf + p) : def;
    }
    int32_t GetI32(uint16_t slot, int32_t def = 0) const {
        return static_cast<int32_t>(GetU32(slot, static_cast<uint32_t>(def)));
    }
    uint64_t GetU64(uint16_t slot, uint64_t def = 0) const {
        size_t p = FieldPos(slot);
        return (p && p + 8 <= len) ? RdU64LE(buf + p) : def;
    }
    int64_t GetI64(uint16_t slot, int64_t def = 0) const {
        return static_cast<int64_t>(GetU64(slot, static_cast<uint64_t>(def)));
    }

    size_t IndirectPos(uint16_t slot) const {
        size_t p = FieldPos(slot);
        if (!p || p + 4 > len) return 0;
        uint32_t uoff = RdU32LE(buf + p);
        if (uoff == 0 || uoff > len - p) return 0;
        return p + uoff;
    }

    std::string GetString(uint16_t slot) const {
        size_t ip = IndirectPos(slot);
        if (!ip || ip + 4 > len) return {};
        uint32_t slen = RdU32LE(buf + ip);
        if (slen > len - (ip + 4)) return {};
        return std::string(reinterpret_cast<const char*>(buf + ip + 4), slen);
    }

    size_t GetVector(uint16_t slot, uint32_t& outCount) const {
        outCount = 0;
        size_t ip = IndirectPos(slot);
        if (!ip || ip + 4 > len) return 0;
        outCount = RdU32LE(buf + ip);
        return ip + 4;
    }

    bool GetTable(uint16_t slot, FbTable& out) const {
        size_t ip = IndirectPos(slot);
        if (!ip) return false;
        return out.Init(buf, len, ip);
    }
};

inline bool GetFbRootTable(const uint8_t* buf, size_t len, FbTable& out) {
    if (!buf || len < 8) return false;
    uint32_t rootOff = RdU32LE(buf);
    if (rootOff < 4 || rootOff + 4 > len) return false;
    return out.Init(buf, len, rootOff);
}


// ============================================================================
// 3. Shared Tree Node for CBOR (RFC 8949) & MessagePack
// ============================================================================
struct BinTreeNode {
    enum Kind { Null, Bool, UInt, Int, Float, Str, Bytes, Array, Map } kind = Null;
    std::wstring typeLabel;
    bool bval = false;
    uint64_t uval = 0;
    int64_t ival = 0;
    double fval = 0.0;
    std::string str;
    std::vector<uint8_t> bytes;
    std::vector<BinTreeNode> children;
    std::vector<std::pair<BinTreeNode, BinTreeNode>> entries;

    std::wstring ScalarSummary() const {
        switch (kind) {
            case Null:  return typeLabel == L"undefined" ? L"undefined" : L"null";
            case Bool:  return bval ? L"true" : L"false";
            case UInt:  return std::to_wstring(uval);
            case Int:   return std::to_wstring(ival);
            case Float: return FmtDouble(fval);
            case Str:   return PathUtils::Utf8ToWide(str);
            case Bytes: {
                std::wstring h = L"0x";
                size_t cap = std::min<size_t>(bytes.size(), 24);
                wchar_t b[8] = {};
                for (size_t i = 0; i < cap; ++i) {
                    swprintf_s(b, L"%02X", bytes[i]);
                    h += b;
                }
                if (bytes.size() > cap) h += L"... (" + std::to_wstring(bytes.size()) + L" B)";
                return h;
            }
            case Array: return L"[" + std::to_wstring(children.size()) + L" items]";
            case Map:   return L"{" + std::to_wstring(entries.size()) + L" keys}";
        }
        return L"";
    }
};

inline void FlattenBinTree(const BinTreeNode& node, const std::wstring& path, SpreadsheetSheet& sh, int depth = 0) {
    if (sh.rows.size() >= 600 || depth > 24) return;
    if (node.kind == BinTreeNode::Map) {
        if (node.entries.empty()) {
            sh.rows.push_back({ path.empty() ? L"(root)" : path, node.typeLabel, L"{}" });
            return;
        }
        for (const auto& kv : node.entries) {
            std::wstring k = kv.first.ScalarSummary();
            std::wstring sub = path.empty() ? k : (path + L"." + k);
            FlattenBinTree(kv.second, sub, sh, depth + 1);
            if (sh.rows.size() >= 600) break;
        }
    } else if (node.kind == BinTreeNode::Array) {
        if (node.children.empty()) {
            sh.rows.push_back({ path.empty() ? L"(root)" : path, node.typeLabel, L"[]" });
            return;
        }
        for (size_t i = 0; i < node.children.size(); ++i) {
            std::wstring sub = (path.empty() ? L"" : path) + L"[" + std::to_wstring(i) + L"]";
            FlattenBinTree(node.children[i], sub, sh, depth + 1);
            if (sh.rows.size() >= 600) break;
        }
    } else {
        sh.rows.push_back({ path.empty() ? L"(root)" : path, node.typeLabel, node.ScalarSummary() });
    }
}

inline void PopulateSheetsFromBinTree(
    const std::vector<BinTreeNode>& roots,
    const std::wstring& prefix,
    std::vector<SpreadsheetSheet>& outSheets)
{
    // Check if root is an array of maps or multiple top-level maps -> tabular sheet
    const std::vector<BinTreeNode>* mapList = nullptr;
    if (roots.size() == 1 && roots[0].kind == BinTreeNode::Array && !roots[0].children.empty() &&
        roots[0].children[0].kind == BinTreeNode::Map)
    {
        mapList = &roots[0].children;
    } else if (roots.size() > 1 && roots[0].kind == BinTreeNode::Map) {
        mapList = &roots;
    }

    if (mapList) {
        std::vector<std::wstring> cols;
        std::set<std::wstring> seen;
        for (const auto& item : *mapList) {
            if (item.kind != BinTreeNode::Map) continue;
            for (const auto& kv : item.entries) {
                std::wstring k = kv.first.ScalarSummary();
                if (seen.insert(k).second) cols.push_back(k);
                if (cols.size() >= 48) break;
            }
            if (cols.size() >= 48) break;
        }
        if (!cols.empty()) {
            SpreadsheetSheet tbl;
            tbl.name = prefix + L"_Table";
            tbl.rows.push_back(cols);
            size_t rcap = std::min<size_t>(mapList->size(), 500);
            for (size_t r = 0; r < rcap; ++r) {
                const auto& item = (*mapList)[r];
                if (item.kind != BinTreeNode::Map) continue;
                std::vector<std::wstring> row(cols.size());
                for (const auto& kv : item.entries) {
                    std::wstring k = kv.first.ScalarSummary();
                    auto it = std::find(cols.begin(), cols.end(), k);
                    if (it != cols.end()) {
                        row[static_cast<size_t>(it - cols.begin())] = kv.second.ScalarSummary();
                    }
                }
                tbl.rows.push_back(std::move(row));
            }
            FinalizeSheetCols(tbl);
            outSheets.push_back(std::move(tbl));
        }
    }

    SpreadsheetSheet flat;
    flat.name = prefix + L"_Fields";
    flat.rows.push_back({ L"Field Path", L"Wire Type", L"Decoded Value" });
    if (roots.size() == 1) {
        FlattenBinTree(roots[0], L"", flat, 0);
    } else {
        for (size_t i = 0; i < roots.size() && flat.rows.size() < 600; ++i) {
            FlattenBinTree(roots[i], L"[" + std::to_wstring(i) + L"]", flat, 0);
        }
    }
    FinalizeSheetCols(flat);
    outSheets.push_back(std::move(flat));
}

} // namespace AiDataDetail

} // namespace Formats
