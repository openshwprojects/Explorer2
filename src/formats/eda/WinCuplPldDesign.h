#pragma once
// WinCuplPldDesign.h — Microchip / Atmel WinCUPL Programmable Logic Design (.pld) Reader
// Parses `Name`, `PartNo`, `Device <gal/cpld>;`, `Pin <n> = [!]<sig>;`, `Pinnode`, `$DEFINE` macros,
// and WinCUPL boolean/registered equations (`!`, `&`, `#`, `$` + `.d`/`.t`/`.oe`/`.ar`/`.sp` extensions),
// synthesizing a logic gate & macrocell register schematic via `DetailPldBool` + `RenderGateDagToBoard`.
// NOTE: Included inside `namespace Explorer2`. Do NOT add `#include` directives here.

namespace Formats {

namespace DetailWinCupl {

inline bool StripCuplCommentsAndDefines(
    std::string_view sv,
    std::unordered_map<std::string, std::string>& outDefines,
    std::string& outClean)
{
    outDefines.clear();
    std::string noBlock;
    noBlock.reserve(sv.size());

    for (size_t i = 0u; i < sv.size(); ) {
        if (i + 1u < sv.size() && sv[i] == '/' && sv[i + 1u] == '*') {
            const size_t ce = sv.find("*/", i + 2u);
            if (ce == std::string_view::npos) return false; // Unterminated `/*` comment!
            noBlock.push_back(' ');
            i = ce + 2u;
            continue;
        }
        if (i + 1u < sv.size() && sv[i] == '/' && sv[i + 1u] == '/') {
            while (i < sv.size() && sv[i] != '\n') ++i;
            continue;
        }
        noBlock.push_back(sv[i++]);
    }

    outClean.clear();
    outClean.reserve(noBlock.size());
    size_t pos = 0u;
    std::string_view rawLine;
    while (ReaderText::NextLineSv(noBlock, pos, rawLine)) {
        std::string_view ln = ReaderText::TrimSv(rawLine);
        if (ln.empty()) continue;
        if (ln.front() == '$') {
            std::string_view rem = ln.substr(1u), dir;
            if (ReaderText::NextTokenSv(rem, dir) && ReaderText::AsciiEqCI(dir, "DEFINE")) {
                std::string_view mName;
                if (ReaderText::NextTokenSv(rem, mName) && !mName.empty()) {
                    std::string_view body = ReaderText::TrimSv(rem);
                    if (!body.empty() && body.back() == ';') body.remove_suffix(1u);
                    outDefines[std::string(mName)] = "(" + std::string(ReaderText::TrimSv(body)) + ")";
                }
            }
            continue;
        }
        outClean.append(ln);
        outClean.push_back(' ');
    }
    return true;
}

inline bool IsCuplHeaderKeyword(std::string_view kw) {
    return ReaderText::AsciiEqCI(kw, "Name") ||
           ReaderText::AsciiEqCI(kw, "Partno") ||
           ReaderText::AsciiEqCI(kw, "Date") ||
           ReaderText::AsciiEqCI(kw, "Revision") ||
           ReaderText::AsciiEqCI(kw, "Rev") ||
           ReaderText::AsciiEqCI(kw, "Designer") ||
           ReaderText::AsciiEqCI(kw, "Engineer") ||
           ReaderText::AsciiEqCI(kw, "Company") ||
           ReaderText::AsciiEqCI(kw, "Assembly") ||
           ReaderText::AsciiEqCI(kw, "Location") ||
           ReaderText::AsciiEqCI(kw, "Device") ||
           ReaderText::AsciiEqCI(kw, "Format");
}

} // namespace DetailWinCupl

inline bool ParseWinCuplPldDesign(
    const uint8_t* data,
    size_t size,
    ParsedEdaBoard& outBoard)
{
    using namespace DetailWinCupl;
    using namespace DetailPldBool;

    std::string_view rawSv;
    if (!FormatPrologue::PrepareUtf8TextNoNul(data, size, rawSv, 20u, (16u << 20))) return false;

    std::unordered_map<std::string, std::string> defines;
    std::string clean;
    if (!StripCuplCommentsAndDefines(rawSv, defines, clean)) return false;

    std::string designName;
    std::string devicePart;
    size_t headerFieldCount = 0u;
    std::vector<std::string> declaredPins;
    std::vector<DetailGateAndDaqEda::GateNode> gateNodes;
    std::set<std::string> referencedVars;
    std::set<std::string> assignedNets;
    int wireSeq = 0;
    size_t eqnCount = 0u;

    size_t sp = 0u;
    while (sp < clean.size()) {
        const size_t sc = clean.find(';', sp);
        if (sc == std::string::npos) break;
        std::string_view stmt = ReaderText::TrimSv(std::string_view(clean).substr(sp, sc - sp));
        sp = sc + 1u;
        if (stmt.empty()) continue;

        // Check WinCUPL header keyword (`Name <val>;`, `Device g16v8a;`, etc. — NO `=` sign)
        std::string_view rem = stmt, firstWord;
        if (!ReaderText::NextTokenSv(rem, firstWord)) continue;

        if (IsCuplHeaderKeyword(firstWord) && stmt.find('=') == std::string_view::npos) {
            ++headerFieldCount;
            std::string_view val = ReaderText::TrimSv(rem);
            if (ReaderText::AsciiEqCI(firstWord, "Name"))   designName = std::string(val);
            if (ReaderText::AsciiEqCI(firstWord, "Device")) devicePart = std::string(val);
            continue;
        }

        // `Pin <num|[a..b]> = [!]<sig|[s1..s2]>;` or `Pinnode <num> = <sig>;`
        if (ReaderText::AsciiEqCI(firstWord, "Pin") || ReaderText::AsciiEqCI(firstWord, "Pinnode")) {
            const size_t eq = stmt.find('=');
            if (eq == std::string_view::npos) return false;
            std::string_view rhs = ReaderText::TrimSv(stmt.substr(eq + 1u));
            if (!rhs.empty() && rhs.front() == '!') rhs = ReaderText::TrimSv(rhs.substr(1u));
            if (!rhs.empty() && rhs.front() == '[' && rhs.back() == ']') {
                rhs = rhs.substr(1u, rhs.size() - 2u);
                std::string_view rRem = rhs, pTok;
                while (ReaderText::NextTokenSv(rRem, pTok)) {
                    while (!pTok.empty() && pTok.back() == ',') pTok.remove_suffix(1u);
                    if (!pTok.empty() && pTok.find("..") == std::string_view::npos) {
                        declaredPins.emplace_back(pTok);
                    }
                }
            } else if (!rhs.empty()) {
                std::string_view rRem = rhs, pTok;
                if (ReaderText::NextTokenSv(rRem, pTok)) declaredPins.emplace_back(pTok);
            }
            continue;
        }

        if (ReaderText::AsciiEqCI(firstWord, "Field") || ReaderText::AsciiEqCI(firstWord, "Table")) {
            continue;
        }

        // Boolean / macrocell equation: `[!]<lhs>[.<ext>] = <rhs>;`
        const size_t eq = stmt.find('=');
        if (eq == std::string_view::npos) continue;
        std::string_view lhsRaw = ReaderText::TrimSv(stmt.substr(0u, eq));
        std::string rhsStr(ReaderText::TrimSv(stmt.substr(eq + 1u)));
        if (lhsRaw.empty() || rhsStr.empty()) return false;

        bool invertLhs = false;
        if (lhsRaw.front() == '!' || lhsRaw.front() == '~') {
            invertLhs = true;
            lhsRaw = ReaderText::TrimSv(lhsRaw.substr(1u));
        }
        if (lhsRaw.empty() || lhsRaw.find(' ') != std::string_view::npos) return false;

        std::string targetSig(lhsRaw);
        bool isReg = false;
        std::string cellOverride;
        const size_t dot = targetSig.find('.');
        if (dot != std::string::npos) {
            const std::string ext = ReaderText::ToLowerAscii(std::string_view(targetSig).substr(dot + 1u));
            const std::string baseSig = targetSig.substr(0u, dot);
            if (ext == "d") {
                targetSig = baseSig;
                isReg = true;
                cellOverride = "DFF";
            } else if (ext == "t") {
                targetSig = baseSig;
                isReg = true;
                cellOverride = "TFF";
            } else if (ext == "j" || ext == "k") {
                targetSig = baseSig + "_" + ReaderText::ToUpperAscii(ext);
                isReg = true;
                cellOverride = "JKFF";
            } else if (ext == "oe") {
                targetSig = baseSig + "_OE";
                cellOverride = "TRIBUF";
            } else if (ext == "ar" || ext == "sp" || ext == "ck" || ext == "ce") {
                std::vector<PldToken> cToks;
                if (TokenizePldExpr(rhsStr, cToks)) {
                    for (const auto& t : cToks) {
                        if (t.kind == PldTokKind::Ident) referencedVars.insert(t.text);
                    }
                }
                continue;
            }
        }

        // Expand `$DEFINE` macros
        for (const auto& mkv : defines) {
            size_t mp = 0u;
            while ((mp = rhsStr.find(mkv.first, mp)) != std::string::npos) {
                const bool lb = (mp == 0u || (!std::isalnum(static_cast<unsigned char>(rhsStr[mp - 1u])) && rhsStr[mp - 1u] != '_'));
                const size_t af = mp + mkv.first.size();
                const bool rb = (af >= rhsStr.size() || (!std::isalnum(static_cast<unsigned char>(rhsStr[af])) && rhsStr[af] != '_'));
                if (lb && rb) {
                    rhsStr.replace(mp, mkv.first.size(), mkv.second);
                    mp += mkv.second.size();
                } else {
                    mp += mkv.first.size();
                }
            }
        }

        std::vector<PldToken> toks;
        if (!TokenizePldExpr(rhsStr, toks)) return false;
        PldExprSynth synth(toks, gateNodes, referencedVars, wireSeq);
        if (!synth.SynthesizeEquation(targetSig, invertLhs, isReg, cellOverride)) return false;
        assignedNets.insert(targetSig);
        ++eqnCount;
    }

    // Require genuine WinCUPL header metadata (`Name`/`Device`/etc. or `Pin`) + at least one valid equation!
    if ((headerFieldCount == 0u && declaredPins.empty()) || eqnCount == 0u || gateNodes.empty()) {
        return false;
    }

    std::vector<DetailGateAndDaqEda::GateNode> allNodes;
    size_t piCount = 0u, poCount = 0u;
    FinalizePldIoNodes(declaredPins, {}, referencedVars, assignedNets, gateNodes, allNodes, piCount, poCount);

    wchar_t titleBuf[240] = {};
    swprintf_s(titleBuf, L"WinCUPL PLD Design (.pld%.40ls%.32ls — %zu inputs, %zu outputs, %zu eqns)",
               designName.empty() ? L"" : (L" [" + PathUtils::Utf8ToWide(designName) + L"]").c_str(),
               devicePart.empty() ? L"" : (L" " + PathUtils::Utf8ToWide(devicePart)).c_str(),
               piCount, poCount, eqnCount);

    outBoard = ParsedEdaBoard{};
    if (!DetailGateAndDaqEda::RenderGateDagToBoard(titleBuf, allNodes, outBoard)) return false;
    FinalizeBoardBounds(outBoard);
    outBoard.valid = true;
    return true;
}

} // namespace Formats
