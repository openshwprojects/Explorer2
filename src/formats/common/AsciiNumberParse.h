#pragma once
// AsciiNumberParse.h — Number parsing that does not depend on the locale
// Part of ImageFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailVectorAndRawImg {

// Locale-independent ASCII number helpers (immune to European ',' decimal locales)
inline bool ParseAsciiFloatToken(std::string_view tok, float& outVal) {
    if (tok.empty()) return false;
    size_t i = 0;
    double sign = 1.0;
    if (tok[i] == '-') { sign = -1.0; ++i; }
    else if (tok[i] == '+') { ++i; }
    if (i >= tok.size()) return false;

    double val = 0.0;
    bool hasDigits = false;
    while (i < tok.size() && tok[i] >= '0' && tok[i] <= '9') {
        val = val * 10.0 + static_cast<double>(tok[i] - '0');
        hasDigits = true;
        ++i;
    }
    if (i < tok.size() && tok[i] == '.') {
        ++i;
        double frac = 0.1;
        while (i < tok.size() && tok[i] >= '0' && tok[i] <= '9') {
            val += static_cast<double>(tok[i] - '0') * frac;
            frac *= 0.1;
            hasDigits = true;
            ++i;
        }
    }
    if (!hasDigits) return false;
    if (i < tok.size() && (tok[i] == 'e' || tok[i] == 'E')) {
        ++i;
        int expSign = 1;
        if (i < tok.size() && tok[i] == '-') { expSign = -1; ++i; }
        else if (i < tok.size() && tok[i] == '+') { ++i; }
        if (i >= tok.size() || tok[i] < '0' || tok[i] > '9') return false;
        int expVal = 0;
        while (i < tok.size() && tok[i] >= '0' && tok[i] <= '9') {
            if (expVal < 1000) expVal = expVal * 10 + (tok[i] - '0');
            ++i;
        }
        val *= std::pow(10.0, static_cast<double>(expSign * std::clamp(expVal, -300, 300)));
    }
    if (i != tok.size()) return false;
    outVal = static_cast<float>(sign * val);
    return true;
}

inline float ParseAsciiFloatOrZero(std::string_view tok) {
    float v = 0.0f;
    ParseAsciiFloatToken(tok, v);
    return v;
}

inline int32_t ParseAsciiIntOrZero(std::string_view tok) {
    size_t i = 0;
    while (i < tok.size() && (tok[i] == ' ' || tok[i] == '\t' || tok[i] == '\r' || tok[i] == '\n')) ++i;
    int64_t sign = 1;
    if (i < tok.size() && tok[i] == '-') { sign = -1; ++i; }
    else if (i < tok.size() && tok[i] == '+') { ++i; }
    int64_t val = 0;
    while (i < tok.size() && tok[i] >= '0' && tok[i] <= '9') {
        val = val * 10 + (tok[i] - '0');
        if (val > 0x7FFFFFFFll) break;
        ++i;
    }
    return static_cast<int32_t>(std::clamp<int64_t>(sign * val, -2147483647ll, 2147483647ll));
}

inline size_t ParseFloatsFromSv(std::string_view sv, float* outVals, size_t maxCount) {
    size_t n = 0;
    size_t i = 0;
    while (i < sv.size() && n < maxCount) {
        while (i < sv.size() && (sv[i] == ' ' || sv[i] == '\t' || sv[i] == '\r' || sv[i] == '\n')) ++i;
        size_t s = i;
        while (i < sv.size() && sv[i] != ' ' && sv[i] != '\t' && sv[i] != '\r' && sv[i] != '\n') ++i;
        if (i > s) {
            float v = 0.0f;
            if (!ParseAsciiFloatToken(sv.substr(s, i - s), v)) break;
            outVals[n++] = v;
        }
    }
    return n;
}

} // namespace DetailVectorAndRawImg
} // namespace Formats
