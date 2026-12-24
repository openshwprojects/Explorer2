#pragma once
// EdaBoardCommon.h — Text search, companion files, component classes and the bounds of a board
// Part of EdaFormatCommon.h, which includes it in order; not included on its own.

inline bool ContainsTextCI(std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty()) return true;
    if (haystack.size() < needle.size()) return false;
    const size_t limit = haystack.size() - needle.size();
    for (size_t i = 0u; i <= limit; ++i) {
        if (ReaderText::AsciiEqCI(haystack.substr(i, needle.size()), needle)) {
            return true;
        }
    }
    return false;
}

inline void ListCompanionFilesByExt(
    const std::wstring& filePathInDir,
    std::string_view extAsciiDot,
    size_t maxFiles,
    std::vector<std::wstring>& outPaths)
{
    outPaths.clear();
    if (filePathInDir.empty() || extAsciiDot.empty() || maxFiles == 0u) return;
    const size_t sep = filePathInDir.find_last_of(L"\\/");
    if (sep == std::wstring::npos) return;
    const std::wstring dir = filePathInDir.substr(0, sep);
#ifdef _WIN32
    WIN32_FIND_DATAW fd{};
    const std::wstring pattern = dir + L"\\*" + PathUtils::Utf8ToWide(extAsciiDot);
    HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) return;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            outPaths.push_back(dir + L"\\" + fd.cFileName);
            if (outPaths.size() >= maxFiles) break;
        }
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);
#else
    // NativePath turns '\' into '/' (callers and the self-tests build paths like "/tmp/x\name.sch"), as FindFirstFileW does
    const std::string dirUtf8 = Compat::NativePath(dir.c_str());
    DIR* dp = opendir(dirUtf8.c_str());
    if (!dp) return;
    while (struct dirent* ent = readdir(dp)) {
        std::string_view nm(ent->d_name);
        if (nm.size() > extAsciiDot.size() && ReaderText::EndsWithCI(nm, extAsciiDot)) {
            outPaths.push_back(dir + L"/" + PathUtils::Utf8ToWide(nm));
            if (outPaths.size() >= maxFiles) break;
        }
    }
    closedir(dp);
#endif
}

inline EdaPartCategory ClassifyComponent(const std::wstring& refDes, const std::wstring& fp, float& outW, float& outL, float& outH, int& outPins) {
    std::wstring r = PathUtils::ToUpper(refDes);
    std::wstring f = PathUtils::ToUpper(fp);

    // Default dimensions based on common footprint names
    if (f.find(L"0402") != std::wstring::npos) { outW = 1.0f; outL = 0.5f; outH = 0.45f; }
    else if (f.find(L"0603") != std::wstring::npos) { outW = 1.6f; outL = 0.85f; outH = 0.55f; }
    else if (f.find(L"0805") != std::wstring::npos) { outW = 2.0f; outL = 1.25f; outH = 0.65f; }
    else if (f.find(L"1206") != std::wstring::npos) { outW = 3.2f; outL = 1.6f; outH = 0.75f; }
    else if (f.find(L"SOT-23") != std::wstring::npos || f.find(L"SOT23") != std::wstring::npos) {
        outW = 2.9f; outL = 1.6f; outH = 1.1f; outPins = std::max(outPins, 3);
        return EdaPartCategory::TransistorSOT;
    } else if (f.find(L"SOIC") != std::wstring::npos || f.find(L"SOP") != std::wstring::npos ||
               f.find(L"TSSOP") != std::wstring::npos || f.find(L"MSOP") != std::wstring::npos) {
        outW = std::max(outW, 5.0f); outL = std::max(outL, 4.0f); outH = 1.55f;
        outPins = std::max(outPins, 8);
        return EdaPartCategory::IC_Package;
    } else if (f.find(L"QFP") != std::wstring::npos || f.find(L"QFN") != std::wstring::npos ||
               f.find(L"BGA") != std::wstring::npos || f.find(L"DIP") != std::wstring::npos) {
        outW = std::max(outW, 7.0f); outL = std::max(outL, 7.0f); outH = 1.6f;
        outPins = std::max(outPins, 16);
        return EdaPartCategory::IC_Package;
    }

    if (!r.empty()) {
        if (r[0] == L'U' || (r.size() >= 2 && r[0] == L'I' && r[1] == L'C')) {
            outW = std::max(outW, 4.8f); outL = std::max(outL, 3.8f); outH = std::max(outH, 1.5f);
            outPins = std::max(outPins, 8);
            return EdaPartCategory::IC_Package;
        }
        if (r[0] == L'R') {
            return EdaPartCategory::ResistorSMD;
        }
        if (r[0] == L'C') {
            if (f.find(L"ELEC") != std::wstring::npos || f.find(L"CP_") != std::wstring::npos ||
                f.find(L"RADIAL") != std::wstring::npos || outW >= 5.0f) {
                outW = std::max(outW, 5.0f); outL = std::max(outL, 5.0f); outH = 5.5f;
                return EdaPartCategory::ElectrolyticCap;
            }
            return EdaPartCategory::CapacitorSMD;
        }
        if (r[0] == L'J' || (r.size() >= 2 && r[0] == L'C' && r[1] == L'N') || r[0] == L'P') {
            outW = std::max(outW, 5.0f); outL = std::max(outL, 2.54f); outH = 4.2f;
            return EdaPartCategory::Connector;
        }
        if (r[0] == L'Q' || r[0] == L'T') {
            outW = std::max(outW, 2.8f); outL = std::max(outL, 1.6f); outH = 1.1f;
            return EdaPartCategory::TransistorSOT;
        }
        if (r[0] == L'D' || r.rfind(L"LED", 0) == 0) {
            return EdaPartCategory::DiodeLED;
        }
        if (r[0] == L'L' || r.rfind(L"FB", 0) == 0) {
            outH = std::max(outH, 1.8f);
            return EdaPartCategory::Inductor;
        }
        if (r[0] == L'Y' || r[0] == L'X') {
            outW = std::max(outW, 5.0f); outL = std::max(outL, 3.2f); outH = 1.8f;
            return EdaPartCategory::Crystal;
        }
        if (r[0] == L'H' || r.rfind(L"MH", 0) == 0) {
            return EdaPartCategory::MountingHole;
        }
    }
    return EdaPartCategory::GenericSMD;
}

inline void FinalizeBoardBounds(ParsedEdaBoard& b) {
    float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
    bool hasEdgeCuts = false;

    auto expand = [&](float x, float y) {
        if (!std::isfinite(x) || !std::isfinite(y)) return;
        minX = std::min(minX, x);
        minY = std::min(minY, y);
        maxX = std::max(maxX, x);
        maxY = std::max(maxY, y);
    };

    for (const auto& t : b.traces) {
        if (t.layer == EdaLayerId::EdgeCuts) {
            hasEdgeCuts = true;
            expand(t.x1, t.y1);
            expand(t.x2, t.y2);
        }
    }
    for (const auto& cr : b.circles) {
        if (cr.layer == EdaLayerId::EdgeCuts) {
            hasEdgeCuts = true;
            expand(cr.cx - cr.radius, cr.cy - cr.radius);
            expand(cr.cx + cr.radius, cr.cy + cr.radius);
        }
    }

    if (!hasEdgeCuts) {
        for (const auto& t : b.traces) { expand(t.x1, t.y1); expand(t.x2, t.y2); }
        for (const auto& p : b.pads)   { expand(p.x - p.w, p.y - p.h); expand(p.x + p.w, p.y + p.h); }
        for (const auto& v : b.vias)   { expand(v.x - v.diameter, v.y - v.diameter); expand(v.x + v.diameter, v.y + v.diameter); }
        for (const auto& c : b.components) {
            expand(c.x - c.widthMm, c.y - c.lengthMm);
            expand(c.x + c.widthMm, c.y + c.lengthMm);
        }
        for (const auto& cr : b.circles) {
            expand(cr.cx - cr.radius, cr.cy - cr.radius);
            expand(cr.cx + cr.radius, cr.cy + cr.radius);
        }
    }

    if (minX > maxX || minY > maxY) {
        b.minX = -30.0f; b.minY = -20.0f;
        b.maxX = 30.0f;  b.maxY = 20.0f;
    } else {
        float pad = hasEdgeCuts ? 0.0f : std::max(2.0f, std::min(maxX - minX, maxY - minY) * 0.06f);
        b.minX = minX - pad;
        b.minY = minY - pad;
        b.maxX = maxX + pad;
        b.maxY = maxY + pad;
        if (b.maxX - b.minX < 2.0f) { b.minX -= 5.0f; b.maxX += 5.0f; }
        if (b.maxY - b.minY < 2.0f) { b.minY -= 5.0f; b.maxY += 5.0f; }
    }
}
