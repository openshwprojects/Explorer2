#pragma once
// GerberCoordField.h — A Gerber coordinate field with its format's digits and zero suppression
// Part of EdaFormatCommon.h, which includes it in order; not included on its own.

inline bool ParseGerberCoordField(
    std::string_view rawDigits,
    int intDigits,
    int decDigits,
    bool trailingZeroOmit,
    double unitToMm,
    float& outValMm)
{
    if (rawDigits.empty()) return false;
    bool neg = false;
    size_t pos = 0;
    if (rawDigits[pos] == '-' || rawDigits[pos] == '+') {
        neg = (rawDigits[pos] == '-');
        ++pos;
    }
    if (pos >= rawDigits.size()) return false;
    std::string_view numPart = rawDigits.substr(pos);
    if (numPart.find('.') != std::string_view::npos) {
        char buf[64] = {};
        size_t n = std::min<size_t>(rawDigits.size(), 63);
        std::memcpy(buf, rawDigits.data(), n);
        double v = std::strtod(buf, nullptr) * unitToMm;
        outValMm = static_cast<float>(v);
        return std::isfinite(outValMm);
    }
    for (char c : numPart) {
        if (c < '0' || c > '9') return false;
    }
    std::string digits(numPart);
    const int totalDigits = std::max(1, intDigits + decDigits);
    if (trailingZeroOmit && static_cast<int>(digits.size()) < totalDigits) {
        digits.append(static_cast<size_t>(totalDigits - static_cast<int>(digits.size())), '0');
    }
    double intVal = 0.0;
    for (char c : digits) {
        intVal = intVal * 10.0 + static_cast<double>(c - '0');
    }
    if (neg) intVal = -intVal;
    double scaled = intVal * std::pow(10.0, -decDigits) * unitToMm;
    outValMm = static_cast<float>(scaled);
    return std::isfinite(outValMm);
}
