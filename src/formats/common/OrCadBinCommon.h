#pragma once
// OrCadBinCommon.h — OrCAD Capture binary streams: prefixes, primitives, library parts and cached symbols
// Part of EdaFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailOrCadBin {

inline uint16_t RdU16(const uint8_t* p) noexcept { return ::Explorer2::ByteIO::RdU16LE(p); }
inline int16_t RdI16(const uint8_t* p) noexcept { return ::Explorer2::ByteIO::RdI16LE(p); }
inline uint32_t RdU32(const uint8_t* p) noexcept { return ::Explorer2::ByteIO::RdU32LE(p); }
inline int32_t RdI32(const uint8_t* p) noexcept { return ::Explorer2::ByteIO::RdI32LE(p); }

inline std::string UpperKey(std::string_view sv) {
    std::string r;
    r.reserve(sv.size());
    for (unsigned char c : sv) {
        if (c == 0) break;
        r.push_back(static_cast<char>(std::toupper(c)));
    }
    while (!r.empty() && (r.back() == ' ' || r.back() == '\t')) r.pop_back();
    return r;
}

inline std::string StripNormalSuffix(const std::string& upperName) {
    size_t dot = upperName.find(".NORMAL");
    if (dot != std::string::npos) return upperName.substr(0, dot);
    dot = upperName.find(".CONVERT");
    if (dot != std::string::npos) return upperName.substr(0, dot);
    return upperName;
}

inline bool ReadStrLenZero(const uint8_t* buf, size_t n, size_t& pos, std::string& outStr) {
    outStr.clear();
    if (pos + 3 > n) return false;
    uint16_t slen = RdU16(buf + pos);
    if (slen > 2048 || pos + 2 + static_cast<size_t>(slen) + 1 > n) return false;
    if (buf[pos + 2 + slen] != 0) return false;
    for (uint16_t i = 0; i < slen; ++i) {
        uint8_t c = buf[pos + 2 + i];
        if (c == 0) return false;
        if (c >= 32 || c == '\t') outStr.push_back(static_cast<char>(c));
    }
    pos += 2 + static_cast<size_t>(slen) + 1;
    return true;
}

inline void SkipOptionalPreamble(const uint8_t* buf, size_t n, size_t& pos, size_t limitOff) {
    const size_t lim = std::min(n, limitOff);
    if (pos + 8 <= lim &&
        buf[pos + 0] == 0xFFu && buf[pos + 1] == 0xE4u &&
        buf[pos + 2] == 0x5Cu && buf[pos + 3] == 0x39u)
    {
        uint32_t dlen = RdU32(buf + pos + 4);
        if (pos + 8 + static_cast<size_t>(dlen) <= lim) {
            pos += 8 + static_cast<size_t>(dlen);
        }
    }
}

struct OrCadPrefixInfo {
    uint8_t typeId = 0;
    size_t outerStop = 0;
    std::vector<size_t> checkpoints;
    std::vector<std::pair<uint32_t, uint32_t>> propNameValIdx;
};

inline bool ReadOrCadPrefixChain(const uint8_t* buf, size_t n, size_t& pos, size_t parentLimit, OrCadPrefixInfo& outInfo) {
    const size_t lim = std::min(n, parentLimit);
    if (pos + 3 > lim) return false;
    const uint8_t firstType = buf[pos];
    if (firstType == 0 || firstType > 110) return false;

    for (size_t k = 10; k >= 1; --k) {
        size_t p = pos;
        bool ok = true;
        std::vector<size_t> stops;
        stops.reserve(k);

        for (size_t i = 0; i + 1 < k; ++i) {
            if (lim - p < 9 || buf[p] != firstType) { ok = false; break; }
            uint32_t relSz = RdU32(buf + p + 1);
            if (relSz > lim - p - 9u) { ok = false; break; }
            size_t stopOff = p + 9 + static_cast<size_t>(relSz);
            if (!stops.empty() && stopOff > stops.front()) { ok = false; break; }
            stops.push_back(stopOff);
            p += 9;
        }
        if (!ok) continue;

        if (p + 3 > lim || buf[p] != firstType) continue;
        int16_t propCnt = RdI16(buf + p + 1);
        if (propCnt < -1 || propCnt > 512) continue;
        size_t afterShort = p + 3 + (propCnt > 0 ? static_cast<size_t>(propCnt) * 8u : 0u);
        if (afterShort > lim) continue;
        if (!stops.empty()) {
            bool withinAll = true;
            for (size_t st : stops) {
                if (afterShort > st) { withinAll = false; break; }
            }
            if (!withinAll) continue;
        }

        outInfo = OrCadPrefixInfo{};
        outInfo.typeId = firstType;
        outInfo.checkpoints = std::move(stops);
        outInfo.outerStop = outInfo.checkpoints.empty() ? lim : outInfo.checkpoints.front();
        if (propCnt > 0) {
            outInfo.propNameValIdx.reserve(static_cast<size_t>(propCnt));
            for (int16_t pi = 0; pi < propCnt; ++pi) {
                size_t mp = p + 3 + static_cast<size_t>(pi) * 8u;
                outInfo.propNameValIdx.emplace_back(RdU32(buf + mp), RdU32(buf + mp + 4));
            }
        }
        pos = afterShort;
        SkipOptionalPreamble(buf, n, pos, outInfo.outerStop);
        return true;
    }
    return false;
}

inline bool SkipOrCadStructure(const uint8_t* buf, size_t n, size_t& pos, size_t parentLimit) {
    OrCadPrefixInfo pfx;
    if (!ReadOrCadPrefixChain(buf, n, pos, parentLimit, pfx)) return false;
    if (pfx.checkpoints.empty()) return false;
    pos = pfx.outerStop;
    return true;
}

struct SymLineSeg { float x1, y1, x2, y2; };
struct SymCircle  { float cx, cy, r; };
struct SymPinDef  { float startX, startY, hotX, hotY; std::string name; uint16_t shape = 0; };

struct OrCadCachedSym {
    std::string name;
    std::vector<SymLineSeg> segs;
    std::vector<SymCircle> circles;
    std::vector<SymPinDef> pins;
    float minX = 0.0f, minY = 0.0f, maxX = 0.0f, maxY = 0.0f;

    void RecomputeBounds() {
        minX = 1e9f; minY = 1e9f; maxX = -1e9f; maxY = -1e9f;
        auto acc = [&](float x, float y) {
            minX = std::min(minX, x); maxX = std::max(maxX, x);
            minY = std::min(minY, y); maxY = std::max(maxY, y);
        };
        for (const auto& s : segs) { acc(s.x1, s.y1); acc(s.x2, s.y2); }
        for (const auto& c : circles) { acc(c.cx - c.r, c.cy - c.r); acc(c.cx + c.r, c.cy + c.r); }
        for (const auto& p : pins) { acc(p.startX, p.startY); acc(p.hotX, p.hotY); }
        if (minX > maxX) { minX = 0.0f; minY = 0.0f; maxX = 20.0f; maxY = 20.0f; }
    }
};

inline bool IsKnownPrimByte(uint8_t p) noexcept {
    return (p >= 40 && p <= 48) || p == 87;
}

inline bool ParseOrCadPrimitive(const uint8_t* buf, size_t n, size_t& pos, size_t limitOff,
                                OrCadCachedSym& sym, std::vector<std::pair<std::pair<float, float>, std::string>>* outTexts = nullptr)
{
    const size_t lim = std::min(n, limitOff);
    if (pos + 2 > lim) return false;
    uint8_t p0 = buf[pos];
    uint8_t p1 = buf[pos + 1];
    uint8_t primType = 0;
    if (p0 == 48) {
        primType = 48;
        pos += 1;
    } else if (p0 == p1 && IsKnownPrimByte(p0)) {
        primType = p0;
        pos += 2;
    } else if (IsKnownPrimByte(p0) && pos + 5 <= lim && RdU32(buf + pos + 1) >= 16 && RdU32(buf + pos + 1) <= 4096) {
        primType = p0;
        pos += 1;
    } else {
        return false;
    }

    if (primType == 48) {
        if (lim - pos < 8) return false;
        uint32_t blen = RdU32(buf + pos);
        if (blen < 8 || blen > lim - pos) return false;
        pos += blen;
        SkipOptionalPreamble(buf, n, pos, lim);
        return true;
    }

    if (lim - pos < 8) return false;
    const size_t startOff = pos;
    const uint64_t byteLen64 = static_cast<uint64_t>(RdU32(buf + pos)) + (primType == 46 ? 8ULL : 0ULL);
    if (byteLen64 < 12ULL || byteLen64 > lim - startOff) return false;
    const uint32_t byteLen = static_cast<uint32_t>(byteLen64);

    if (primType == 40 && byteLen >= 24) {
        float x1 = static_cast<float>(RdI32(buf + startOff + 8));
        float y1 = static_cast<float>(RdI32(buf + startOff + 12));
        float x2 = static_cast<float>(RdI32(buf + startOff + 16));
        float y2 = static_cast<float>(RdI32(buf + startOff + 20));
        sym.segs.push_back({ x1, y1, x2, y1 });
        sym.segs.push_back({ x2, y1, x2, y2 });
        sym.segs.push_back({ x2, y2, x1, y2 });
        sym.segs.push_back({ x1, y2, x1, y1 });
    } else if (primType == 41 && byteLen >= 24) {
        float x1 = static_cast<float>(RdI32(buf + startOff + 8));
        float y1 = static_cast<float>(RdI32(buf + startOff + 12));
        float x2 = static_cast<float>(RdI32(buf + startOff + 16));
        float y2 = static_cast<float>(RdI32(buf + startOff + 20));
        sym.segs.push_back({ x1, y1, x2, y2 });
    } else if (primType == 42 && byteLen >= 40) {
        float x1 = static_cast<float>(RdI32(buf + startOff + 8));
        float y1 = static_cast<float>(RdI32(buf + startOff + 12));
        float x2 = static_cast<float>(RdI32(buf + startOff + 16));
        float y2 = static_cast<float>(RdI32(buf + startOff + 20));
        float sx = static_cast<float>(RdI32(buf + startOff + 24));
        float sy = static_cast<float>(RdI32(buf + startOff + 28));
        float ex = static_cast<float>(RdI32(buf + startOff + 32));
        float ey = static_cast<float>(RdI32(buf + startOff + 36));
        float cx = (x1 + x2) * 0.5f, cy = (y1 + y2) * 0.5f;
        float rx = std::max(0.5f, std::fabs(x2 - x1) * 0.5f);
        float ry = std::max(0.5f, std::fabs(y2 - y1) * 0.5f);
        float a0 = std::atan2(sy - cy, sx - cx);
        float a1 = std::atan2(ey - cy, ex - cx);
        float sw = a1 - a0;
        if (sw <= 0.0f) sw += 6.2831853f;
        if (sw > 6.20f) {
            sym.circles.push_back({ cx, cy, (rx + ry) * 0.5f });
        } else {
            const int steps = 14;
            float px = cx + rx * std::cos(a0), py = cy + ry * std::sin(a0);
            for (int s = 1; s <= steps; ++s) {
                float ang = a0 + sw * (static_cast<float>(s) / static_cast<float>(steps));
                float nx = cx + rx * std::cos(ang), ny = cy + ry * std::sin(ang);
                sym.segs.push_back({ px, py, nx, ny });
                px = nx; py = ny;
            }
        }
    } else if (primType == 43 && byteLen >= 24) {
        float x1 = static_cast<float>(RdI32(buf + startOff + 8));
        float y1 = static_cast<float>(RdI32(buf + startOff + 12));
        float x2 = static_cast<float>(RdI32(buf + startOff + 16));
        float y2 = static_cast<float>(RdI32(buf + startOff + 20));
        float cx = (x1 + x2) * 0.5f, cy = (y1 + y2) * 0.5f;
        float rx = std::fabs(x2 - x1) * 0.5f, ry = std::fabs(y2 - y1) * 0.5f;
        if (std::fabs(rx - ry) < 0.5f && rx > 0.2f) {
            sym.circles.push_back({ cx, cy, rx });
        } else if (rx > 0.2f && ry > 0.2f) {
            float px = cx + rx, py = cy;
            for (int s = 1; s <= 20; ++s) {
                float ang = 6.2831853f * (static_cast<float>(s) / 20.0f);
                float nx = cx + rx * std::cos(ang), ny = cy + ry * std::sin(ang);
                sym.segs.push_back({ px, py, nx, ny });
                px = nx; py = ny;
            }
        }
    } else if ((primType == 44 || primType == 45 || primType == 87) && byteLen >= 14) {
        for (size_t hdrSz : { size_t(8), size_t(16), size_t(24) }) {
            if (hdrSz + 2 <= byteLen) {
                uint16_t nPts = RdU16(buf + startOff + hdrSz);
                size_t ptsEnd = hdrSz + 2 + static_cast<size_t>(nPts) * 4u;
                if (nPts >= 2 && nPts <= 512 && ptsEnd <= byteLen && byteLen - ptsEnd <= 8) {
                    std::vector<std::pair<float, float>> pts;
                    pts.reserve(nPts);
                    for (uint16_t i = 0; i < nPts; ++i) {
                        size_t po = startOff + hdrSz + 2 + static_cast<size_t>(i) * 4u;
                        float py = static_cast<float>(RdI16(buf + po + 0));
                        float px = static_cast<float>(RdI16(buf + po + 2));
                        pts.emplace_back(px, py);
                    }
                    for (size_t i = 0; i + 1 < pts.size(); ++i) {
                        sym.segs.push_back({ pts[i].first, pts[i].second, pts[i + 1].first, pts[i + 1].second });
                    }
                    if (primType == 44 && pts.size() >= 3) {
                        sym.segs.push_back({ pts.back().first, pts.back().second, pts.front().first, pts.front().second });
                    }
                    break;
                }
            }
        }
    } else if (primType == 46 && byteLen >= 36) {
        float tx = static_cast<float>(RdI32(buf + startOff + 8));
        float ty = static_cast<float>(RdI32(buf + startOff + 12));
        size_t sp = startOff + 36;
        std::string txt;
        if (outTexts && ReadStrLenZero(buf, startOff + byteLen, sp, txt) && !txt.empty()) {
            outTexts->push_back({ { tx, ty }, txt });
        }
    }

    pos = startOff + byteLen;
    SkipOptionalPreamble(buf, n, pos, lim);
    return true;
}

inline bool ParseOrCadLibraryPart(const uint8_t* buf, size_t n, size_t& pos, size_t limitOff, OrCadCachedSym& outSym) {
    OrCadPrefixInfo pfx;
    if (!ReadOrCadPrefixChain(buf, n, pos, limitOff, pfx) || pfx.typeId != 24 || pfx.checkpoints.empty()) {
        return false;
    }

    std::string symName, srcLib;
    if (!ReadStrLenZero(buf, n, pos, symName) || !ReadStrLenZero(buf, n, pos, srcLib)) {
        pos = pfx.outerStop;
        return false;
    }
    outSym = OrCadCachedSym{};
    outSym.name = symName;

    size_t primStop = pfx.outerStop;
    for (auto it = pfx.checkpoints.rbegin(); it != pfx.checkpoints.rend(); ++it) {
        if (*it > pos + 6 && *it < pfx.outerStop) {
            primStop = *it;
            break;
        }
    }

    if (pos + 6 <= pfx.outerStop) {
        pos += 4;
        uint16_t nPrims = RdU16(buf + pos);
        pos += 2;
        for (uint16_t i = 0; i < nPrims && pos < primStop; ++i) {
            if (!ParseOrCadPrimitive(buf, n, pos, primStop, outSym, nullptr)) {
                break;
            }
            if (i + 1 < nPrims) {
                for (int d = 0; d < 64 && pos + 2 <= primStop; ++d) {
                    if ((buf[pos] == buf[pos + 1] && IsKnownPrimByte(buf[pos])) || buf[pos] == 48) break;
                    ++pos;
                }
            }
        }
    }

    if (primStop < pfx.outerStop && pos <= primStop) {
        pos = primStop;
    }
    if (pos + 2 <= pfx.outerStop) {
        uint16_t nPins = RdU16(buf + pos);
        pos += 2;
        for (uint16_t i = 0; i < nPins && pos < pfx.outerStop && i < 1024; ++i) {
            if (buf[pos] == 0x00u) {
                ++pos;
                continue;
            }
            OrCadPrefixInfo pinPfx;
            if (!ReadOrCadPrefixChain(buf, n, pos, pfx.outerStop, pinPfx) ||
                (pinPfx.typeId != 26 && pinPfx.typeId != 27))
            {
                break;
            }
            std::string pinNm;
            if (ReadStrLenZero(buf, n, pos, pinNm) && pos + 18 <= pinPfx.outerStop) {
                SymPinDef pd;
                pd.name = pinNm;
                pd.startX = static_cast<float>(RdI32(buf + pos + 0));
                pd.startY = static_cast<float>(RdI32(buf + pos + 4));
                pd.hotX   = static_cast<float>(RdI32(buf + pos + 8));
                pd.hotY   = static_cast<float>(RdI32(buf + pos + 12));
                pd.shape  = RdU16(buf + pos + 16);
                outSym.pins.push_back(std::move(pd));
            }
            pos = pinPfx.outerStop;
        }
    }

    outSym.RecomputeBounds();
    pos = pfx.outerStop;
    return !outSym.segs.empty() || !outSym.circles.empty() || !outSym.pins.empty();
}

inline bool ParseOrCadSthInPages0(const uint8_t* buf, size_t n, size_t& pos, size_t limitOff,
                                  OrCadCachedSym& outSym,
                                  std::vector<std::pair<std::pair<float, float>, std::string>>* outTexts = nullptr)
{
    OrCadPrefixInfo pfx;
    if (!ReadOrCadPrefixChain(buf, n, pos, limitOff, pfx) || pfx.typeId != 2 || pfx.checkpoints.empty()) {
        return false;
    }
    std::string nm, srcLib;
    if (ReadStrLenZero(buf, n, pos, nm) && ReadStrLenZero(buf, n, pos, srcLib) && pos + 6 <= pfx.outerStop) {
        outSym.name = nm;
        pos += 4;
        uint16_t nPrims = RdU16(buf + pos);
        pos += 2;
        for (uint16_t i = 0; i < nPrims && pos < pfx.outerStop; ++i) {
            if (!ParseOrCadPrimitive(buf, n, pos, pfx.outerStop, outSym, outTexts)) break;
            if (i + 1 < nPrims && pos + 10 <= pfx.outerStop &&
                !((buf[pos] == buf[pos + 1] && IsKnownPrimByte(buf[pos])) || buf[pos] == 48))
            {
                pos += 8;
            }
        }
    }
    outSym.RecomputeBounds();
    pos = pfx.outerStop;
    return !outSym.segs.empty() || !outSym.circles.empty() || (outTexts && !outTexts->empty());
}

inline bool ParseOrCadLibraryStream(const std::vector<uint8_t>& stm, std::vector<std::string>& outStrings) {
    if (stm.size() < 64) return false;
    std::string_view intro(reinterpret_cast<const char*>(stm.data()), std::min<size_t>(stm.size(), 32));
    if (intro.find("OrCAD Windows Design") == std::string_view::npos &&
        intro.find("OrCAD Windows Library") == std::string_view::npos)
    {
        return false;
    }

    const uint8_t* b = stm.data();
    const size_t n = stm.size();
    size_t pos = 32 + 16;
    if (pos + 2 > n) return true;
    uint16_t fontLen = RdU16(b + pos);
    pos += 2;
    if (fontLen == 0 || fontLen > 256) return true;
    size_t fontBytes = static_cast<size_t>(fontLen - 1) * 60u;
    if (pos + fontBytes + 2 > n) return true;
    pos += fontBytes;

    uint16_t someLen = RdU16(b + pos);
    pos += 2;
    if (someLen > 256 || pos + static_cast<size_t>(someLen) * 2u + 8u > n) return true;
    pos += static_cast<size_t>(someLen) * 2u + 8u;

    std::string dummy;
    for (int i = 0; i < 8; ++i) {
        if (!ReadStrLenZero(b, n, pos, dummy)) return true;
    }
    if (pos + 152 > n) return true;
    pos += 152;

    for (int mode = 0; mode < 2; ++mode) {
        size_t tp = pos;
        uint32_t cnt = 0;
        if (mode == 0) {
            if (tp + 4 > n) continue;
            cnt = RdU32(b + tp);
            tp += 4;
        } else {
            if (tp + 2 > n) continue;
            cnt = RdU16(b + tp);
            tp += 2;
        }
        if (cnt > 200000) continue;
        std::vector<std::string> candidate;
        candidate.reserve(std::min<size_t>(cnt, 8192));
        bool allOk = true;
        for (uint32_t i = 0; i < cnt; ++i) {
            std::string s;
            if (!ReadStrLenZero(b, n, tp, s)) { allOk = false; break; }
            candidate.push_back(std::move(s));
        }
        if (allOk && tp + 2 <= n) {
            outStrings = std::move(candidate);
            break;
        }
    }
    return true;
}

inline void CollectCachedLibraryParts(const std::vector<uint8_t>& stm, const std::string& fallbackKey,
                                      std::unordered_map<std::string, OrCadCachedSym>& symCache)
{
    const uint8_t* b = stm.data();
    const size_t n = stm.size();
    for (size_t i = 0; i + 16 < n; ++i) {
        if (b[i] != 24) continue;
        uint32_t rel = RdU32(b + i + 1);
        if (rel < 16 || i + 9 + static_cast<size_t>(rel) > n) continue;
        if (b[i + 9] != 24) continue;

        size_t p = i;
        OrCadCachedSym sym;
        if (ParseOrCadLibraryPart(b, n, p, n, sym) && p > i) {
            std::string kFull = UpperKey(sym.name);
            std::string kBase = StripNormalSuffix(kFull);
            if (!kFull.empty()) symCache[kFull] = sym;
            if (!kBase.empty() && symCache.find(kBase) == symCache.end()) symCache[kBase] = sym;
            if (!fallbackKey.empty()) {
                std::string kFb = UpperKey(fallbackKey);
                if (!kFb.empty() && symCache.find(kFb) == symCache.end()) symCache[kFb] = sym;
            }
            i = p - 1;
        }
    }
}

inline void StampOrCadSymToBoard(const OrCadCachedSym* sym, float px, float py, uint8_t rotIdx, bool mirror,
                                 float gridScale, EdaLayerId bodyLayer, ParsedEdaBoard& out, size_t& outPinCount)
{
    const float rotDeg = static_cast<float>(rotIdx & 3u) * 90.0f;
    const float rad = rotDeg * 3.14159265f / 180.0f;
    const float cs = std::cos(rad), sn = std::sin(rad);

    auto xf = [&](float lx, float ly, float& ox, float& oy) {
        float sx = lx * gridScale;
        float sy = ly * gridScale;
        if (mirror) sx = -sx;
        float rx = sx * cs - sy * sn;
        float ry = sx * sn + sy * cs;
        ox = px + rx;
        oy = py - ry;
    };

    if (sym && (!sym->segs.empty() || !sym->circles.empty() || !sym->pins.empty())) {
        for (const auto& sg : sym->segs) {
            float x1 = 0, y1 = 0, x2 = 0, y2 = 0;
            xf(sg.x1, sg.y1, x1, y1);
            xf(sg.x2, sg.y2, x2, y2);
            out.traces.push_back({ x1, y1, x2, y2, 0.24f, bodyLayer, 0 });
        }
        for (const auto& ci : sym->circles) {
            float cx = 0, cy = 0;
            xf(ci.cx, ci.cy, cx, cy);
            out.circles.push_back({ cx, cy, std::max(0.25f, ci.r * gridScale), 0.22f, false, bodyLayer });
        }
        for (const auto& pd : sym->pins) {
            float sx = 0, sy = 0, hx = 0, hy = 0;
            xf(pd.startX, pd.startY, sx, sy);
            xf(pd.hotX, pd.hotY, hx, hy);
            out.traces.push_back({ sx, sy, hx, hy, 0.22f, EdaLayerId::SchSymbol, 0 });
            EdaPadPrim pad{};
            pad.x = hx; pad.y = hy; pad.w = 0.60f; pad.h = 0.60f;
            pad.layer = EdaLayerId::SchSymbol;
            pad.pinName = PathUtils::Utf8ToWide(pd.name);
            out.pads.push_back(std::move(pad));
            ++outPinCount;
        }
    } else {
        float hw = 3.0f, hh = 2.2f;
        out.traces.push_back({ px - hw, py - hh, px + hw, py - hh, 0.24f, bodyLayer, 0 });
        out.traces.push_back({ px + hw, py - hh, px + hw, py + hh, 0.24f, bodyLayer, 0 });
        out.traces.push_back({ px + hw, py + hh, px - hw, py + hh, 0.24f, bodyLayer, 0 });
        out.traces.push_back({ px - hw, py + hh, px - hw, py - hh, 0.24f, bodyLayer, 0 });
    }
}

} // namespace DetailOrCadBin

} // namespace Formats
