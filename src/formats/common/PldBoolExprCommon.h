#pragma once
// PldBoolExprCommon.h — Shared PLD Boolean Expression Tokenizer & Gate-DAG Synthesizer
// Supports Data I/O ABEL (.abl) and Microchip/Atmel WinCUPL (.pld) equation syntax:
//   - NOT:  prefix `!` or `~`
//   - AND:  `&` or `*`
//   - OR:   `#` or `+` or `|`
//   - XOR:  `$` or `^`
//   - XNOR: `!$` or `~$`
//   - Constants `0`, `1` and nested parentheses `(...)`
// NOTE: Included inside `namespace Explorer2`. Do NOT add `#include` directives here.

namespace Formats::DetailPldBool {

enum class PldTokKind : uint8_t {
    End = 0,
    Ident,
    Const0,
    Const1,
    LParen,
    RParen,
    Not,
    And,
    Or,
    Xor,
    Xnor
};

struct PldToken {
    PldTokKind kind = PldTokKind::End;
    std::string text;
};

inline bool TokenizePldExpr(std::string_view expr, std::vector<PldToken>& outToks) {
    outToks.clear();
    size_t i = 0u;
    while (i < expr.size()) {
        const unsigned char uc = static_cast<unsigned char>(expr[i]);
        if (uc <= 0x20u) { ++i; continue; }
        const char c = expr[i];
        if (c == '(') { outToks.push_back({ PldTokKind::LParen, "(" }); ++i; continue; }
        if (c == ')') { outToks.push_back({ PldTokKind::RParen, ")" }); ++i; continue; }
        if ((c == '!' || c == '~') && i + 1u < expr.size() && expr[i + 1u] == '$') {
            outToks.push_back({ PldTokKind::Xnor, "!$" });
            i += 2u;
            continue;
        }
        if (c == '!' || c == '~') { outToks.push_back({ PldTokKind::Not, "!" }); ++i; continue; }
        if (c == '&' || c == '*') { outToks.push_back({ PldTokKind::And, "&" }); ++i; continue; }
        if (c == '#' || c == '+' || c == '|') { outToks.push_back({ PldTokKind::Or, "#" }); ++i; continue; }
        if (c == '$' || c == '^') { outToks.push_back({ PldTokKind::Xor, "$" }); ++i; continue; }

        if (std::isalnum(uc) || c == '_' || c == '.') {
            const size_t st = i;
            while (i < expr.size()) {
                const char ic = expr[i];
                if (std::isalnum(static_cast<unsigned char>(ic)) || ic == '_' || ic == '.' || ic == '[' || ic == ']') {
                    ++i;
                } else {
                    break;
                }
            }
            std::string id(expr.substr(st, i - st));
            if (id == "0" || ReaderText::AsciiEqCI(id, "'b'0") || ReaderText::AsciiEqCI(id, "^b0")) {
                outToks.push_back({ PldTokKind::Const0, "0" });
            } else if (id == "1" || ReaderText::AsciiEqCI(id, "'b'1") || ReaderText::AsciiEqCI(id, "^b1")) {
                outToks.push_back({ PldTokKind::Const1, "1" });
            } else {
                outToks.push_back({ PldTokKind::Ident, std::move(id) });
            }
            continue;
        }
        // Handle WinCUPL `'b'0` / `'b'1` / `'h'FF` radix literals
        if (c == '\'') {
            if (i + 3u <= expr.size() && (expr[i + 1u] == 'b' || expr[i + 1u] == 'B') && expr[i + 2u] == '\'') {
                i += 3u;
                const size_t st = i;
                while (i < expr.size() && (expr[i] == '0' || expr[i] == '1' || expr[i] == 'x' || expr[i] == 'X')) ++i;
                std::string_view bits = expr.substr(st, i - st);
                const bool anyOne = (bits.find('1') != std::string_view::npos);
                outToks.push_back({ anyOne ? PldTokKind::Const1 : PldTokKind::Const0, anyOne ? "1" : "0" });
                continue;
            }
        }
        return false;
    }
    outToks.push_back({ PldTokKind::End, {} });
    return outToks.size() > 1u;
}

class PldExprSynth {
public:
    PldExprSynth(
        const std::vector<PldToken>& toks,
        std::vector<DetailGateAndDaqEda::GateNode>& nodes,
        std::set<std::string>& discoveredInputs,
        int& wireSeq)
        : toks_(toks), nodes_(nodes), inputs_(discoveredInputs), wireSeq_(wireSeq) {}

    bool SynthesizeEquation(
        const std::string& targetNet,
        bool invertOutput,
        bool isRegistered,
        const std::string& cellOverride = {})
    {
        std::string rootSig;
        if (!ParseOr(rootSig, 0)) return false;
        if (Peek().kind != TokKind::End) return false;

        if (invertOutput) {
            rootSig = EmitGate("INV", { rootSig }, NewTempNet(), false);
        }

        if (isRegistered) {
            DetailGateAndDaqEda::GateNode ff;
            ff.instName = targetNet + "_FF";
            ff.cellType = cellOverride.empty() ? "DFF" : cellOverride;
            ff.isSeq = true;
            ff.pins.push_back({ "D", rootSig, false });
            ff.pins.push_back({ "Q", targetNet, true });
            if (nodes_.size() < 2048u) nodes_.push_back(std::move(ff));
            return true;
        }

        if (!cellOverride.empty()) {
            EmitGate(cellOverride, { rootSig }, targetNet, false);
            return true;
        }

        if (!nodes_.empty() && !nodes_.back().pins.empty() &&
            nodes_.back().pins.back().isOutput &&
            nodes_.back().pins.back().netName == rootSig &&
            rootSig.rfind("_pld_", 0) == 0)
        {
            nodes_.back().pins.back().netName = targetNet;
            nodes_.back().instName = targetNet + "_" + nodes_.back().cellType;
        } else {
            EmitGate("BUF", { rootSig }, targetNet, false);
        }
        return true;
    }

private:
    using TokKind = PldTokKind;
    const std::vector<PldToken>& toks_;
    size_t pos_ = 0u;
    std::vector<DetailGateAndDaqEda::GateNode>& nodes_;
    std::set<std::string>& inputs_;
    int& wireSeq_;

    const PldToken& Peek() const { return toks_[std::min(pos_, toks_.size() - 1u)]; }
    const PldToken& Advance() { return toks_[std::min(pos_++, toks_.size() - 1u)]; }

    std::string NewTempNet() { return "_pld_" + std::to_string(++wireSeq_); }

    std::string EmitGate(const std::string& gateType, const std::vector<std::string>& ins, const std::string& outNet, bool isSeq) {
        DetailGateAndDaqEda::GateNode g;
        g.instName = "G" + std::to_string(nodes_.size() + 1u);
        g.cellType = gateType;
        g.isSeq = isSeq;
        for (size_t i = 0; i < ins.size(); ++i) {
            g.pins.push_back({ "I" + std::to_string(i + 1u), ins[i], false });
        }
        g.pins.push_back({ "Y", outNet, true });
        if (nodes_.size() < 2048u) nodes_.push_back(std::move(g));
        return outNet;
    }

    bool ParseOr(std::string& outNet, int depth) {
        if (depth > 48) return false;
        std::vector<std::string> terms;
        std::string first;
        if (!ParseXor(first, depth + 1)) return false;
        terms.push_back(std::move(first));
        while (Peek().kind == TokKind::Or) {
            Advance();
            std::string rhs;
            if (!ParseXor(rhs, depth + 1)) return false;
            terms.push_back(std::move(rhs));
        }
        outNet = (terms.size() == 1u)
            ? std::move(terms[0])
            : EmitGate("OR" + std::to_string(std::min<size_t>(terms.size(), 9u)), terms, NewTempNet(), false);
        return true;
    }

    bool ParseXor(std::string& outNet, int depth) {
        if (depth > 48) return false;
        std::string acc;
        if (!ParseAnd(acc, depth + 1)) return false;
        while (Peek().kind == TokKind::Xor || Peek().kind == TokKind::Xnor) {
            const bool isXnor = (Advance().kind == TokKind::Xnor);
            std::string rhs;
            if (!ParseAnd(rhs, depth + 1)) return false;
            acc = EmitGate(isXnor ? "XNOR2" : "XOR2", { acc, rhs }, NewTempNet(), false);
        }
        outNet = std::move(acc);
        return true;
    }

    bool ParseAnd(std::string& outNet, int depth) {
        if (depth > 48) return false;
        std::vector<std::string> factors;
        std::string first;
        if (!ParseUnary(first, depth + 1)) return false;
        factors.push_back(std::move(first));
        while (Peek().kind == TokKind::And) {
            Advance();
            std::string rhs;
            if (!ParseUnary(rhs, depth + 1)) return false;
            factors.push_back(std::move(rhs));
        }
        outNet = (factors.size() == 1u)
            ? std::move(factors[0])
            : EmitGate("AND" + std::to_string(std::min<size_t>(factors.size(), 9u)), factors, NewTempNet(), false);
        return true;
    }

    bool ParseUnary(std::string& outNet, int depth) {
        if (depth > 48) return false;
        if (Peek().kind == TokKind::Not) {
            Advance();
            std::string inner;
            if (!ParseUnary(inner, depth + 1)) return false;
            outNet = EmitGate("INV", { inner }, NewTempNet(), false);
            return true;
        }
        const PldToken& tk = Peek();
        if (tk.kind == TokKind::Ident) {
            outNet = tk.text;
            inputs_.insert(outNet);
            Advance();
            return true;
        }
        if (tk.kind == TokKind::Const0 || tk.kind == TokKind::Const1) {
            const std::string cn = (tk.kind == TokKind::Const1) ? "CONST_1" : "CONST_0";
            inputs_.insert(cn);
            outNet = cn;
            Advance();
            return true;
        }
        if (tk.kind == TokKind::LParen) {
            Advance();
            if (!ParseOr(outNet, depth + 1)) return false;
            if (Peek().kind != TokKind::RParen) return false;
            Advance();
            return true;
        }
        return false;
    }
};

inline void FinalizePldIoNodes(
    const std::vector<std::string>& declaredInputs,
    const std::vector<std::string>& declaredOutputs,
    const std::set<std::string>& referencedVars,
    const std::set<std::string>& assignedNets,
    std::vector<DetailGateAndDaqEda::GateNode>& gateNodes,
    std::vector<DetailGateAndDaqEda::GateNode>& outAllNodes,
    size_t& outPiCount,
    size_t& outPoCount)
{
    outAllNodes.clear();
    std::set<std::string> addedPi;
    for (const auto& pi : declaredInputs) {
        if (assignedNets.count(pi) == 0u && addedPi.insert(pi).second) {
            DetailGateAndDaqEda::GateNode n;
            n.instName = pi;
            n.cellType = "PI";
            n.isPrimaryIn = true;
            n.pins.push_back({ "Y", pi, true });
            outAllNodes.push_back(std::move(n));
        }
    }
    for (const auto& rv : referencedVars) {
        if (assignedNets.count(rv) == 0u && addedPi.insert(rv).second) {
            DetailGateAndDaqEda::GateNode n;
            n.instName = rv;
            n.cellType = "PI";
            n.isPrimaryIn = true;
            n.pins.push_back({ "Y", rv, true });
            outAllNodes.push_back(std::move(n));
        }
    }

    for (auto& gn : gateNodes) outAllNodes.push_back(std::move(gn));

    std::set<std::string> addedPo;
    for (const auto& po : declaredOutputs) {
        if (assignedNets.count(po) > 0u && addedPo.insert(po).second) {
            DetailGateAndDaqEda::GateNode n;
            n.instName = po;
            n.cellType = "PO";
            n.isPrimaryOut = true;
            n.pins.push_back({ "A", po, false });
            outAllNodes.push_back(std::move(n));
        }
    }
    if (addedPo.empty()) {
        for (const auto& an : assignedNets) {
            if (referencedVars.count(an) == 0u && addedPo.insert(an).second) {
                DetailGateAndDaqEda::GateNode n;
                n.instName = an;
                n.cellType = "PO";
                n.isPrimaryOut = true;
                n.pins.push_back({ "A", an, false });
                outAllNodes.push_back(std::move(n));
            }
        }
    }
    if (addedPo.empty()) {
        for (const auto& an : assignedNets) {
            if (addedPo.insert(an).second) {
                DetailGateAndDaqEda::GateNode n;
                n.instName = an;
                n.cellType = "PO";
                n.isPrimaryOut = true;
                n.pins.push_back({ "A", an, false });
                outAllNodes.push_back(std::move(n));
            }
        }
    }
    outPiCount = addedPi.size();
    outPoCount = addedPo.size();
}

} // namespace Formats::DetailPldBool
