#pragma once
// VtkNumbers.h - the number types of the Visualization Toolkit's files and the reading of their text.

namespace Formats {
namespace DetailVtk {

enum class VtkScalarKind : uint8_t {
    Invalid = 0,
    F32,
    F64,
    I8,
    U8,
    I16,
    U16,
    I32,
    U32,
    I64,
    U64
};

inline std::string ToLowerVtk(std::string_view sv) { return ::Explorer2::PathUtils::ToLowerAscii(sv); }

inline VtkScalarKind ParseVtkScalarKind(std::string_view raw) {
    std::string t = ToLowerVtk(raw);
    if (t == "float" || t == "vtktypefloat32") return VtkScalarKind::F32;
    if (t == "double" || t == "vtktypefloat64") return VtkScalarKind::F64;
    if (t == "int" || t == "vtktypeint32" || t == "long" || t == "vtkidtype") return VtkScalarKind::I32;
    if (t == "unsigned_int" || t == "vtktypeuint32" || t == "unsigned_long") return VtkScalarKind::U32;
    if (t == "vtktypeint64" || t == "long_long") return VtkScalarKind::I64;
    if (t == "vtktypeuint64" || t == "unsigned_long_long") return VtkScalarKind::U64;
    if (t == "short" || t == "vtktypeint16") return VtkScalarKind::I16;
    if (t == "unsigned_short" || t == "vtktypeuint16") return VtkScalarKind::U16;
    if (t == "char" || t == "signed_char" || t == "vtktypeint8") return VtkScalarKind::I8;
    if (t == "unsigned_char" || t == "uchar" || t == "vtktypeuint8" || t == "bit") return VtkScalarKind::U8;
    return VtkScalarKind::Invalid;
}

inline size_t VtkScalarByteSize(VtkScalarKind k) {
    switch (k) {
    case VtkScalarKind::I8:
    case VtkScalarKind::U8:  return 1;
    case VtkScalarKind::I16:
    case VtkScalarKind::U16: return 2;
    case VtkScalarKind::I32:
    case VtkScalarKind::U32:
    case VtkScalarKind::F32: return 4;
    case VtkScalarKind::I64:
    case VtkScalarKind::U64:
    case VtkScalarKind::F64: return 8;
    default:                 return 0;
    }
}

inline uint16_t RdBE16Vtk(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | static_cast<uint16_t>(p[1]));
}

inline uint32_t RdBE32Vtk(const uint8_t* p) { return ::Explorer2::ByteIO::RdU32BE(p); }

inline uint64_t RdBE64Vtk(const uint8_t* p) {
    return (static_cast<uint64_t>(RdBE32Vtk(p)) << 32) | static_cast<uint64_t>(RdBE32Vtk(p + 4));
}

inline double RdBinDoubleVtk(const uint8_t* p, VtkScalarKind k) {
    switch (k) {
    case VtkScalarKind::F32: {
        uint32_t u = RdBE32Vtk(p);
        float f = 0.0f; std::memcpy(&f, &u, 4);
        return static_cast<double>(f);
    }
    case VtkScalarKind::F64: {
        uint64_t u = RdBE64Vtk(p);
        double d = 0.0; std::memcpy(&d, &u, 8);
        return d;
    }
    case VtkScalarKind::I8: {
        int8_t v = 0; std::memcpy(&v, p, 1); return static_cast<double>(v);
    }
    case VtkScalarKind::U8:
        return static_cast<double>(p[0]);
    case VtkScalarKind::I16:
        return static_cast<double>(static_cast<int16_t>(RdBE16Vtk(p)));
    case VtkScalarKind::U16:
        return static_cast<double>(RdBE16Vtk(p));
    case VtkScalarKind::I32:
        return static_cast<double>(static_cast<int32_t>(RdBE32Vtk(p)));
    case VtkScalarKind::U32:
        return static_cast<double>(RdBE32Vtk(p));
    case VtkScalarKind::I64:
        return static_cast<double>(static_cast<int64_t>(RdBE64Vtk(p)));
    case VtkScalarKind::U64:
        return static_cast<double>(RdBE64Vtk(p));
    default:
        return 0.0;
    }
}

inline int64_t RdBinIntVtk(const uint8_t* p, VtkScalarKind k) {
    switch (k) {
    case VtkScalarKind::I8: { int8_t v = 0; std::memcpy(&v, p, 1); return v; }
    case VtkScalarKind::U8:  return p[0];
    case VtkScalarKind::I16: return static_cast<int16_t>(RdBE16Vtk(p));
    case VtkScalarKind::U16: return RdBE16Vtk(p);
    case VtkScalarKind::I32: return static_cast<int32_t>(RdBE32Vtk(p));
    case VtkScalarKind::U32: return RdBE32Vtk(p);
    case VtkScalarKind::I64: return static_cast<int64_t>(RdBE64Vtk(p));
    case VtkScalarKind::U64: return static_cast<int64_t>(RdBE64Vtk(p));
    case VtkScalarKind::F32:
    case VtkScalarKind::F64: return static_cast<int64_t>(std::llround(RdBinDoubleVtk(p, k)));
    default:                 return 0;
    }
}

inline void SkipWsVtk(const char*& cur, const char* end) {
    while (cur < end && (*cur == ' ' || *cur == '\t' || *cur == '\r' || *cur == '\n')) ++cur;
}

inline bool NextTokenVtk(const char*& cur, const char* end, std::string_view& out) {
    SkipWsVtk(cur, end);
    if (cur >= end) return false;
    const char* s = cur;
    while (cur < end && *cur != ' ' && *cur != '\t' && *cur != '\r' && *cur != '\n') ++cur;
    out = std::string_view(s, static_cast<size_t>(cur - s));
    return true;
}

inline bool NextDoubleAsciiVtk(const char*& cur, const char* end, double& out) {
    std::string_view tok;
    if (!NextTokenVtk(cur, end, tok) || tok.size() >= 64) return false;
    char buf[64];
    std::memcpy(buf, tok.data(), tok.size());
    buf[tok.size()] = '\0';
    char* next = nullptr;
    out = std::strtod(buf, &next);
    return next != buf;
}

inline bool NextIntAsciiVtk(const char*& cur, const char* end, int64_t& out) {
    std::string_view tok;
    if (!NextTokenVtk(cur, end, tok) || tok.size() >= 64) return false;
    auto [ptr, ec] = std::from_chars(tok.data(), tok.data() + tok.size(), out);
    if (ec == std::errc{} && ptr == tok.data() + tok.size()) return true;
    char buf[64];
    std::memcpy(buf, tok.data(), tok.size());
    buf[tok.size()] = '\0';
    char* next = nullptr;
    out = std::strtoll(buf, &next, 10);
    return next != buf;
}

inline bool ReadLineVtk(const char*& cur, const char* end, std::string_view& outLine) {
    if (cur >= end) return false;
    const char* nl = static_cast<const char*>(std::memchr(cur, '\n', static_cast<size_t>(end - cur)));
    const char* lineEnd = nl ? nl : end;
    size_t len = static_cast<size_t>(lineEnd - cur);
    if (len > 0 && cur[len - 1] == '\r') --len;
    outLine = std::string_view(cur, len);
    cur = nl ? (nl + 1) : end;
    return true;
}

inline void SplitLineTokensVtk(std::string_view line, std::vector<std::string_view>& out) {
    out.clear();
    const char* c = line.data();
    const char* e = c + line.size();
    std::string_view t;
    while (NextTokenVtk(c, e, t)) out.push_back(t);
}

inline bool ReadScalarArrayVtk(
    const char*& cur, const char* end, bool isBinary,
    size_t count, VtkScalarKind kind, std::vector<double>& out)
{
    if (kind == VtkScalarKind::Invalid) return false;
    if (count > 50000000u) return false;
    out.resize(count);
    if (isBinary) {
        size_t bsz = VtkScalarByteSize(kind);
        if (bsz == 0 || static_cast<uint64_t>(end - cur) < static_cast<uint64_t>(count) * bsz) return false;
        const uint8_t* bp = reinterpret_cast<const uint8_t*>(cur);
        for (size_t i = 0; i < count; ++i) {
            out[i] = RdBinDoubleVtk(bp + i * bsz, kind);
        }
        cur += count * bsz;
    } else {
        for (size_t i = 0; i < count; ++i) {
            if (!NextDoubleAsciiVtk(cur, end, out[i])) return false;
        }
    }
    return true;
}

inline bool ReadIntArrayVtk(
    const char*& cur, const char* end, bool isBinary,
    size_t count, VtkScalarKind kind, std::vector<int64_t>& out)
{
    if (kind == VtkScalarKind::Invalid || count > 50000000u) return false;
    out.resize(count);
    if (isBinary) {
        size_t bsz = VtkScalarByteSize(kind);
        if (bsz == 0 || static_cast<uint64_t>(end - cur) < static_cast<uint64_t>(count) * bsz) return false;
        const uint8_t* bp = reinterpret_cast<const uint8_t*>(cur);
        for (size_t i = 0; i < count; ++i) {
            out[i] = RdBinIntVtk(bp + i * bsz, kind);
        }
        cur += count * bsz;
    } else {
        for (size_t i = 0; i < count; ++i) {
            if (!NextIntAsciiVtk(cur, end, out[i])) return false;
        }
    }
    return true;
}

} // namespace DetailVtk
} // namespace Formats
