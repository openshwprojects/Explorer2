#pragma once
// RrdToolDatabase.h — Tobias Oetiker RRDtool Round Robin Database (.rrd — "RRD\0") Inspector

namespace Formats {

inline bool ParseRrdToolDatabase(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    // Magic "RRD\0" + version[5] ("0001\0".."0004\0") + float_cookie (8.642135E130 = 0x5B2F2B5454DF432B IEEE-754)
    if (raw.size() < 128u || std::memcmp(raw.data(), "RRD\0", 4) != 0) return false;
    if (raw[4] != '0' || raw[5] != '0' || raw[6] != '0' || raw[7] < '1' || raw[7] > '5' || raw[8] != 0u) {
        return false;
    }
    const std::string verStr(reinterpret_cast<const char*>(raw.data() + 4u), 4u);

    // Detect 32-bit (cookie @ +12, 4-byte unsigned long) vs 64-bit (cookie @ +16, 8-byte unsigned long) & LE/BE
    static constexpr uint64_t kRrdFloatCookieBits = 0x5B2F2B5454DF432BULL;
    size_t cookieOff = 0u;
    bool be = false;
    for (size_t cand : { size_t(16), size_t(12) }) {
        if (ByteIO::RdU64LE(raw.data() + cand) == kRrdFloatCookieBits) {
            cookieOff = cand; be = false; break;
        }
        if (ByteIO::RdU64BE(raw.data() + cand) == kRrdFloatCookieBits) {
            cookieOff = cand; be = true; break;
        }
    }
    if (cookieOff == 0u) return false;

    const bool is64Long = (cookieOff == 16u);
    const size_t ulW = is64Long ? 8u : 4u;
    auto rdUL = [&](size_t o) -> uint64_t {
        return is64Long ? ByteIO::RdU64(raw.data() + o, be) : ByteIO::RdU32(raw.data() + o, be);
    };

    const size_t statHdrEnd = cookieOff + 8u + 3u * ulW + 80u; // cookie(8) + ds_cnt + rra_cnt + pdp_step + unival[10](80)
    if (statHdrEnd > raw.size()) return false;

    const uint64_t dsCnt   = rdUL(cookieOff + 8u);
    const uint64_t rraCnt  = rdUL(cookieOff + 8u + ulW);
    const uint64_t pdpStep = rdUL(cookieOff + 8u + 2u * ulW);

    if (dsCnt == 0ULL || dsCnt > 4096ULL || rraCnt == 0ULL || rraCnt > 4096ULL || pdpStep == 0ULL) return false;

    // ds_def_t = ds_nam[20] + dst[20] + unival par[10] (80B) = 120 bytes
    // rra_def_t = cf_nam[20] + alignPad(4 on 64-bit, 0 on 32-bit) + row_cnt(ulW) + pdp_cnt(ulW) + unival par[10](80B)
    const size_t dsStride  = 120u;
    const size_t rraPad    = is64Long ? 4u : 0u;
    const size_t rraStride = 20u + rraPad + 2u * ulW + 80u;

    if (dsCnt * dsStride > raw.size() - statHdrEnd) return false;
    const size_t rraBase = statHdrEnd + static_cast<size_t>(dsCnt) * dsStride;
    if (rraCnt * rraStride > raw.size() - rraBase) return false;

    auto readFixedStr = [](const uint8_t* p, size_t maxN) -> std::wstring {
        size_t n = 0u;
        while (n < maxN && p[n] != 0u) ++n;
        return PathUtils::Utf8ToWide(std::string_view(reinterpret_cast<const char*>(p), n));
    };

    SpreadsheetSheet dsSh;
    dsSh.name = L"RRD_Data_Sources";
    dsSh.rows.push_back({ L"#", L"DS Name", L"Type (DST)", L"Min Heartbeat (s)", L"Min Value", L"Max Value" });
    for (size_t i = 0; i < static_cast<size_t>(dsCnt); ++i) {
        const uint8_t* dp = raw.data() + statHdrEnd + i * dsStride;
        const uint64_t hb = is64Long ? ByteIO::RdU64(dp + 40u, be) : ByteIO::RdU32(dp + 40u, be);
        const double minV = ByteIO::RdF64(dp + 48u, be);
        const double maxV = ByteIO::RdF64(dp + 56u, be);
        auto fmtBound = [](double v) -> std::wstring {
            if (!std::isfinite(v)) return L"U (unbounded)";
            wchar_t b[48]{};
            swprintf_s(b, L"%.6g", v);
            return b;
        };
        dsSh.rows.push_back({
            std::to_wstring(i + 1u),
            readFixedStr(dp, 20u),
            readFixedStr(dp + 20u, 20u),
            std::to_wstring(hb),
            fmtBound(minV),
            fmtBound(maxV)
        });
    }

    SpreadsheetSheet rraSh;
    rraSh.name = L"RRD_Archives";
    rraSh.rows.push_back({ L"#", L"Consolidation (CF)", L"Rows", L"Steps per Row", L"Span (s)", L"XFF" });
    for (size_t i = 0; i < static_cast<size_t>(rraCnt); ++i) {
        const size_t rraOff   = rraBase + i * rraStride;
        const uint8_t* rp     = raw.data() + rraOff;
        const uint64_t rows   = rdUL(rraOff + 20u + rraPad);
        const uint64_t pdpPer = rdUL(rraOff + 20u + rraPad + ulW);
        const double xff      = ByteIO::RdF64(rp + 20u + rraPad + 2u * ulW, be);
        wchar_t xffBuf[32]{};
        swprintf_s(xffBuf, L"%.3f", std::isfinite(xff) ? xff : 0.0);
        rraSh.rows.push_back({
            std::to_wstring(i + 1u),
            readFixedStr(rp, 20u),
            std::to_wstring(rows),
            std::to_wstring(pdpPer),
            std::to_wstring(rows * pdpPer * pdpStep),
            xffBuf
        });
    }

    FinalizeSheetCols(dsSh);
    FinalizeSheetCols(rraSh);
    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = L"RRDtool Round Robin Database (.rrd v" + PathUtils::Utf8ToWide(verStr) +
                      L", step=" + std::to_wstring(pdpStep) + L"s)";
    out.sheets.push_back(std::move(dsSh));
    out.sheets.push_back(std::move(rraSh));
    out.valid = true;
    return true;
}

} // namespace Formats
