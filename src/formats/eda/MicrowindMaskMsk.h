#pragma once
// MicrowindMaskMsk.h — Microwind CMOS IC Physical Mask Layout (.msk) Reader
// A Microwind file is plain text, one statement per line, coordinates in lambda with y upwards:
//   VERSION <date>          FIG #<path of the file it was saved to>          BB(xmin,ymin,xmax,ymax)          SIMU #5.00
//   REC(x,y,width,height,LAYER)      a mask box from its lower left corner; NW N-well, DP / DN P+ / N+ diffusion, PO / P2
//                                    polysilicon, CO contact, ME metal 1, VI via, M2..M8 metals, V2..V7 vias between them
//   TITLE x y  #name                 a label, followed by a "$.." line with the simulation property of its node:
//                                    $1 supply, $0 ground, $c clock with its times, $v shown node, $- plain
// MOS transistors are found where polysilicon crosses diffusion.
// NOTE: Included inside `namespace Explorer2`. Do NOT add `#include` directives here.

namespace Formats {

namespace DetailMicrowindMsk {

enum class MskLayerKind : uint8_t { Well = 0, NDiff, PDiff, Poly, Contact, Metal1, Metal2, MetalUpper, Via, Other };

inline MskLayerKind ClassifyMicrowindLayer(const std::string& up, EdaLayerId& outEda) {
    if (up == "NW" || up == "PW") { outEda = EdaLayerId::BottomSilk; return MskLayerKind::Well; }
    if (up == "DN") { outEda = EdaLayerId::InnerCopper; return MskLayerKind::NDiff; }
    if (up == "DP") { outEda = EdaLayerId::SchSymbol; return MskLayerKind::PDiff; }
    if (up == "PO" || up == "P2") { outEda = EdaLayerId::BottomCopper; return MskLayerKind::Poly; }
    if (up == "CO") { outEda = EdaLayerId::PadsThrough; return MskLayerKind::Contact; }
    if (up == "ME" || up == "M1") { outEda = EdaLayerId::TopCopper; return MskLayerKind::Metal1; }
    if (up == "M2") { outEda = EdaLayerId::SchWire; return MskLayerKind::Metal2; }
    if (up.size() == 2 && up[0] == 'M' && up[1] >= '3' && up[1] <= '9') { outEda = EdaLayerId::InnerCopper; return MskLayerKind::MetalUpper; }
    if (up == "VI" || (up.size() == 2 && up[0] == 'V' && up[1] >= '1' && up[1] <= '9')) { outEda = EdaLayerId::PadsThrough; return MskLayerKind::Via; }
    outEda = EdaLayerId::TopSilk; // passivation, options and layers of newer versions: their outline
    return MskLayerKind::Other;
}

struct MskBox {
    MskLayerKind kind = MskLayerKind::Other;
    EdaLayerId edaLayer = EdaLayerId::TopSilk;
    float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
};

// The numbers and the trailing layer code of "(a,b,c,d,CODE)"; how many numbers there were
inline int ReadArgs(std::string_view s, float (&v)[4], std::string& code) {
    const size_t open = s.find('('), close = s.find(')');
    if (open == std::string_view::npos || close == std::string_view::npos || close < open) return -1;
    std::string_view in = s.substr(open + 1, close - open - 1);
    int n = 0;
    while (!in.empty()) {
        const size_t c = in.find(',');
        const std::string_view one = ReaderText::TrimSv(in.substr(0, c));
        float f = 0.0f;
        if (n < 4 && ReaderText::ParseFloatSv(one, f) && std::isfinite(f)) v[n++] = f;
        else if (n == 4 && code.empty()) code = ReaderText::ToUpperAscii(one);
        else return -1;
        in = c == std::string_view::npos ? std::string_view() : in.substr(c + 1);
    }
    return n;
}

} // namespace DetailMicrowindMsk

inline bool ParseMicrowindMaskMsk(
    const uint8_t* data,
    size_t size,
    ParsedEdaBoard& outBoard)
{
    using namespace DetailMicrowindMsk;

    std::string_view sv;
    if (!FormatPrologue::PrepareUtf8TextNoNul(data, size, sv, 16u, (32u << 20))) return false;

    constexpr float kLambdaToMm = 0.4f; // 1 lambda -> 0.4 mm visual scale on IC layout canvas
    outBoard = ParsedEdaBoard{};
    outBoard.kind = EdaDocKind::KiCadPcb;

    std::vector<MskBox> boxes;
    std::set<std::string> signalNames;
    std::string designName;
    bool sawHeader = false, haveBb = false;
    float bb[4] = {};

    size_t pos = 0u;
    std::string_view rawLine;
    struct Label { float x, y; std::string name; char prop; };
    std::vector<Label> labels;
    while (ReaderText::NextLineSv(sv, pos, rawLine)) {
        const std::string_view line = ReaderText::TrimSv(rawLine);
        if (line.empty()) continue;
        if (line.front() == '$') { // the property of the node named by the TITLE before it
            if (!labels.empty() && line.size() >= 2) labels.back().prop = line[1];
            continue;
        }
        if (ReaderText::StartsWithCI(line, "REC(")) {
            float v[4] = {};
            std::string code;
            if (ReadArgs(line, v, code) != 4 || code.empty()) return false;
            MskBox b;
            b.kind = ClassifyMicrowindLayer(code, b.edaLayer);
            b.x0 = std::min(v[0], v[0] + v[2]) * kLambdaToMm;
            b.x1 = std::max(v[0], v[0] + v[2]) * kLambdaToMm;
            b.y0 = std::min(v[1], v[1] + v[3]) * kLambdaToMm;
            b.y1 = std::max(v[1], v[1] + v[3]) * kLambdaToMm;
            if (b.x1 > b.x0 && b.y1 > b.y0 && boxes.size() < 65536u) boxes.push_back(b);
            continue;
        }
        if (ReaderText::StartsWithCI(line, "BB(")) {
            std::string code;
            haveBb = ReadArgs(line, bb, code) == 4;
            sawHeader = true;
            continue;
        }
        std::string_view rem = line, cmd;
        ReaderText::NextTokenSv(rem, cmd);
        if (ReaderText::AsciiEqCI(cmd, "TITLE")) {
            std::string_view tx, ty;
            float x = 0.0f, y = 0.0f;
            if (ReaderText::NextTokenSv(rem, tx) && ReaderText::NextTokenSv(rem, ty) && ReaderText::ParseFloatSv(tx, x) && ReaderText::ParseFloatSv(ty, y)) {
                std::string_view name = ReaderText::TrimSv(rem);
                if (!name.empty() && name.front() == '#') name.remove_prefix(1);
                if (!name.empty() && labels.size() < 20000u) labels.push_back({ x * kLambdaToMm, y * kLambdaToMm, std::string(name), '-' });
            }
        } else if (ReaderText::AsciiEqCI(cmd, "VERSION") || ReaderText::AsciiEqCI(cmd, "SIMU")) {
            sawHeader = true;
        } else if (ReaderText::AsciiEqCI(cmd, "FIG")) {
            sawHeader = true;
            std::string_view path = ReaderText::TrimSv(rem);
            const size_t sl = path.find_last_of("\\/#");
            if (sl != std::string_view::npos) path = path.substr(sl + 1);
            const size_t dot = path.find_last_of('.');
            designName = std::string(path.substr(0, dot));
        } else if (!sawHeader && boxes.empty()) {
            return false; // some other .msk text
        }
    }
    if (boxes.empty() || !sawHeader) return false;

    for (const auto& l : labels) {
        const std::wstring name = PathUtils::Utf8ToWide(l.name);
        outBoard.labels.push_back({ l.x + 0.5f, l.y + 0.4f, 0.85f, EdaLayerId::SchLabel, name });
        // a node with a property, or a one-word name; anything else is a remark on the drawing
        if (l.prop == '-' && l.name.find(' ') != std::string::npos) continue;
        signalNames.insert(l.name);
        outBoard.pads.push_back({ l.x, l.y, 0.90f, 0.90f, 0.0f, 0.0f, 1u, EdaLayerId::TopCopper, name, name });
    }
    if (haveBb && bb[2] > bb[0] && bb[3] > bb[1]) {
        DrawEdaBoxRect(outBoard, bb[0] * kLambdaToMm, bb[1] * kLambdaToMm, bb[2] * kLambdaToMm, bb[3] * kLambdaToMm, 0.28f, EdaLayerId::EdgeCuts, 0);
    }

    // Emit physical mask rectangles, contacts, and vias
    for (const auto& b : boxes) {
        const float cx = (b.x0 + b.x1) * 0.5f, cy = (b.y0 + b.y1) * 0.5f;
        if (b.kind == MskLayerKind::Contact || b.kind == MskLayerKind::Via) {
            const float dia = std::max(0.45f, std::min(b.x1 - b.x0, b.y1 - b.y0));
            outBoard.vias.push_back({ cx, cy, dia, dia * 0.5f, static_cast<int>(b.kind) + 1 });
            DrawEdaBoxRect(outBoard, b.x0, b.y0, b.x1, b.y1, 0.16f, EdaLayerId::TopSilk, 0);
        } else if (b.kind == MskLayerKind::Well || b.kind == MskLayerKind::Other) {
            DrawEdaBoxRect(outBoard, b.x0, b.y0, b.x1, b.y1, 0.18f, b.edaLayer, 0);
        } else {
            DrawEdaBoxRect(outBoard, b.x0, b.y0, b.x1, b.y1, 0.22f, b.edaLayer, static_cast<int>(b.kind) + 1);
            const std::vector<std::pair<float, float>> rectPts = { { b.x0, b.y0 }, { b.x1, b.y0 }, { b.x1, b.y1 }, { b.x0, b.y1 } };
            DetailBoardFabEda::HatchPolygonHorizontal(rectPts, b.edaLayer, static_cast<int>(b.kind) + 1, outBoard);
        }
    }

    // Channels: polysilicon over diffusion. Microwind cuts masks into many boxes, so pieces that touch are one channel.
    size_t mosCount[2] = {};
    std::vector<MskBox> gates, diffusion[2];
    for (const auto& b : boxes) {
        if (b.kind == MskLayerKind::Poly) gates.push_back(b);
        else if (b.kind == MskLayerKind::NDiff) diffusion[0].push_back(b);
        else if (b.kind == MskLayerKind::PDiff) diffusion[1].push_back(b);
    }
    for (int isPmos = 0; isPmos < 2; ++isPmos) {
        if (gates.size() * diffusion[isPmos].size() > 20000000u) continue; // a whole chip: too much to pair up
        std::vector<MskBox> ch;
        for (const auto& po : gates) {
            for (const auto& df : diffusion[isPmos]) {
                if (ch.size() >= 4096u) break;
                MskBox c;
                c.x0 = std::max(po.x0, df.x0); c.x1 = std::min(po.x1, df.x1);
                c.y0 = std::max(po.y0, df.y0); c.y1 = std::min(po.y1, df.y1);
                if (c.x1 > c.x0 + 0.02f && c.y1 > c.y0 + 0.02f) ch.push_back(c);
            }
        }
        for (bool merged = ch.size() < 1024u; merged;) {
            merged = false;
            for (size_t i = 0; i < ch.size(); ++i) for (size_t k = i + 1; k < ch.size();) {
                if (ch[i].x0 <= ch[k].x1 + 0.01f && ch[k].x0 <= ch[i].x1 + 0.01f && ch[i].y0 <= ch[k].y1 + 0.01f && ch[k].y0 <= ch[i].y1 + 0.01f) {
                    ch[i].x0 = std::min(ch[i].x0, ch[k].x0); ch[i].x1 = std::max(ch[i].x1, ch[k].x1);
                    ch[i].y0 = std::min(ch[i].y0, ch[k].y0); ch[i].y1 = std::max(ch[i].y1, ch[k].y1);
                    ch.erase(ch.begin() + static_cast<std::ptrdiff_t>(k));
                    merged = true;
                } else {
                    ++k;
                }
            }
        }
        for (const auto& c : ch) {
            if (outBoard.components.size() >= 2048u) break;
            EdaComponent3D mos;
            mos.refDes = (isPmos ? L"MP" : L"MN") + std::to_wstring(++mosCount[isPmos]);
            wchar_t wlBuf[64] = {};
            swprintf_s(wlBuf, L"%.4g x %.4g lambda", std::max(c.x1 - c.x0, c.y1 - c.y0) / kLambdaToMm, std::min(c.x1 - c.x0, c.y1 - c.y0) / kLambdaToMm);
            mos.value = wlBuf;
            mos.footprint = isPmos ? L"CMOS_PMOS_CH" : L"CMOS_NMOS_CH";
            mos.x = (c.x0 + c.x1) * 0.5f;
            mos.y = (c.y0 + c.y1) * 0.5f;
            mos.widthMm = c.x1 - c.x0;
            mos.lengthMm = c.y1 - c.y0;
            mos.heightMm = 0.4f;
            mos.pinCount = 4;
            mos.category = EdaPartCategory::TransistorSOT;
            outBoard.components.push_back(std::move(mos));
        }
    }

    wchar_t titleBuf[160] = {};
    swprintf_s(titleBuf, L"Microwind CMOS Mask Layout (.msk — %zu boxes, %zu NMOS, %zu PMOS", boxes.size(), mosCount[0], mosCount[1]);
    outBoard.formatTitle = titleBuf + (designName.empty() ? std::wstring() : (L", " + PathUtils::Utf8ToWide(designName))) + L")";
    outBoard.netCount = std::max<size_t>(1u, signalNames.size());
    return true;
}

} // namespace Formats
