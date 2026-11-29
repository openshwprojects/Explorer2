#pragma once
// DataIoAbelPldAbl.h — Data I/O ABEL (Advanced Boolean Expression Language) PLD HDL (.abl) Reader
// Parses `MODULE <name>`, `TITLE '...'`, `DECLARATIONS`, `<dev> DEVICE '<part>';`, `<sigs> PIN ...;`,
// `<sigs> NODE ...;`, and `EQUATIONS` (`=` combinational, `:=` clocked registered DFF, `.d`/`.oe`/`.clk`/`.ar`
// dot-extensions, with `!` NOT, `&` AND, `#` OR, `$` XOR, `!$` XNOR), rendering a gate/register schematic
// via `DetailPldBool` + `DetailGateAndDaqEda::RenderGateDagToBoard`.
// NOTE: Included inside `namespace Explorer2`. Do NOT add `#include` directives here.

namespace Formats {

namespace DetailAbelPld {

// Strips ABEL `"..."` comments (terminated by `"` or end-of-line) and `//` comments,
// while preserving `'...'` single-quoted string literals!
inline std::string StripAbelComments(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    bool inSingleQuote = false;
    bool inDoubleComment = false;
    for (size_t i = 0u; i < sv.size(); ++i) {
        const char c = sv[i];
        if (inDoubleComment) {
            if (c == '"' || c == '\n' || c == '\r') {
                inDoubleComment = false;
                if (c == '\n' || c == '\r') out.push_back('\n');
                else out.push_back(' ');
            }
            continue;
        }
        if (inSingleQuote) {
            if (c == '\'') inSingleQuote = false;
            out.push_back(c);
            continue;
        }
        if (c == '\'') {
            inSingleQuote = true;
            out.push_back(c);
            continue;
        }
        if (c == '"') {
            inDoubleComment = true;
            continue;
        }
        if (c == '/' && i + 1u < sv.size() && sv[i + 1u] == '/') {
            while (i < sv.size() && sv[i] != '\n') ++i;
            out.push_back('\n');
            continue;
        }
        out.push_back(c);
    }
    return out;
}

inline std::string ExtractSingleQuoted(std::string_view sv) {
    const size_t q1 = sv.find('\'');
    if (q1 == std::string_view::npos) return {};
    const size_t q2 = sv.find('\'', q1 + 1u);
    if (q2 == std::string_view::npos) return {};
    return std::string(sv.substr(q1 + 1u, q2 - q1 - 1u));
}

} // namespace DetailAbelPld

inline bool ParseDataIoAbelPldAbl(
    const uint8_t* data,
    size_t size,
    ParsedEdaBoard& outBoard)
{
    using namespace DetailAbelPld;
    using namespace DetailPldBool;

    std::string_view rawSv;
    if (!FormatPrologue::PrepareUtf8TextNoNul(data, size, rawSv, 20u, (16u << 20))) return false;

    const std::string stripped = StripAbelComments(rawSv);
    const std::string_view sv(stripped);

    if (!ContainsTextCI(sv, "MODULE") || !ContainsTextCI(sv, "EQUATIONS")) return false;

    std::string moduleName;
    std::string devicePart;
    std::vector<std::string> declaredPins;
    std::vector<std::string> declaredOutputs;
    std::unordered_map<std::string, std::string> macros;

    enum class AbelSec : uint8_t { Header = 0, Equations, IgnoredBlock };
    AbelSec sec = AbelSec::Header;

    // Normalize newlines to spaces while keeping keyword boundaries (`MODULE`, `DECLARATIONS`, `EQUATIONS`, `TEST_VECTORS`, `END`)
    std::vector<DetailGateAndDaqEda::GateNode> gateNodes;
    std::set<std::string> referencedVars;
    std::set<std::string> assignedNets;
    int wireSeq = 0;
    size_t eqnCount = 0u;
    bool sawEnd = false;

    // Scan token-aware `;`-terminated statements + standalone section keywords (`MODULE <id>`, `DECLARATIONS`, `EQUATIONS`, `TEST_VECTORS`, `END`)
    size_t p = 0u;
    while (p < sv.size()) {
        while (p < sv.size() && static_cast<unsigned char>(sv[p]) <= 0x20u) ++p;
        if (p >= sv.size()) break;

        // Read leading word to detect section transitions without semicolons
        size_t wEnd = p;
        while (wEnd < sv.size() && (std::isalnum(static_cast<unsigned char>(sv[wEnd])) || sv[wEnd] == '_')) ++wEnd;
        const std::string_view leadWord = sv.substr(p, wEnd - p);

        if (ReaderText::AsciiEqCI(leadWord, "MODULE")) {
            p = wEnd;
            while (p < sv.size() && static_cast<unsigned char>(sv[p]) <= 0x20u) ++p;
            const size_t mSt = p;
            while (p < sv.size() && static_cast<unsigned char>(sv[p]) > 0x20u && sv[p] != ';') ++p;
            if (p == mSt) return false;
            moduleName = std::string(sv.substr(mSt, p - mSt));
            if (p < sv.size() && sv[p] == ';') ++p;
            sec = AbelSec::Header;
            continue;
        }
        if (ReaderText::AsciiEqCI(leadWord, "DECLARATIONS")) {
            p = wEnd;
            if (p < sv.size() && sv[p] == ';') ++p;
            sec = AbelSec::Header;
            continue;
        }
        if (ReaderText::AsciiEqCI(leadWord, "EQUATIONS")) {
            p = wEnd;
            if (p < sv.size() && sv[p] == ';') ++p;
            sec = AbelSec::Equations;
            continue;
        }
        if (ReaderText::AsciiEqCI(leadWord, "TEST_VECTORS") ||
            ReaderText::AsciiEqCI(leadWord, "TRUTH_TABLE") ||
            ReaderText::AsciiEqCI(leadWord, "STATE_DIAGRAM"))
        {
            p = wEnd;
            sec = AbelSec::IgnoredBlock;
            continue;
        }
        if (ReaderText::AsciiEqCI(leadWord, "END")) {
            sawEnd = true;
            break;
        }
        if (ReaderText::AsciiEqCI(leadWord, "TITLE")) {
            // `TITLE '...'` may or may not end with `;`
            const size_t q1 = sv.find('\'', wEnd);
            if (q1 != std::string_view::npos) {
                const size_t q2 = sv.find('\'', q1 + 1u);
                if (q2 != std::string_view::npos) {
                    p = q2 + 1u;
                    while (p < sv.size() && (sv[p] == ' ' || sv[p] == '\t')) ++p;
                    if (p < sv.size() && sv[p] == ';') ++p;
                    continue;
                }
            }
        }

        const size_t sc = sv.find(';', p);
        if (sc == std::string_view::npos) break;
        std::string_view stmt = ReaderText::TrimSv(sv.substr(p, sc - p));
        p = sc + 1u;
        if (stmt.empty() || sec == AbelSec::IgnoredBlock) continue;

        if (sec == AbelSec::Header) {
            if (ContainsTextCI(stmt, "DEVICE")) {
                devicePart = ExtractSingleQuoted(stmt);
                continue;
            }
            if (ContainsTextCI(stmt, "PIN") || ContainsTextCI(stmt, "NODE")) {
                const bool isOutType = ContainsTextCI(stmt, "com") || ContainsTextCI(stmt, "reg") ||
                                       ContainsTextCI(stmt, "buffer") || ContainsTextCI(stmt, "pos") ||
                                       ContainsTextCI(stmt, "neg");
                size_t tp = 0u;
                while (tp < stmt.size()) {
                    while (tp < stmt.size() && static_cast<unsigned char>(stmt[tp]) <= 0x20u) ++tp;
                    if (tp >= stmt.size()) break;
                    const size_t ts = tp;
                    while (tp < stmt.size() && static_cast<unsigned char>(stmt[tp]) > 0x20u) ++tp;
                    std::string_view tk = stmt.substr(ts, tp - ts);
                    if (ReaderText::AsciiEqCI(tk, "PIN") || ReaderText::AsciiEqCI(tk, "NODE") ||
                        ReaderText::AsciiEqCI(tk, "ISTYPE")) {
                        break;
                    }
                    // Strip commas around identifier lists (`A, B, C PIN 1, 2, 3;`)
                    size_t cs = 0u;
                    while (cs < tk.size()) {
                        const size_t cm = tk.find(',', cs);
                        std::string_view sub = (cm == std::string_view::npos) ? tk.substr(cs) : tk.substr(cs, cm - cs);
                        if (!sub.empty() && sub.front() != '!') {
                            if (std::isalpha(static_cast<unsigned char>(sub.front())) || sub.front() == '_') {
                                declaredPins.emplace_back(sub);
                                if (isOutType) declaredOutputs.emplace_back(sub);
                            }
                        }
                        if (cm == std::string_view::npos) break;
                        cs = cm + 1u;
                    }
                }
                continue;
            }
            // Constant / macro declaration in DECLARATIONS (`M = A & B;`)
            const size_t eq = stmt.find('=');
            if (eq != std::string_view::npos && eq > 0u && stmt[eq - 1u] != ':') {
                std::string_view lhs = ReaderText::TrimSv(stmt.substr(0u, eq));
                std::string_view rhs = ReaderText::TrimSv(stmt.substr(eq + 1u));
                if (!lhs.empty() && !rhs.empty() && lhs.find(' ') == std::string_view::npos) {
                    macros[std::string(lhs)] = "(" + std::string(rhs) + ")";
                }
            }
            continue;
        }

        // Inside `EQUATIONS`: `sig := expr;` (registered) or `[!]sig[.ext] = expr;`
        bool isReg = false;
        size_t opPos = stmt.find(":=");
        size_t opLen = 2u;
        if (opPos != std::string_view::npos) {
            isReg = true;
        } else {
            opPos = stmt.find('=');
            opLen = 1u;
        }
        if (opPos == std::string_view::npos) continue;

        std::string_view lhsRaw = ReaderText::TrimSv(stmt.substr(0u, opPos));
        std::string rhsStr(ReaderText::TrimSv(stmt.substr(opPos + opLen)));
        if (lhsRaw.empty() || rhsStr.empty()) return false;

        bool invertLhs = false;
        if (lhsRaw.front() == '!' || lhsRaw.front() == '~') {
            invertLhs = true;
            lhsRaw = ReaderText::TrimSv(lhsRaw.substr(1u));
        }
        if (lhsRaw.empty()) return false;

        std::string targetSig(lhsRaw);
        std::string cellOverride;
        const size_t dot = targetSig.find('.');
        if (dot != std::string::npos) {
            const std::string ext = ReaderText::ToLowerAscii(std::string_view(targetSig).substr(dot + 1u));
            const std::string baseSig = targetSig.substr(0u, dot);
            if (ext == "d" || ext == "q" || ext == "fb") {
                targetSig = baseSig;
                isReg = true;
            } else if (ext == "t") {
                targetSig = baseSig;
                isReg = true;
                cellOverride = "TFF";
            } else if (ext == "oe") {
                targetSig = baseSig + "_OE";
                cellOverride = "TRIBUF";
            } else if (ext == "clk" || ext == "c" || ext == "ar" || ext == "ap" || ext == "sr" || ext == "sp") {
                // Control equation (`Q.clk = CLK;`): record referenced inputs and skip duplicating Q driver
                std::vector<PldToken> ctrlToks;
                if (TokenizePldExpr(rhsStr, ctrlToks)) {
                    for (const auto& t : ctrlToks) {
                        if (t.kind == PldTokKind::Ident) referencedVars.insert(t.text);
                    }
                }
                continue;
            }
        }

        // Expand simple ABEL `DECLARATIONS` macros if referenced
        for (const auto& mkv : macros) {
            size_t mp = 0u;
            while ((mp = rhsStr.find(mkv.first, mp)) != std::string::npos) {
                const bool leftBoundary  = (mp == 0u || (!std::isalnum(static_cast<unsigned char>(rhsStr[mp - 1u])) && rhsStr[mp - 1u] != '_'));
                const size_t after = mp + mkv.first.size();
                const bool rightBoundary = (after >= rhsStr.size() || (!std::isalnum(static_cast<unsigned char>(rhsStr[after])) && rhsStr[after] != '_'));
                if (leftBoundary && rightBoundary) {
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

    if (moduleName.empty() || !sawEnd || eqnCount == 0u || gateNodes.empty()) return false;

    std::vector<DetailGateAndDaqEda::GateNode> allNodes;
    size_t piCount = 0u, poCount = 0u;
    FinalizePldIoNodes(declaredPins, declaredOutputs, referencedVars, assignedNets, gateNodes, allNodes, piCount, poCount);

    wchar_t titleBuf[240] = {};
    swprintf_s(titleBuf, L"Data I/O ABEL PLD (.abl [%.48hs]%.32ls — %zu inputs, %zu outputs, %zu eqns)",
               moduleName.c_str(),
               devicePart.empty() ? L"" : (L" " + PathUtils::Utf8ToWide(devicePart)).c_str(),
               piCount, poCount, eqnCount);

    outBoard = ParsedEdaBoard{};
    if (!DetailGateAndDaqEda::RenderGateDagToBoard(titleBuf, allNodes, outBoard)) return false;
    FinalizeBoardBounds(outBoard);
    outBoard.valid = true;
    return true;
}

} // namespace Formats
