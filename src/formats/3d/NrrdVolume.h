#pragma once
#include "../../ByteIO.h"
#include "../../ReaderTextUtils.h"
#include "../common/MarchingCubes.h"
#include "../common/MeshBuild3D.h"
// NrrdVolume.h — Zero-dependency C++20 NRRD 3D Volumetric Dataset (.nrrd) + 256-case Marching Cubes reader.

namespace Formats {

namespace DetailNrrd {

using ::Explorer2::ByteIO::RdU16LE;
using ::Explorer2::ByteIO::RdI16LE;
using ::Explorer2::ByteIO::RdU32LE;
using ::Explorer2::ByteIO::RdI32LE;
using ::Explorer2::ByteIO::RdU64LE;
using ::Explorer2::ByteIO::RdF32LE;
using ::Explorer2::ByteIO::RdF64LE;
using ::Explorer2::ByteIO::RdU16BE;
using ::Explorer2::ByteIO::RdI16BE;
using ::Explorer2::ByteIO::RdU32BE;
using ::Explorer2::ByteIO::RdI32BE;
using ::Explorer2::ByteIO::RdU64BE;
using ::Explorer2::ByteIO::RdF32BE;
using ::Explorer2::ByteIO::RdF64BE;

using ::Explorer2::ReaderText::TrimSv;
inline std::string ToLowerStr(std::string_view s) { return ::Explorer2::ReaderText::ToLowerAscii(s); }
inline std::string ToUpperStr(std::string_view s) { return ::Explorer2::ReaderText::ToUpperAscii(s); }
using ::Explorer2::ReaderText::NextTokenSv;
using ::Explorer2::ReaderText::ParseFloatSv;
using ::Explorer2::ReaderText::ParseDoubleSv;
using ::Explorer2::ReaderText::ParseIntSv;
using ::Explorer2::ReaderText::IsSafeRelativeSubFile;

inline void ParseFloatsFromRowString(std::string_view s, std::vector<double>& outNums) {
    outNums.clear();
    for (size_t i = 0; i < s.size(); ) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '[' || s[i] == ']' || s[i] == '(' || s[i] == ')')) ++i;
        if (i >= s.size()) break;
        size_t j = i;
        while (j < s.size() && s[j] != ' ' && s[j] != '\t' && s[j] != '[' && s[j] != ']' && s[j] != '(' && s[j] != ')') ++j;
        double v = 0.0;
        if (ParseDoubleSv(s.substr(i, j - i), v)) outNums.push_back(v);
        i = j;
    }
}

enum class NrrdScalarType {
    Invalid, I8, U8, I16, U16, I32, U32, I64, U64, F32, F64
};

inline NrrdScalarType ParseNrrdType(std::string_view s) {
    std::string t = ToLowerStr(TrimSv(s));
    if (t == "signed char" || t == "int8" || t == "int8_t") return NrrdScalarType::I8;
    if (t == "uchar" || t == "unsigned char" || t == "uint8" || t == "uint8_t") return NrrdScalarType::U8;
    if (t == "short" || t == "short int" || t == "signed short" || t == "signed short int" || t == "int16" || t == "int16_t")
        return NrrdScalarType::I16;
    if (t == "ushort" || t == "unsigned short" || t == "unsigned short int" || t == "uint16" || t == "uint16_t")
        return NrrdScalarType::U16;
    if (t == "int" || t == "signed int" || t == "int32" || t == "int32_t") return NrrdScalarType::I32;
    if (t == "uint" || t == "unsigned int" || t == "uint32" || t == "uint32_t") return NrrdScalarType::U32;
    if (t == "longlong" || t == "long long" || t == "long long int" || t == "signed long long" ||
        t == "signed long long int" || t == "int64" || t == "int64_t")
        return NrrdScalarType::I64;
    if (t == "ulonglong" || t == "unsigned long long" || t == "unsigned long long int" || t == "uint64" || t == "uint64_t")
        return NrrdScalarType::U64;
    if (t == "float") return NrrdScalarType::F32;
    if (t == "double") return NrrdScalarType::F64;
    return NrrdScalarType::Invalid;
}

inline size_t NrrdScalarBytes(NrrdScalarType t) {
    switch (t) {
    case NrrdScalarType::I8:
    case NrrdScalarType::U8:  return 1u;
    case NrrdScalarType::I16:
    case NrrdScalarType::U16: return 2u;
    case NrrdScalarType::I32:
    case NrrdScalarType::U32:
    case NrrdScalarType::F32: return 4u;
    case NrrdScalarType::I64:
    case NrrdScalarType::U64:
    case NrrdScalarType::F64: return 8u;
    default: return 0u;
    }
}

inline double RdNrrdScalar(const uint8_t* p, NrrdScalarType t, bool isBE) {
    switch (t) {
    case NrrdScalarType::I8:  return static_cast<double>(static_cast<int8_t>(p[0]));
    case NrrdScalarType::U8:  return static_cast<double>(p[0]);
    case NrrdScalarType::I16: return static_cast<double>(isBE ? RdI16BE(p) : RdI16LE(p));
    case NrrdScalarType::U16: return static_cast<double>(isBE ? RdU16BE(p) : RdU16LE(p));
    case NrrdScalarType::I32: return static_cast<double>(isBE ? RdI32BE(p) : RdI32LE(p));
    case NrrdScalarType::U32: return static_cast<double>(isBE ? RdU32BE(p) : RdU32LE(p));
    case NrrdScalarType::I64:
        return static_cast<double>(static_cast<int64_t>(isBE ? RdU64BE(p) : RdU64LE(p)));
    case NrrdScalarType::U64:
        return static_cast<double>(isBE ? RdU64BE(p) : RdU64LE(p));
    case NrrdScalarType::F32: return static_cast<double>(isBE ? RdF32BE(p) : RdF32LE(p));
    case NrrdScalarType::F64: return isBE ? RdF64BE(p) : RdF64LE(p);
    default: return 0.0;
    }
}

} // namespace DetailNrrd

inline bool ParseNrrdVolumeMesh(
    const uint8_t* data,
    size_t size,
    const std::wstring& fullPath,
    LoadedMesh3D& mesh)
{
    using namespace DetailNrrd;
    if (!data || size < 24u || std::memcmp(data, "NRRD000", 7) != 0 || data[7] < '1' || data[7] > '8') {
        return false;
    }

    // Locate blank line (\n\n or \r\n\r\n) separating ASCII header from binary/encoded payload
    std::string_view fullSv(reinterpret_cast<const char*>(data), std::min<size_t>(size, 262144u));
    size_t hdrEnd = std::string_view::npos;
    size_t dataStart = 0u;
    for (size_t i = 8u; i + 1u < fullSv.size(); ++i) {
        if (fullSv[i] == '\n' && fullSv[i + 1u] == '\n') {
            hdrEnd = i;
            dataStart = i + 2u;
            break;
        }
        if (i + 3u < fullSv.size() && fullSv[i] == '\r' && fullSv[i + 1u] == '\n' &&
            fullSv[i + 2u] == '\r' && fullSv[i + 3u] == '\n')
        {
            hdrEnd = i;
            dataStart = i + 4u;
            break;
        }
    }
    if (hdrEnd == std::string_view::npos) hdrEnd = fullSv.size();

    NrrdScalarType scalarType = NrrdScalarType::Invalid;
    int dimension = 0;
    std::vector<size_t> sizes;
    bool isBE = false;
    std::string encoding = "raw";
    std::vector<double> spacings;
    double spaceDirs[3][3] = { {1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}, {0.0, 0.0, 1.0} };
    bool hasSpaceDirs = false;
    int64_t lineSkip = 0;
    int64_t byteSkip = 0;
    std::string detachedFile;

    std::string_view hdrSv = fullSv.substr(8u, hdrEnd - 8u);
    size_t hp = 0u;
    while (hp < hdrSv.size()) {
        size_t eol = hdrSv.find('\n', hp);
        if (eol == std::string_view::npos) eol = hdrSv.size();
        std::string_view ln = TrimSv(hdrSv.substr(hp, eol - hp));
        hp = eol + 1u;
        if (ln.empty() || ln.front() == '#') continue;

        size_t colon = ln.find(':');
        if (colon == std::string_view::npos) continue;
        if (colon + 1u < ln.size() && ln[colon + 1u] == '=') continue; // key:=value user metadata

        std::string key = ToLowerStr(TrimSv(ln.substr(0u, colon)));
        std::string_view val = TrimSv(ln.substr(colon + 1u));

        if (key == "type") {
            scalarType = ParseNrrdType(val);
        } else if (key == "dimension") {
            ParseIntSv(val, dimension);
        } else if (key == "sizes") {
            sizes.clear();
            std::string_view rem = val, tok;
            while (NextTokenSv(rem, tok)) {
                int s = 0;
                if (!ParseIntSv(tok, s) || s <= 0) return false;
                sizes.push_back(static_cast<size_t>(s));
            }
        } else if (key == "endian") {
            isBE = (ToLowerStr(val) == "big");
        } else if (key == "encoding") {
            encoding = ToLowerStr(val);
        } else if (key == "spacings") {
            spacings.clear();
            std::string_view rem = val, tok;
            while (NextTokenSv(rem, tok)) {
                double sp = 1.0;
                if (ParseDoubleSv(tok, sp) && std::fabs(sp) > 1e-6) spacings.push_back(std::fabs(sp));
                else spacings.push_back(0.0); // NaN / none on non-spatial axis
            }
        } else if (key == "space directions") {
            int spAxis = 0;
            size_t p = 0u;
            while (p < val.size() && spAxis < 3) {
                while (p < val.size() && (val[p] == ' ' || val[p] == '\t')) ++p;
                if (p >= val.size()) break;
                if (val[p] == '(') {
                    size_t cl = val.find(')', p + 1u);
                    if (cl == std::string_view::npos) break;
                    std::string vecStr(val.substr(p + 1u, cl - (p + 1u)));
                    for (char& c : vecStr) if (c == ',') c = ' ';
                    std::vector<double> comps;
                    ParseFloatsFromRowString(vecStr, comps);
                    if (comps.size() >= 3u) {
                        spaceDirs[spAxis][0] = comps[0];
                        spaceDirs[spAxis][1] = comps[1];
                        spaceDirs[spAxis][2] = comps[2];
                        hasSpaceDirs = true;
                        ++spAxis;
                    }
                    p = cl + 1u;
                } else {
                    // "none" on channel axis
                    while (p < val.size() && val[p] != ' ' && val[p] != '\t') ++p;
                }
            }
        } else if (key == "line skip" || key == "lineskip") {
            int ls = 0;
            if (ParseIntSv(val, ls) && ls >= 0) lineSkip = ls;
        } else if (key == "byte skip" || key == "byteskip") {
            int bs = 0;
            if (ParseIntSv(val, bs)) byteSkip = bs;
        } else if (key == "data file" || key == "datafile") {
            detachedFile.assign(val);
        }
    }

    if (scalarType == NrrdScalarType::Invalid || (dimension != 3 && dimension != 4) ||
        sizes.size() != static_cast<size_t>(dimension))
    {
        return false;
    }

    size_t nx = 0, ny = 0, nz = 0, nChan = 1u;
    bool chanFirst = true;
    int spatialStartAxis = 0;
    if (dimension == 3) {
        nx = sizes[0]; ny = sizes[1]; nz = sizes[2];
    } else {
        if (sizes[0] >= 1u && sizes[0] <= 4u && sizes[1] >= 2u && sizes[2] >= 2u && sizes[3] >= 2u) {
            nChan = sizes[0]; nx = sizes[1]; ny = sizes[2]; nz = sizes[3];
            chanFirst = true; spatialStartAxis = 1;
        } else if (sizes[3] >= 1u && sizes[3] <= 4u && sizes[0] >= 2u && sizes[1] >= 2u && sizes[2] >= 2u) {
            nx = sizes[0]; ny = sizes[1]; nz = sizes[2]; nChan = sizes[3];
            chanFirst = false; spatialStartAxis = 0;
        } else {
            return false;
        }
    }

    if (nx < 2u || ny < 2u || nz < 2u) return false;
    uint64_t totalVoxels = static_cast<uint64_t>(nx) * ny * nz;
    uint64_t totalScalars = totalVoxels * nChan;
    if (totalVoxels == 0ULL || totalScalars > 64ULL * 1024ULL * 1024ULL) return false;

    if (!hasSpaceDirs && spacings.size() >= static_cast<size_t>(spatialStartAxis + 3)) {
        for (int a = 0; a < 3; ++a) {
            double s = spacings[static_cast<size_t>(spatialStartAxis + a)];
            spaceDirs[a][0] = (a == 0) ? (s > 0.0 ? s : 1.0) : 0.0;
            spaceDirs[a][1] = (a == 1) ? (s > 0.0 ? s : 1.0) : 0.0;
            spaceDirs[a][2] = (a == 2) ? (s > 0.0 ? s : 1.0) : 0.0;
        }
    }

    // Resolve inline payload or detached companion file
    std::vector<uint8_t> extPayload;
    const uint8_t* payPtr = nullptr;
    size_t payLen = 0u;
    if (!detachedFile.empty()) {
        if (fullPath.empty() || !IsSafeRelativeSubFile(detachedFile)) return false;
        std::wstring baseDir = PathUtils::GetParentPath(fullPath);
#ifdef _WIN32
        const wchar_t sep = L'\\';
#else
        const wchar_t sep = L'/';
#endif
        std::wstring dPath = baseDir + sep + PathUtils::Utf8ToWide(detachedFile);
        if (!PathUtils::ReadFileBytes(dPath, 256 * 1024 * 1024, extPayload) || extPayload.empty()) return false;
        payPtr = extPayload.data();
        payLen = extPayload.size();
    } else {
        if (dataStart == 0u || dataStart >= size) return false;
        payPtr = data + dataStart;
        payLen = size - dataStart;
    }

    // Decompress if gz / gzip
    std::vector<uint8_t> gzDecoded;
    if (encoding == "gz" || encoding == "gzip") {
        // For uncompressed line/byte skip before gzip or inside gzip: NRRD spec applies line/byte skip inside decompressed stream,
        // unless lineSkip precedes gzip magic 1F 8B!
        size_t preOff = 0u;
        if (payLen >= 2u && !(payPtr[0] == 0x1Fu && payPtr[1] == 0x8Bu) && lineSkip > 0) {
            for (int64_t l = 0; l < lineSkip && preOff < payLen; ++l) {
                while (preOff < payLen && payPtr[preOff] != '\n') ++preOff;
                if (preOff < payLen) ++preOff;
            }
            lineSkip = 0;
        }
        size_t maxExpectedBytes = static_cast<size_t>(totalScalars) * NrrdScalarBytes(scalarType) + 65536u;
        maxExpectedBytes = std::min<size_t>(std::max<size_t>(maxExpectedBytes, 1024u * 1024u), 256u * 1024u * 1024u);
        if (!ZipDeflate::InflateGzip(payPtr + preOff, payLen - preOff, gzDecoded, maxExpectedBytes)) {
            if (!ZipDeflate::InflateZlib(payPtr + preOff, payLen - preOff, gzDecoded, maxExpectedBytes)) {
                return false;
            }
        }
        payPtr = gzDecoded.data();
        payLen = gzDecoded.size();
        encoding = "raw";
    }

    // Apply line skip & byte skip
    size_t curOff = 0u;
    for (int64_t l = 0; l < lineSkip && curOff < payLen; ++l) {
        while (curOff < payLen && payPtr[curOff] != '\n') ++curOff;
        if (curOff < payLen) ++curOff;
    }

    const size_t elemSz = NrrdScalarBytes(scalarType);
    const size_t needRawBytes = static_cast<size_t>(totalScalars) * elemSz;
    if (byteSkip == -1 && encoding == "raw") {
        if (payLen < needRawBytes) return false;
        curOff = payLen - needRawBytes;
    } else if (byteSkip > 0) {
        if (static_cast<size_t>(byteSkip) > payLen - curOff) return false;
        curOff += static_cast<size_t>(byteSkip);
    }

    const uint8_t* bodyPtr = payPtr + curOff;
    const size_t bodyLen   = payLen - curOff;

    // Decode scalar values
    std::vector<double> rawScalars;
    if (encoding == "raw") {
        if (bodyLen < needRawBytes) return false;
        rawScalars.resize(static_cast<size_t>(totalScalars));
        for (size_t i = 0; i < static_cast<size_t>(totalScalars); ++i) {
            rawScalars[i] = RdNrrdScalar(bodyPtr + i * elemSz, scalarType, isBE);
        }
    } else if (encoding == "ascii" || encoding == "txt" || encoding == "text") {
        rawScalars.reserve(static_cast<size_t>(totalScalars));
        std::string_view asv(reinterpret_cast<const char*>(bodyPtr), bodyLen);
        size_t ap = 0u;
        while (ap < asv.size() && rawScalars.size() < static_cast<size_t>(totalScalars)) {
            while (ap < asv.size() && (asv[ap] == ' ' || asv[ap] == '\t' || asv[ap] == '\r' || asv[ap] == '\n' || asv[ap] == ',')) ++ap;
            if (ap >= asv.size()) break;
            size_t ae = ap;
            while (ae < asv.size() && asv[ae] != ' ' && asv[ae] != '\t' && asv[ae] != '\r' && asv[ae] != '\n' && asv[ae] != ',') ++ae;
            double v = 0.0;
            if (!ParseDoubleSv(asv.substr(ap, ae - ap), v)) return false;
            rawScalars.push_back(v);
            ap = ae;
        }
        if (rawScalars.size() < static_cast<size_t>(totalScalars)) return false;
    } else if (encoding == "hex") {
        std::vector<uint8_t> hexBytes;
        hexBytes.reserve(needRawBytes);
        auto hexNibble = [](uint8_t c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
            if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
            return -1;
        };
        int hi = -1;
        for (size_t i = 0; i < bodyLen && hexBytes.size() < needRawBytes; ++i) {
            int nib = hexNibble(bodyPtr[i]);
            if (nib < 0) continue;
            if (hi < 0) { hi = nib; }
            else { hexBytes.push_back(static_cast<uint8_t>((hi << 4) | nib)); hi = -1; }
        }
        if (hexBytes.size() < needRawBytes) return false;
        rawScalars.resize(static_cast<size_t>(totalScalars));
        for (size_t i = 0; i < static_cast<size_t>(totalScalars); ++i) {
            rawScalars[i] = RdNrrdScalar(hexBytes.data() + i * elemSz, scalarType, isBE);
        }
    } else {
        return false;
    }

    // Collapse multi-channel if needed & downsample cleanly if grid exceeds 96^3
    size_t stepX = (nx + 95u) / 96u;
    size_t stepY = (ny + 95u) / 96u;
    size_t stepZ = (nz + 95u) / 96u;
    size_t dxN = (nx + stepX - 1u) / stepX;
    size_t dyN = (ny + stepY - 1u) / stepY;
    size_t dzN = (nz + stepZ - 1u) / stepZ;
    if (dxN < 2u || dyN < 2u || dzN < 2u) return false;

    double dsSpaceDirs[3][3] = {};
    for (int k = 0; k < 3; ++k) {
        dsSpaceDirs[0][k] = spaceDirs[0][k] * static_cast<double>(stepX);
        dsSpaceDirs[1][k] = spaceDirs[1][k] * static_cast<double>(stepY);
        dsSpaceDirs[2][k] = spaceDirs[2][k] * static_cast<double>(stepZ);
    }

    std::vector<float> scalarVol(dxN * dyN * dzN, 0.0f);
    double minVal = 1e300, maxVal = -1e300;
    for (size_t iz = 0; iz < dzN; ++iz) {
        size_t sz = std::min(iz * stepZ, nz - 1u);
        for (size_t iy = 0; iy < dyN; ++iy) {
            size_t sy = std::min(iy * stepY, ny - 1u);
            for (size_t ix = 0; ix < dxN; ++ix) {
                size_t sx = std::min(ix * stepX, nx - 1u);
                size_t voxIdx = (sz * ny + sy) * nx + sx;
                double v = 0.0;
                if (nChan == 1u) {
                    v = rawScalars[voxIdx];
                } else if (chanFirst) {
                    size_t useC = (nChan >= 3u) ? 3u : 1u;
                    for (size_t c = 0; c < useC; ++c) v += rawScalars[voxIdx * nChan + c];
                    v /= static_cast<double>(useC);
                } else {
                    size_t useC = (nChan >= 3u) ? 3u : 1u;
                    for (size_t c = 0; c < useC; ++c) v += rawScalars[c * static_cast<size_t>(totalVoxels) + voxIdx];
                    v /= static_cast<double>(useC);
                }
                if (std::isfinite(v)) {
                    minVal = std::min(minVal, v);
                    maxVal = std::max(maxVal, v);
                    scalarVol[(iz * dyN + iy) * dxN + ix] = static_cast<float>(v);
                }
            }
        }
    }

    if (!(maxVal > minVal + 1e-9)) return false;
    for (float& fv : scalarVol) {
        if (!std::isfinite(fv)) fv = static_cast<float>(minVal);
    }

    double iso = MarchingCubes::OtsuThreshold(scalarVol, minVal, maxVal);
    float bgVal = static_cast<float>(minVal - (maxVal - minVal) * 0.25);

    mesh.vertices.clear();
    mesh.tris.clear();
    const auto gridToWorld = [&](double gx, double gy, double gz) -> Vec3f {
        return { static_cast<float>(dsSpaceDirs[0][0] * gx + dsSpaceDirs[1][0] * gy + dsSpaceDirs[2][0] * gz),
                 static_cast<float>(dsSpaceDirs[0][1] * gx + dsSpaceDirs[1][1] * gy + dsSpaceDirs[2][1] * gz),
                 static_cast<float>(dsSpaceDirs[0][2] * gx + dsSpaceDirs[1][2] * gy + dsSpaceDirs[2][2] * gz) };
    };
    const auto& d = dsSpaceDirs;
    const bool mirrored = d[0][0] * (d[1][1] * d[2][2] - d[1][2] * d[2][1]) - d[0][1] * (d[1][0] * d[2][2] - d[1][2] * d[2][0]) + d[0][2] * (d[1][0] * d[2][1] - d[1][1] * d[2][0]) < 0.0;
    if (!MarchingCubes::Extract(scalarVol, dxN, dyN, dzN, static_cast<float>(iso), bgVal, gridToWorld, mirrored, mesh)) {
        return false;
    }

    mesh.formatName = L"NRRD 3D Volumetric Isosurface (.nrrd)";
    return true;
}

} // namespace Formats
