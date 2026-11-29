#pragma once
// Btor2WordLevelModel.h — BTOR2 Word-Level Hardware Model-Checking Circuit (.btor2) Reader
// Parses `<nid> sort bitvec|array ...`, `input`, `state`, `init`, `next`, `zero`/`one`/`ones`/`const*`,
// word-level ALU/boolean/mux operators (`not`, `and`, `or`, `xor`, `add`, `sub`, `mul`, `eq`, `ult`,
// `sll`, `slice`, `uext`, `sext`, `concat`, `ite`, `read`, `write` with signed `-nid` inversion edges),
// and `output`/`bad`/`constraint`/`fair` verification properties into a `RenderGateDagToBoard` RTL diagram!
// NOTE: Included inside `namespace Explorer2`. Do NOT add `#include` directives here.

namespace Formats {

namespace DetailBtor2 {

struct BtorSort {
    bool isArray = false;
    uint32_t width = 1u;
};

inline int BtorOpArity(std::string_view op) {
    if (op == "not" || op == "inc" || op == "dec" || op == "neg" ||
        op == "redand" || op == "redor" || op == "redxor") {
        return 1;
    }
    if (op == "and" || op == "nand" || op == "nor" || op == "or" || op == "xnor" || op == "xor" ||
        op == "iff" || op == "implies" || op == "eq" || op == "neq" ||
        op == "ult" || op == "ulte" || op == "ugt" || op == "ugte" ||
        op == "slt" || op == "slte" || op == "sgt" || op == "sgte" ||
        op == "sll" || op == "srl" || op == "sra" || op == "rol" || op == "ror" ||
        op == "add" || op == "sub" || op == "mul" || op == "udiv" || op == "sdiv" ||
        op == "urem" || op == "srem" || op == "smod" ||
        op == "uaddo" || op == "saddo" || op == "usubo" || op == "ssubo" ||
        op == "umulo" || op == "smulo" || op == "sdivo" ||
        op == "concat" || op == "read")
    {
        return 2;
    }
    if (op == "ite" || op == "write") return 3;
    return 0;
}

} // namespace DetailBtor2

inline bool ParseBtor2WordLevelModel(
    const uint8_t* data,
    size_t size,
    ParsedEdaBoard& outBoard)
{
    using namespace DetailBtor2;

    std::string_view sv;
    if (!FormatPrologue::PrepareUtf8TextNoNul(data, size, sv, 10u, (32u << 20))) return false;

    std::unordered_map<int64_t, BtorSort> sorts;
    std::unordered_map<int64_t, std::string> nodeNetName;
    std::unordered_map<int64_t, size_t> stateNodeIdx;
    std::vector<DetailGateAndDaqEda::GateNode> nodes;

    size_t inputCnt = 0u, stateCnt = 0u, opCnt = 0u, badCnt = 0u, outCnt = 0u;

    auto resolveArg = [&](std::string_view tok, std::string& outNet, bool& outInv) -> bool {
        int64_t rawId = 0;
        if (!ReaderText::ParseInt64Sv(tok, rawId) || rawId == 0) return false;
        outInv = (rawId < 0);
        const int64_t absId = outInv ? -rawId : rawId;
        auto it = nodeNetName.find(absId);
        if (it == nodeNetName.end()) return false;
        outNet = it->second;
        return true;
    };

    size_t pos = 0u;
    std::string_view rawLine;
    while (ReaderText::NextLineSv(sv, pos, rawLine)) {
        const size_t sc = rawLine.find(';');
        if (sc != std::string_view::npos) rawLine = rawLine.substr(0u, sc);
        std::string_view line = ReaderText::TrimSv(rawLine);
        if (line.empty()) continue;

        std::vector<std::string_view> toks;
        std::string_view rem = line, tk;
        while (ReaderText::NextTokenSv(rem, tk)) toks.push_back(tk);
        if (toks.size() < 2u) return false;

        int64_t nid = 0;
        if (!ReaderText::ParseInt64Sv(toks[0], nid) || nid <= 0) return false;
        if (sorts.count(nid) || nodeNetName.count(nid)) return false; // Duplicate BTOR2 ID!

        const std::string op = ReaderText::ToLowerAscii(toks[1]);

        if (op == "sort") {
            if (toks.size() < 4u) return false;
            BtorSort bs;
            if (ReaderText::AsciiEqCI(toks[2], "bitvec")) {
                uint64_t w = 0ULL;
                if (!ReaderText::ParseUint64Sv(toks[3], w, 10) || w == 0ULL || w > 65536ULL) return false;
                bs.width = static_cast<uint32_t>(w);
            } else if (ReaderText::AsciiEqCI(toks[2], "array")) {
                int64_t s1 = 0, s2 = 0;
                if (toks.size() < 5u || !ReaderText::ParseInt64Sv(toks[3], s1) || !ReaderText::ParseInt64Sv(toks[4], s2) ||
                    sorts.find(s1) == sorts.end() || sorts.find(s2) == sorts.end()) {
                    return false;
                }
                bs.isArray = true;
                bs.width = sorts[s2].width;
            } else {
                return false;
            }
            sorts[nid] = bs;
            continue;
        }

        if (op == "output" || op == "bad" || op == "constraint" || op == "fair") {
            if (toks.size() < 3u) return false;
            std::string srcNet;
            bool inv = false;
            if (!resolveArg(toks[2], srcNet, inv)) return false;
            const std::string sym = (toks.size() >= 4u) ? std::string(toks[3])
                                                        : (ReaderText::ToUpperAscii(op) + "_" + std::to_string(nid));
            if (inv) {
                const std::string invNet = "_btor_inv_" + std::to_string(nid);
                DetailGateAndDaqEda::GateNode invG;
                invG.instName = "NOT_" + std::to_string(nid);
                invG.cellType = "NOT";
                invG.pins.push_back({ "A", srcNet, false, true });
                invG.pins.push_back({ "Y", invNet, true, false });
                if (nodes.size() < 1024u) nodes.push_back(std::move(invG));
                srcNet = invNet;
            }
            DetailGateAndDaqEda::GateNode po;
            po.instName = (op == "bad" ? "BAD:" : (op == "constraint" ? "ASSUME:" : "")) + sym;
            po.cellType = "PO";
            po.isPrimaryOut = true;
            po.pins.push_back({ "A", srcNet, false, false });
            if (nodes.size() < 1024u) nodes.push_back(std::move(po));
            if (op == "bad") ++badCnt;
            else             ++outCnt;
            continue;
        }

        if (op == "justice") continue;

        // Remaining BTOR2 instructions carry `<sid>` at `toks[2]`
        if (toks.size() < 3u) return false;
        int64_t sid = 0;
        if (!ReaderText::ParseInt64Sv(toks[2], sid)) return false;
        auto sit = sorts.find(sid);
        if (sit == sorts.end()) return false;
        const uint32_t wBits = sit->second.width;

        if (op == "input") {
            const std::string sym = (toks.size() >= 4u) ? std::string(toks[3]) : ("in_" + std::to_string(nid));
            const std::string net = sym + "#" + std::to_string(nid);
            nodeNetName[nid] = net;
            DetailGateAndDaqEda::GateNode pi;
            pi.instName = sym + (wBits > 1u ? ("[" + std::to_string(wBits) + "]") : "");
            pi.cellType = "PI";
            pi.isPrimaryIn = true;
            pi.pins.push_back({ "Y", net, true, false });
            if (nodes.size() < 1024u) nodes.push_back(std::move(pi));
            ++inputCnt;
            continue;
        }

        if (op == "state") {
            const std::string sym = (toks.size() >= 4u) ? std::string(toks[3]) : ("reg_" + std::to_string(nid));
            const std::string net = sym + "#" + std::to_string(nid);
            nodeNetName[nid] = net;
            DetailGateAndDaqEda::GateNode st;
            st.instName = sym;
            st.cellType = "REG[" + std::to_string(wBits) + "]";
            st.isSeq = true;
            st.pins.push_back({ "Q", net, true, false });
            if (nodes.size() < 1024u) {
                stateNodeIdx[nid] = nodes.size();
                nodes.push_back(std::move(st));
            }
            ++stateCnt;
            continue;
        }

        if (op == "init" || op == "next") {
            if (toks.size() < 5u) return false;
            int64_t stId = 0;
            std::string valNet;
            bool inv = false;
            if (!ReaderText::ParseInt64Sv(toks[3], stId) || stateNodeIdx.find(stId) == stateNodeIdx.end() ||
                !resolveArg(toks[4], valNet, inv)) {
                return false;
            }
            nodeNetName[nid] = valNet;
            if (op == "next") {
                auto& regNode = nodes[stateNodeIdx[stId]];
                regNode.pins.insert(regNode.pins.begin(), { "D", valNet, false, inv });
            }
            continue;
        }

        if (op == "zero" || op == "one" || op == "ones" || op == "const" || op == "constd" || op == "consth") {
            const bool hasLit = (op == "const" || op == "constd" || op == "consth");
            if (hasLit && toks.size() < 4u) return false;
            const std::string lbl = hasLit ? (op + ":" + std::string(toks[3]).substr(0u, 8u)) : ReaderText::ToUpperAscii(op);
            const std::string net = "_c_" + std::to_string(nid);
            nodeNetName[nid] = net;
            DetailGateAndDaqEda::GateNode cn;
            cn.instName = lbl;
            cn.cellType = "PI";
            cn.isPrimaryIn = true;
            cn.pins.push_back({ "Y", net, true, false });
            if (nodes.size() < 1024u) nodes.push_back(std::move(cn));
            continue;
        }

        if (op == "uext" || op == "sext" || op == "slice") {
            const size_t minToks = (op == "slice") ? 6u : 5u;
            if (toks.size() < minToks) return false;
            std::string argNet;
            bool inv = false;
            if (!resolveArg(toks[3], argNet, inv)) return false;
            const std::string outNet = "_n_" + std::to_string(nid);
            nodeNetName[nid] = outNet;
            DetailGateAndDaqEda::GateNode gn;
            gn.instName = "N" + std::to_string(nid);
            gn.cellType = ReaderText::ToUpperAscii(op) + "[" + std::to_string(wBits) + "]";
            gn.pins.push_back({ "A", argNet, false, inv });
            gn.pins.push_back({ "Y", outNet, true, false });
            if (nodes.size() < 1024u) nodes.push_back(std::move(gn));
            ++opCnt;
            continue;
        }

        const int arity = BtorOpArity(op);
        if (arity <= 0 || toks.size() < static_cast<size_t>(3 + arity)) return false;

        const std::string outNet = "_n_" + std::to_string(nid);
        nodeNetName[nid] = outNet;
        DetailGateAndDaqEda::GateNode gn;
        gn.instName = (toks.size() > static_cast<size_t>(3 + arity))
            ? std::string(toks[static_cast<size_t>(3 + arity)])
            : ("N" + std::to_string(nid));
        gn.cellType = ReaderText::ToUpperAscii(op) + (wBits > 1u ? ("[" + std::to_string(wBits) + "]") : "");
        for (int a = 0; a < arity; ++a) {
            std::string aNet;
            bool inv = false;
            if (!resolveArg(toks[static_cast<size_t>(3 + a)], aNet, inv)) return false;
            gn.pins.push_back({ "I" + std::to_string(a + 1), aNet, false, inv });
        }
        gn.pins.push_back({ "Y", outNet, true, false });
        if (nodes.size() < 1024u) nodes.push_back(std::move(gn));
        ++opCnt;
    }

    if (sorts.empty() || nodes.empty() || (opCnt == 0u && stateCnt == 0u && badCnt == 0u && outCnt == 0u)) {
        return false;
    }

    wchar_t titleBuf[240] = {};
    swprintf_s(titleBuf, L"BTOR2 Hardware Verification Model (.btor2 — %zu inputs, %zu regs, %zu ops, %zu bad)",
               inputCnt, stateCnt, opCnt, badCnt);

    outBoard = ParsedEdaBoard{};
    if (!DetailGateAndDaqEda::RenderGateDagToBoard(titleBuf, nodes, outBoard)) return false;
    FinalizeBoardBounds(outBoard);
    outBoard.valid = true;
    return true;
}

} // namespace Formats
