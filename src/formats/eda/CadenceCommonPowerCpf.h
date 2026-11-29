#pragma once
// CadenceCommonPowerCpf.h — Si2 / Cadence Common Power Format (.cpf) Low-Power SoC Intent Reader
// Parses Tcl-structured Si2 CPF commands (`set_cpf_version`, `set_design`, `create_power_nets`,
// `create_ground_nets`, `create_nominal_condition`, `create_power_domain`, `update_power_domain`,
// `create_power_mode`, `create_isolation_rule`, `create_level_shifter_rule`, `create_state_retention_rule`,
// and `create_power_switch_rule`), rendering multi-voltage rails, power islands, MTCMOS switches,
// ISO/LS/RET boundary badges, and the CPF Power Mode table!
// NOTE: Included inside `namespace Explorer2`. Do NOT add `#include` directives here.

namespace Formats {

namespace DetailCadenceCpf {

inline bool SplitCpfTclCommands(std::string_view sv, std::vector<std::vector<std::string>>& outCmds) {
    outCmds.clear();
    size_t i = 0u;
    const size_t n = sv.size();
    std::vector<std::string> curWords;
    std::string curTok;
    bool inQuote = false;
    int braceDepth = 0;

    auto flushWord = [&]() {
        if (!curTok.empty()) {
            curWords.push_back(std::move(curTok));
            curTok.clear();
        }
    };
    auto flushCmd = [&]() {
        flushWord();
        if (!curWords.empty()) {
            outCmds.push_back(std::move(curWords));
            curWords.clear();
        }
    };

    while (i < n) {
        const char c = sv[i];
        if (!inQuote && braceDepth == 0) {
            if (c == '\\') {
                if (i + 1u < n && sv[i + 1u] == '\n') { i += 2u; continue; }
                if (i + 2u < n && sv[i + 1u] == '\r' && sv[i + 2u] == '\n') { i += 3u; continue; }
            }
            if (c == '#' && curTok.empty() && curWords.empty()) {
                while (i < n && sv[i] != '\n') ++i;
                continue;
            }
            if (c == '\n' || c == '\r' || c == ';') {
                flushCmd();
                ++i;
                continue;
            }
            if (c == ' ' || c == '\t') {
                flushWord();
                ++i;
                continue;
            }
            if (c == '"') { inQuote = true; ++i; continue; }
            if (c == '{') { braceDepth = 1; ++i; continue; }
            if (c == '}') return false;
            curTok.push_back(c);
            ++i;
        } else if (inQuote) {
            if (c == '\\' && i + 1u < n) {
                curTok.push_back(sv[i + 1u]);
                i += 2u;
                continue;
            }
            if (c == '"') {
                inQuote = false;
                if (curTok.empty()) curWords.emplace_back("");
                else flushWord();
                ++i;
                continue;
            }
            curTok.push_back(c);
            ++i;
        } else {
            if (c == '{') { ++braceDepth; curTok.push_back(c); ++i; }
            else if (c == '}') {
                --braceDepth;
                if (braceDepth == 0) {
                    if (curTok.empty()) curWords.emplace_back("");
                    else flushWord();
                } else {
                    curTok.push_back(c);
                }
                ++i;
            } else {
                curTok.push_back(c);
                ++i;
            }
        }
    }
    if (braceDepth != 0 || inQuote) return false;
    flushCmd();
    return true;
}

inline void SplitCpfWsList(std::string_view s, std::vector<std::string>& out) {
    out.clear();
    size_t p = 0u;
    while (p < s.size()) {
        while (p < s.size() && static_cast<unsigned char>(s[p]) <= 0x20u) ++p;
        if (p >= s.size()) break;
        const size_t st = p;
        while (p < s.size() && static_cast<unsigned char>(s[p]) > 0x20u) ++p;
        out.emplace_back(s.substr(st, p - st));
    }
}

inline std::string FindCpfFlag(const std::vector<std::string>& cmd, std::string_view flag) {
    for (size_t i = 1u; i + 1u < cmd.size(); ++i) {
        if (ReaderText::AsciiEqCI(cmd[i], flag)) return cmd[i + 1u];
    }
    return {};
}

inline bool HasCpfFlag(const std::vector<std::string>& cmd, std::string_view flag) {
    for (size_t i = 1u; i < cmd.size(); ++i) {
        if (ReaderText::AsciiEqCI(cmd[i], flag)) return true;
    }
    return false;
}

struct CpfDomain {
    std::string name;
    bool isDefault = false;
    bool isShutoff = false;
    std::vector<std::string> instances;
    std::string powerNet;
    std::string groundNet = "VSS";
    int isoCount = 0;
    int lsCount = 0;
    int retCount = 0;
};

struct CpfSwitch {
    std::string name;
    std::string domain;
    std::string extPowerNet;
};

struct CpfPowerMode {
    std::string name;
    bool isDefault = false;
    std::vector<std::string> domConds; // `PD_CORE@high`, `PD_GPU@off`, ...
};

} // namespace DetailCadenceCpf

inline bool ParseCadenceCommonPowerCpf(
    const uint8_t* data,
    size_t size,
    ParsedEdaBoard& outBoard)
{
    using namespace DetailCadenceCpf;

    std::string_view sv;
    if (!FormatPrologue::PrepareUtf8TextNoNul(data, size, sv, 20u, (32u << 20))) return false;

    std::vector<std::vector<std::string>> cmds;
    if (!SplitCpfTclCommands(sv, cmds) || cmds.empty()) return false;

    std::string cpfVer;
    std::string designName = "soc_top";
    bool sawCpfSignature = false;

    std::vector<std::pair<std::string, std::string>> supplyRails; // (netName, voltageTag)
    std::unordered_map<std::string, size_t> railIdx;
    std::unordered_map<std::string, double> nomCondVoltage;

    std::vector<CpfDomain> domains;
    std::unordered_map<std::string, size_t> domIdx;
    std::vector<CpfSwitch> switches;
    std::vector<CpfPowerMode> modes;

    auto ensureRail = [&](const std::string& net, const std::string& vTag = {}) {
        if (net.empty()) return;
        auto it = railIdx.find(net);
        if (it == railIdx.end() && supplyRails.size() < 32u) {
            railIdx[net] = supplyRails.size();
            supplyRails.emplace_back(net, vTag);
        } else if (it != railIdx.end() && supplyRails[it->second].second.empty() && !vTag.empty()) {
            supplyRails[it->second].second = vTag;
        }
    };

    for (const auto& c : cmds) {
        if (c.empty()) continue;
        const std::string& kw = c[0];

        if (ReaderText::AsciiEqCI(kw, "set_cpf_version")) {
            sawCpfSignature = true;
            if (c.size() >= 2u) cpfVer = c[1];
        } else if (ReaderText::AsciiEqCI(kw, "set_design")) {
            sawCpfSignature = true;
            if (c.size() >= 2u && !c[1].empty() && c[1].front() != '-') designName = c[1];
        } else if (ReaderText::AsciiEqCI(kw, "create_power_nets")) {
            sawCpfSignature = true;
            std::vector<std::string> nets;
            SplitCpfWsList(FindCpfFlag(c, "-nets"), nets);
            const std::string v = FindCpfFlag(c, "-voltage");
            for (const auto& n : nets) ensureRail(n, v.empty() ? "" : (v + "V"));
        } else if (ReaderText::AsciiEqCI(kw, "create_ground_nets")) {
            sawCpfSignature = true;
            std::vector<std::string> nets;
            SplitCpfWsList(FindCpfFlag(c, "-nets"), nets);
            for (const auto& n : nets) ensureRail(n, "0V");
        } else if (ReaderText::AsciiEqCI(kw, "create_nominal_condition")) {
            sawCpfSignature = true;
            const std::string nm = FindCpfFlag(c, "-name");
            double v = 0.0;
            if (!nm.empty() && ReaderText::ParseDoubleSv(FindCpfFlag(c, "-voltage"), v)) {
                nomCondVoltage[nm] = v;
            }
        } else if (ReaderText::AsciiEqCI(kw, "create_power_domain")) {
            std::string nm = FindCpfFlag(c, "-name");
            if (!nm.empty()) sawCpfSignature = true;
            else if (c.size() >= 2u && c[1].front() != '-') nm = c[1];
            if (nm.empty()) return false;

            CpfDomain pd;
            pd.name = nm;
            pd.isDefault = HasCpfFlag(c, "-default");
            pd.isShutoff = !FindCpfFlag(c, "-shutoff_condition").empty();
            SplitCpfWsList(FindCpfFlag(c, "-instances"), pd.instances);
            pd.powerNet = FindCpfFlag(c, "-primary_power_net");
            if (!pd.powerNet.empty()) ensureRail(pd.powerNet);
            if (domIdx.find(pd.name) == domIdx.end() && domains.size() < 32u) {
                domIdx[pd.name] = domains.size();
                domains.push_back(std::move(pd));
            }
        } else if (ReaderText::AsciiEqCI(kw, "update_power_domain")) {
            sawCpfSignature = true;
            const std::string nm = FindCpfFlag(c, "-name");
            const std::string pwr = FindCpfFlag(c, "-primary_power_net");
            const std::string gnd = FindCpfFlag(c, "-primary_ground_net");
            ensureRail(pwr);
            ensureRail(gnd, "0V");
            auto it = domIdx.find(nm);
            if (it != domIdx.end()) {
                if (!pwr.empty()) domains[it->second].powerNet = pwr;
                if (!gnd.empty()) domains[it->second].groundNet = gnd;
            }
        } else if (ReaderText::AsciiEqCI(kw, "create_power_switch_rule")) {
            sawCpfSignature = true;
            CpfSwitch sw;
            sw.name = FindCpfFlag(c, "-name");
            sw.domain = FindCpfFlag(c, "-domain");
            sw.extPowerNet = FindCpfFlag(c, "-external_power_net");
            ensureRail(sw.extPowerNet);
            if (!sw.name.empty() && switches.size() < 32u) switches.push_back(std::move(sw));
        } else if (ReaderText::AsciiEqCI(kw, "create_isolation_rule")) {
            sawCpfSignature = true;
            std::string d = FindCpfFlag(c, "-from");
            if (d.empty()) d = FindCpfFlag(c, "-to");
            if (d.empty()) d = FindCpfFlag(c, "-domains");
            auto it = domIdx.find(d);
            if (it != domIdx.end()) ++domains[it->second].isoCount;
            else if (!domains.empty()) ++domains.front().isoCount;
        } else if (ReaderText::AsciiEqCI(kw, "create_level_shifter_rule")) {
            sawCpfSignature = true;
            std::string d = FindCpfFlag(c, "-from");
            if (d.empty()) d = FindCpfFlag(c, "-to");
            auto it = domIdx.find(d);
            if (it != domIdx.end()) ++domains[it->second].lsCount;
            else if (!domains.empty()) ++domains.front().lsCount;
        } else if (ReaderText::AsciiEqCI(kw, "create_state_retention_rule")) {
            sawCpfSignature = true;
            std::string d = FindCpfFlag(c, "-domain");
            if (d.empty()) d = FindCpfFlag(c, "-domains");
            auto it = domIdx.find(d);
            if (it != domIdx.end()) ++domains[it->second].retCount;
            else if (!domains.empty()) ++domains.front().retCount;
        } else if (ReaderText::AsciiEqCI(kw, "create_power_mode")) {
            sawCpfSignature = true;
            CpfPowerMode pm;
            pm.name = FindCpfFlag(c, "-name");
            pm.isDefault = HasCpfFlag(c, "-default");
            SplitCpfWsList(FindCpfFlag(c, "-domain_conditions"), pm.domConds);
            if (!pm.name.empty() && modes.size() < 24u) modes.push_back(std::move(pm));
        }
    }

    if (!sawCpfSignature || domains.empty()) return false;
    if (supplyRails.empty()) ensureRail("VDD", "1.0V");

    outBoard = ParsedEdaBoard{};
    outBoard.kind = EdaDocKind::KiCadSch;
    const float spanW = std::max(78.0f, static_cast<float>(domains.size()) * 28.0f);

    std::unordered_map<std::string, float> railY;
    for (size_t ri = 0u; ri < supplyRails.size(); ++ri) {
        const float y = 30.0f + static_cast<float>(supplyRails.size() - 1u - ri) * 2.6f;
        railY[supplyRails[ri].first] = y;
        const bool isGnd = ContainsTextCI(supplyRails[ri].first, "VSS") || ContainsTextCI(supplyRails[ri].first, "GND") ||
                           supplyRails[ri].second == "0V";
        const EdaLayerId rLayer = isGnd ? EdaLayerId::BottomCopper
                                        : ((ri % 2u == 0u) ? EdaLayerId::TopCopper : EdaLayerId::InnerCopper);
        outBoard.traces.push_back({ 0.0f, y, spanW, y, 0.36f, rLayer, static_cast<int>(ri + 1u) });
        std::string rLbl = supplyRails[ri].first;
        if (!supplyRails[ri].second.empty()) rLbl += " (" + supplyRails[ri].second + ")";
        outBoard.labels.push_back({ -16.0f, y, 0.88f, EdaLayerId::SchLabel, PathUtils::Utf8ToWide(rLbl) });
    }

    for (size_t di = 0u; di < domains.size(); ++di) {
        const auto& pd = domains[di];
        const float x0 = 2.0f + static_cast<float>(di) * 28.0f;
        const float x1 = x0 + 24.0f;
        const float cx = (x0 + x1) * 0.5f;
        const float yBot = 2.0f, yTop = 22.0f;

        DrawEdaBoxRect(outBoard, x0, yBot, x1, yTop, 0.32f, EdaLayerId::EdgeCuts, static_cast<int>(di + 1u));
        outBoard.labels.push_back({
            x0 + 1.2f, yTop - 2.0f, 1.02f, EdaLayerId::TopSilk,
            PathUtils::Utf8ToWide(pd.name) + (pd.isDefault ? L" [DEF/AON]" : (pd.isShutoff ? L" [PSO]" : L" [DOM]"))
        });

        EdaComponent3D domComp{};
        domComp.refDes = PathUtils::Utf8ToWide(pd.name);
        domComp.value = PathUtils::Utf8ToWide(pd.powerNet.empty() ? "VDD" : pd.powerNet);
        domComp.footprint = L"CPF_POWER_DOMAIN";
        domComp.x = cx;
        domComp.y = (yBot + yTop) * 0.5f;
        domComp.widthMm = 24.0f;
        domComp.lengthMm = 20.0f;
        domComp.heightMm = 1.2f;
        domComp.category = EdaPartCategory::IC_Package;
        outBoard.components.push_back(std::move(domComp));

        bool hasSw = false;
        for (const auto& sw : switches) {
            if (sw.domain == pd.name) {
                hasSw = true;
                const float swY = 25.6f;
                DrawEdaBoxRect(outBoard, cx - 4.8f, swY - 1.8f, cx + 4.8f, swY + 1.8f, 0.24f, EdaLayerId::SchSymbol, static_cast<int>(di + 1u));
                outBoard.labels.push_back({ cx - 4.2f, swY + 0.1f, 0.72f, EdaLayerId::SchLabel, L"PSW:" + PathUtils::Utf8ToWide(sw.name) });
                auto eit = railY.find(sw.extPowerNet);
                if (eit != railY.end()) {
                    outBoard.traces.push_back({ cx, eit->second, cx, swY + 1.8f, 0.28f, EdaLayerId::TopCopper, static_cast<int>(di + 1u) });
                    outBoard.vias.push_back({ cx, eit->second, 0.65f, 0.0f, static_cast<int>(di + 1u) });
                }
                outBoard.traces.push_back({ cx, swY - 1.8f, cx, yTop, 0.28f, EdaLayerId::InnerCopper, static_cast<int>(di + 1u) });
                break;
            }
        }
        if (!hasSw && !pd.powerNet.empty()) {
            auto pit = railY.find(pd.powerNet);
            if (pit != railY.end()) {
                outBoard.traces.push_back({ cx, pit->second, cx, yTop, 0.28f, EdaLayerId::TopCopper, static_cast<int>(di + 1u) });
                outBoard.vias.push_back({ cx, pit->second, 0.65f, 0.0f, static_cast<int>(di + 1u) });
            }
        }

        for (size_t ei = 0u; ei < std::min<size_t>(pd.instances.size(), 3u); ++ei) {
            const float ey = yTop - 5.5f - static_cast<float>(ei) * 4.2f;
            DrawEdaBoxRect(outBoard, x0 + 2.0f, ey - 1.4f, x1 - 2.0f, ey + 1.4f, 0.20f, EdaLayerId::SchSymbol, 0);
            outBoard.labels.push_back({ x0 + 2.8f, ey, 0.78f, EdaLayerId::SchLabel, PathUtils::Utf8ToWide(pd.instances[ei]) });
        }

        float bx = x0 + 1.8f;
        auto drawBadge = [&](const wchar_t* tag, EdaLayerId lyr) {
            DrawEdaBoxRect(outBoard, bx, yBot + 0.8f, bx + 6.4f, yBot + 3.2f, 0.20f, lyr, 0);
            outBoard.labels.push_back({ bx + 0.6f, yBot + 2.0f, 0.68f, lyr, tag });
            bx += 7.2f;
        };
        if (pd.isoCount > 0) drawBadge(L"ISO", EdaLayerId::TopCopper);
        if (pd.lsCount  > 0) drawBadge(L"LVL_SH", EdaLayerId::InnerCopper);
        if (pd.retCount > 0) drawBadge(L"SRPG", EdaLayerId::TopSilk);
    }

    if (!modes.empty()) {
        const float pmTop = -2.5f;
        outBoard.labels.push_back({ 2.0f, pmTop + 1.4f, 0.95f, EdaLayerId::TopSilk, L"CPF Power Modes (domain@nominal_condition)" });
        for (size_t m = 0u; m < modes.size(); ++m) {
            const float ry = pmTop - 2.6f - static_cast<float>(m) * 3.0f;
            outBoard.labels.push_back({
                2.0f, ry, 0.82f, EdaLayerId::SchLabel,
                PathUtils::Utf8ToWide(modes[m].name) + (modes[m].isDefault ? L"*" : L"")
            });
            for (size_t c = 0u; c < modes[m].domConds.size(); ++c) {
                const float cx = 20.0f + static_cast<float>(c) * 18.0f;
                const bool isOff = ContainsTextCI(modes[m].domConds[c], "@off") ||
                                   ContainsTextCI(modes[m].domConds[c], "@shutoff");
                const EdaLayerId cLyr = isOff ? EdaLayerId::BottomSilk : EdaLayerId::TopCopper;
                DrawEdaBoxRect(outBoard, cx, ry - 1.1f, cx + 16.5f, ry + 1.1f, 0.18f, cLyr, 0);
                outBoard.labels.push_back({ cx + 0.8f, ry, 0.70f, cLyr, PathUtils::Utf8ToWide(modes[m].domConds[c]) });
            }
        }
    }

    outBoard.netCount = supplyRails.size() + switches.size();
    wchar_t titleBuf[240] = {};
    swprintf_s(titleBuf, L"Cadence Common Power Format (.cpf%.24ls [%.48hs] — %zu domains, %zu rails, %zu modes)",
               cpfVer.empty() ? L"" : (L" v" + PathUtils::Utf8ToWide(cpfVer)).c_str(),
               designName.c_str(), domains.size(), supplyRails.size(), modes.size());
    outBoard.formatTitle = titleBuf;
    FinalizeBoardBounds(outBoard);
    outBoard.valid = true;
    return !outBoard.traces.empty();
}

} // namespace Formats
