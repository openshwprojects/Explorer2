#pragma once
// SpecctraSExprCommon.h — The S-expression tree and units of Specctra DSN / SES files
// Part of EdaFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailSpecctra {

struct SNode {
    std::string atom;
    std::vector<SNode> list;
    bool isList = false;
};

inline bool ParseSExprTree(std::string_view sv, std::vector<SNode>& outRoots) {
    outRoots.clear();
    // Reject binary NULs
    for (unsigned char c : sv) {
        if (c == 0) return false;
    }

    char quoteChar = '"';
    size_t pos = 0;

    auto parseList = [&](auto& self, int depth, SNode& outList) -> bool {
        if (depth > 64) return false;
        outList.isList = true;
        while (pos < sv.size()) {
            while (pos < sv.size()) {
                unsigned char c = static_cast<unsigned char>(sv[pos]);
                if (c <= 0x20u) { ++pos; continue; }
                if (c == '#') {
                    while (pos < sv.size() && sv[pos] != '\n') ++pos;
                    continue;
                }
                break;
            }
            if (pos >= sv.size()) return false; // Unclosed '('!
            char c = sv[pos];
            if (c == ')') {
                ++pos;
                return true;
            }
            // Special Specctra rule: (string_quote ") has a single bare quote character token before ')'!
            if (outList.list.size() == 1 && !outList.list[0].isList && outList.list[0].atom == "string_quote" &&
                c != '(' && c != ')') {
                quoteChar = c;
                ++pos;
                SNode qNode;
                qNode.atom.assign(1, c);
                outList.list.push_back(std::move(qNode));
                continue;
            }
            if (c == '(') {
                ++pos;
                SNode child;
                if (!self(self, depth + 1, child)) return false;
                outList.list.push_back(std::move(child));
                continue;
            }
            if (c == quoteChar || c == '"') {
                char qc = c;
                ++pos;
                SNode atomNode;
                while (pos < sv.size() && sv[pos] != qc) {
                    if (sv[pos] == '\\' && pos + 1 < sv.size()) {
                        atomNode.atom.push_back(sv[++pos]);
                        ++pos;
                    } else {
                        atomNode.atom.push_back(sv[pos++]);
                    }
                }
                if (pos >= sv.size()) return false; // Unterminated string!
                ++pos;
                outList.list.push_back(std::move(atomNode));
                continue;
            }
            size_t s = pos;
            while (pos < sv.size()) {
                unsigned char ch = static_cast<unsigned char>(sv[pos]);
                if (ch <= 0x20u || ch == '(' || ch == ')' || ch == quoteChar || ch == '"') break;
                ++pos;
            }
            SNode atomNode;
            atomNode.atom.assign(sv.data() + s, pos - s);
            outList.list.push_back(std::move(atomNode));
        }
        return false;
    };

    while (pos < sv.size()) {
        while (pos < sv.size()) {
            unsigned char c = static_cast<unsigned char>(sv[pos]);
            if (c <= 0x20u) { ++pos; continue; }
            if (c == '#') { while (pos < sv.size() && sv[pos] != '\n') ++pos; continue; }
            break;
        }
        if (pos >= sv.size()) break;
        if (sv[pos] == ')') return false; // Stray ')'
        if (sv[pos] == '(') {
            ++pos;
            SNode root;
            if (!parseList(parseList, 0, root)) return false;
            outRoots.push_back(std::move(root));
        } else {
            return false;
        }
    }
    return !outRoots.empty();
}

inline std::string_view HeadKey(const SNode& n) {
    if (!n.isList || n.list.empty() || n.list[0].isList) return {};
    return n.list[0].atom;
}

inline bool AtomFloat(const SNode& n, double& outVal) {
    if (n.isList || n.atom.empty()) return false;
    char b[64] = {};
    std::memcpy(b, n.atom.data(), std::min<size_t>(n.atom.size(), 63));
    char* endp = nullptr;
    double v = std::strtod(b, &endp);
    if (endp == b || !std::isfinite(v)) return false;
    outVal = v;
    return true;
}

inline double UnitNameToMm(std::string_view u) {
    std::string s(u);
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (s == "mil" || s == "mils") return 0.0254;
    if (s == "in" || s == "inch" || s == "inches") return 25.4;
    if (s == "um" || s == "micron" || s == "microns") return 0.001;
    if (s == "cm") return 10.0;
    return 1.0; // mm
}

} // namespace DetailSpecctra

} // namespace Formats
