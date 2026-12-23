#pragma once
// PcbRndLihata.h — CoralEDA pcb-rnd Lihata Board & Footprint Layout (.lht) Reader
// Parses recursive Lihata trees (`ha:pcb-rnd-board-v*` and `li:pcb-rnd-subcircuit-v*`): `line`, `arc`, `polygon` and
// `text` objects on layers told by their type or their group in the layer stack, padstacks by the number of their
// prototype, and subcircuits (parts), whose objects are in board coordinates and whose origin is marked on a helper layer.
// NOTE: Included inside `namespace Explorer2`. Do NOT add `#include` directives here.

namespace Formats {

namespace DetailPcbRndLht {

struct LhtNode {
    std::string type;
    std::string name;
    std::string textVal;
    bool isContainer = false;
    std::vector<LhtNode> children;

    const LhtNode* FindChild(std::string_view key) const {
        for (const auto& c : children) {
            if (c.name == key) return &c;
        }
        return nullptr;
    }
};

inline bool ParseLhtCoordMm(std::string_view sv, float& outMm) {
    sv = ReaderText::TrimSv(sv);
    if (sv.empty()) return false;
    char buf[64] = {};
    const size_t n = std::min<size_t>(sv.size(), 63u);
    std::memcpy(buf, sv.data(), n);
    char* endp = nullptr;
    const double val = std::strtod(buf, &endp);
    if (endp == buf || !std::isfinite(val)) return false;
    std::string unit = ReaderText::ToLowerAscii(ReaderText::TrimSv(std::string_view(endp)));
    double scale = 1.0;
    if (unit.empty() || unit == "mm") scale = 1.0;
    else if (unit == "mil" || unit == "mils") scale = 0.0254;
    else if (unit == "in" || unit == "inch") scale = 25.4;
    else if (unit == "um") scale = 0.001;
    else if (unit == "nm") scale = 1e-6;
    else if (unit == "cm") scale = 10.0;
    else return false;
    outMm = static_cast<float>(val * scale);
    return true;
}

class LhtParser {
public:
    explicit LhtParser(std::string_view s) : sv_(s) {}

    bool ParseRoot(LhtNode& outRoot) {
        SkipWsAndComments();
        if (!ParseNode(outRoot, 0)) return false;
        SkipWsAndComments();
        return pos_ == sv_.size();
    }

private:
    std::string_view sv_;
    size_t pos_ = 0u;

    void SkipWsAndComments() {
        while (pos_ < sv_.size()) {
            const unsigned char c = static_cast<unsigned char>(sv_[pos_]);
            if (c <= 0x20u || c == ';') { ++pos_; continue; }
            if (c == '#') {
                while (pos_ < sv_.size() && sv_[pos_] != '\n') ++pos_;
                continue;
            }
            break;
        }
    }

    bool ReadWord(std::string& out) {
        out.clear();
        SkipWsAndComments();
        if (pos_ >= sv_.size()) return false;
        if (sv_[pos_] == '{') {
            ++pos_;
            size_t start = pos_;
            int depth = 1;
            while (pos_ < sv_.size() && depth > 0) {
                if (sv_[pos_] == '\\' && pos_ + 1u < sv_.size()) { pos_ += 2u; continue; }
                if (sv_[pos_] == '{') ++depth;
                else if (sv_[pos_] == '}') --depth;
                if (depth > 0) ++pos_;
            }
            if (depth != 0) return false;
            out.assign(sv_.data() + start, pos_ - start);
            ++pos_;
            return true;
        }
        const size_t s = pos_;
        while (pos_ < sv_.size()) {
            const char ch = sv_[pos_];
            if (static_cast<unsigned char>(ch) <= 0x20u || ch == '=' || ch == '{' || ch == '}' || ch == ';' || ch == '#') {
                break;
            }
            ++pos_;
        }
        if (pos_ == s) return false;
        out.assign(sv_.data() + s, pos_ - s);
        return true;
    }

    bool ParseNode(LhtNode& node, int depth) {
        if (depth > 48) return false;
        SkipWsAndComments();
        if (pos_ >= sv_.size() || sv_[pos_] == '}') return false;

        std::string head;
        if (!ReadWord(head)) return false;

        const size_t colon = head.find(':');
        if (colon != std::string::npos &&
            (head.substr(0u, colon) == "ha" || head.substr(0u, colon) == "li" ||
             head.substr(0u, colon) == "te" || head.substr(0u, colon) == "sy" ||
             head.substr(0u, colon) == "ta")) {
            node.type = head.substr(0u, colon);
            node.name = head.substr(colon + 1u);
        } else {
            node.type = "te";
            node.name = std::move(head);
        }

        while (pos_ < sv_.size() && (sv_[pos_] == ' ' || sv_[pos_] == '\t')) ++pos_;
        bool hadEquals = false;
        if (pos_ < sv_.size() && sv_[pos_] == '=') {
            hadEquals = true;
            ++pos_;
        }

        while (pos_ < sv_.size() && (sv_[pos_] == ' ' || sv_[pos_] == '\t')) ++pos_;
        if ((node.type == "ha" || node.type == "li" || node.type == "ta") &&
            !hadEquals && (pos_ < sv_.size() && (sv_[pos_] == '{' || sv_[pos_] == '\n' || sv_[pos_] == '\r'))) {
            SkipWsAndComments();
        }

        if ((node.type == "ha" || node.type == "li" || node.type == "ta") &&
            pos_ < sv_.size() && sv_[pos_] == '{') {
            node.isContainer = true;
            ++pos_;
            while (true) {
                SkipWsAndComments();
                if (pos_ >= sv_.size()) return false;
                if (sv_[pos_] == '}') {
                    ++pos_;
                    break;
                }
                LhtNode child;
                if (!ParseNode(child, depth + 1)) return false;
                if (node.children.size() < 100000u) node.children.push_back(std::move(child));
            }
            return true;
        }

        while (pos_ < sv_.size() && (sv_[pos_] == ' ' || sv_[pos_] == '\t')) ++pos_;
        if (pos_ < sv_.size() && sv_[pos_] == '{') {
            return ReadWord(node.textVal);
        }
        const size_t vs = pos_;
        while (pos_ < sv_.size() && sv_[pos_] != '\n' && sv_[pos_] != '\r' && sv_[pos_] != ';' && sv_[pos_] != '}') {
            if (sv_[pos_] == '#') break;
            ++pos_;
        }
        std::string_view vsv = ReaderText::TrimSv(sv_.substr(vs, pos_ - vs));
        node.textVal.assign(vsv.data(), vsv.size());
        return true;
    }
};

struct PadstackProto {
    float w = 0.0f, h = 0.0f, dx = 0.0f, dy = 0.0f, rotDeg = 0.0f; // size, centre and turn of the shape, y downwards
    float drill = 0.0f;
    bool plated = true;
    uint8_t shape = 0u; // 0=circle, 1=rect, 3=oval
    bool top = false, bottom = false;
};

inline float CoordOf(const LhtNode& n, std::string_view key, float def = 0.0f) {
    const LhtNode* c = n.FindChild(key);
    float v = def;
    return (c && ParseLhtCoordMm(c->textVal, v)) ? v : def;
}
inline float NumberOf(const LhtNode& n, std::string_view key, float def = 0.0f) {
    const LhtNode* c = n.FindChild(key);
    float v = def;
    return (c && ReaderText::ParseFloatSv(c->textVal, v)) ? v : def;
}
inline bool IsSet(const LhtNode* n, std::string_view key) {
    const LhtNode* c = n ? n->FindChild(key) : nullptr;
    return c && ReaderText::TrimSv(c->textVal) == "1";
}
inline std::string TextOf(const LhtNode* n, std::string_view key) {
    const LhtNode* c = n ? n->FindChild(key) : nullptr;
    return c ? c->textVal : std::string();
}
// The number after the last dot of "ps_proto_v6.12" or "subc.274"
inline int IdOf(const std::string& name) {
    const size_t dot = name.find_last_of('.');
    return dot == std::string::npos ? -1 : std::atoi(name.c_str() + dot + 1);
}

using ProtoMap = std::unordered_map<int, PadstackProto>;

// Prototypes go by their number, which has gaps where unused ones were left out. A pad's copper comes from its shape on
// an outer copper layer; mask and paste shapes only when it has no other.
inline ProtoMap ReadPrototypes(const LhtNode& dataNode) {
    ProtoMap out;
    const LhtNode* list = dataNode.FindChild("padstack_prototypes");
    if (!list) return out;
    for (const auto& pn : list->children) {
        PadstackProto pp;
        pp.drill = CoordOf(pn, "hdia");
        const LhtNode* hp = pn.FindChild("hplated");
        pp.plated = !hp || hp->textVal != "0";
        int best = -1;
        if (const auto* shapes = pn.FindChild("shape")) {
            for (const auto& sn : shapes->children) {
                const LhtNode* mask = sn.FindChild("layer_mask");
                const bool copper = IsSet(mask, "copper"), top = IsSet(mask, "top"), bottom = IsSet(mask, "bottom");
                if (copper && top) pp.top = true;
                if (copper && bottom) pp.bottom = true;
                const int rank = copper ? (top ? 3 : (bottom ? 2 : 1)) : 0;
                if (rank <= best) continue;
                PadstackProto one;
                if (const auto* c = sn.FindChild("ps_circ")) {
                    one.w = one.h = CoordOf(*c, "dia");
                    one.dx = CoordOf(*c, "x");
                    one.dy = CoordOf(*c, "y");
                } else if (const auto* l = sn.FindChild("ps_line")) {
                    const float x1 = CoordOf(*l, "x1"), y1 = CoordOf(*l, "y1"), x2 = CoordOf(*l, "x2"), y2 = CoordOf(*l, "y2"), th = CoordOf(*l, "thickness", 0.5f);
                    one.w = std::hypot(x2 - x1, y2 - y1) + th;
                    one.h = th;
                    one.dx = (x1 + x2) * 0.5f;
                    one.dy = (y1 + y2) * 0.5f;
                    one.rotDeg = std::atan2(-(y2 - y1), x2 - x1) * 57.29577951f;
                    one.shape = IsSet(l, "square") ? 1u : 3u;
                } else if (const auto* p = sn.FindChild("ps_poly")) {
                    float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
                    for (size_t k = 0; k + 1u < p->children.size(); k += 2u) {
                        const auto& cx = p->children[k];
                        const auto& cy = p->children[k + 1u];
                        float vx = 0, vy = 0;
                        if (!ParseLhtCoordMm(cx.name.empty() ? cx.textVal : cx.name, vx) || !ParseLhtCoordMm(cy.name.empty() ? cy.textVal : cy.name, vy)) continue;
                        x0 = std::min(x0, vx); x1 = std::max(x1, vx);
                        y0 = std::min(y0, vy); y1 = std::max(y1, vy);
                    }
                    if (x1 > x0 && y1 > y0) {
                        one.w = x1 - x0;
                        one.h = y1 - y0;
                        one.dx = (x0 + x1) * 0.5f;
                        one.dy = (y0 + y1) * 0.5f;
                        one.shape = 1u;
                    }
                }
                if (one.w <= 0.0f || one.h <= 0.0f) continue;
                best = rank;
                pp.w = one.w; pp.h = one.h; pp.dx = one.dx; pp.dy = one.dy; pp.rotDeg = one.rotDeg; pp.shape = one.shape;
            }
        }
        if (pp.w <= 0.0f) pp.w = pp.h = pp.drill;
        out[IdOf(pn.name)] = pp;
    }
    return out;
}

// What a layer is: by the flags of its type (a part's own layers), or of the layer group it belongs to (the board's).
// Returns false for helper layers (a part's origin marks), masks, paste and documentation.
inline bool LayerKind(const LhtNode& layer, const LhtNode* groups, EdaLayerId& out) {
    const LhtNode* holder = &layer;
    const LhtNode* type = layer.FindChild("type");
    if (!type && groups) {
        const std::string g = TextOf(&layer, "group");
        holder = groups->FindChild(g);
        type = holder ? holder->FindChild("type") : nullptr;
    }
    if (!type) return false;
    const bool bottom = IsSet(type, "bottom");
    const std::string purpose = TextOf(holder, "purpose");
    if (IsSet(type, "virtual") || IsSet(type, "misc") || IsSet(type, "mask") || IsSet(type, "paste") || IsSet(type, "doc") || IsSet(type, "substrate")) return false;
    if (IsSet(type, "boundary") || IsSet(type, "outline") || (IsSet(type, "mech") && purpose.find("route") != std::string::npos)) out = EdaLayerId::EdgeCuts;
    else if (IsSet(type, "copper")) out = IsSet(type, "top") ? EdaLayerId::TopCopper : (bottom ? EdaLayerId::BottomCopper : EdaLayerId::InnerCopper);
    else if (IsSet(type, "silk")) out = bottom ? EdaLayerId::BottomSilk : EdaLayerId::TopSilk;
    else return false;
    return true;
}

} // namespace DetailPcbRndLht

inline bool ParsePcbRndLihata(const uint8_t* data, size_t size, ParsedEdaBoard& out) {
    using namespace DetailPcbRndLht;

    std::string_view sv;
    if (!FormatPrologue::PrepareUtf8TextNoNul(data, size, sv, 24u, (32u << 20))) return false;

    LhtNode root;
    LhtParser parser(sv);
    if (!parser.ParseRoot(root) || !root.isContainer) return false;

    // "ha:pcb-rnd-board-v6 { ha:data { .. } }" or "li:pcb-rnd-subcircuit-v6 { ha:subc.0 { .. } }"
    const bool isBoard = ReaderText::StartsWithCI(root.name, "pcb-rnd-board-v");
    const bool isSubc  = ReaderText::StartsWithCI(root.name, "pcb-rnd-subcircuit-v");
    if (!isBoard && !isSubc) return false;

    out = ParsedEdaBoard{};
    out.kind = EdaDocKind::KiCadPcb;
    const LhtNode* stack = root.FindChild("layer_stack");
    const LhtNode* groups = stack ? stack->FindChild("groups") : nullptr;
    bool haveOutline = false;

    // One data block; all coordinates are the board's own, a part's too. Lines the part's origin marks return in *origin.
    auto readData = [&](const LhtNode& node, const LhtNode* layerGroups, const std::string& refdes, bool part, std::pair<float, float>* origin) {
        const ProtoMap protos = ReadPrototypes(node);
        if (const auto* layers = node.FindChild("layers")) {
            for (const auto& lyr : layers->children) {
                const auto* objs = lyr.FindChild("objects");
                if (!objs) continue;
                if (origin && ReaderText::StartsWithCI(lyr.name, "subc-aux")) {
                    for (const auto& o : objs->children) if (TextOf(o.FindChild("attributes"), "subc-role") == "origin") *origin = { CoordOf(o, "x1"), CoordOf(o, "y1") };
                    continue;
                }
                EdaLayerId lid;
                if (!LayerKind(lyr, layerGroups, lid)) continue;
                for (const auto& obj : objs->children) {
                    if (out.traces.size() >= 200000u) break;
                    const float th = std::max(0.05f, CoordOf(obj, "thickness", 0.2f));
                    const size_t before = out.traces.size() + out.circles.size();
                    if (ReaderText::StartsWithCI(obj.name, "line.")) {
                        out.traces.push_back({ CoordOf(obj, "x1"), -CoordOf(obj, "y1"), CoordOf(obj, "x2"), -CoordOf(obj, "y2"), th, lid, 0 });
                    } else if (ReaderText::StartsWithCI(obj.name, "arc.")) {
                        // radii in width and height; angle 0 points to the left and runs towards the bottom (y downwards)
                        const float cx = CoordOf(obj, "x"), cy = -CoordOf(obj, "y"), rx = std::fabs(CoordOf(obj, "width")), ry = std::fabs(CoordOf(obj, "height", rx));
                        const float astart = NumberOf(obj, "astart"), adelta = std::clamp(NumberOf(obj, "adelta"), -360.0f, 360.0f);
                        if (rx <= 0.0f || ry <= 0.0f) continue;
                        if (std::fabs(adelta) >= 359.5f && std::fabs(rx - ry) < 0.01f) {
                            out.circles.push_back({ cx, cy, rx, th, false, lid });
                        } else {
                            const int steps = std::clamp(static_cast<int>(std::ceil(std::fabs(adelta) / 10.0f)), 1, 36);
                            const float a0 = (180.0f + astart) * 0.01745329252f, dA = adelta * 0.01745329252f;
                            for (int k = 0; k < steps; ++k) {
                                const float p = a0 + dA * static_cast<float>(k) / static_cast<float>(steps), q = a0 + dA * static_cast<float>(k + 1) / static_cast<float>(steps);
                                out.traces.push_back({ cx + rx * std::cos(p), cy + ry * std::sin(p), cx + rx * std::cos(q), cy + ry * std::sin(q), th, lid, 0 });
                            }
                        }
                    } else if (ReaderText::StartsWithCI(obj.name, "polygon.")) {
                        // li:geometry { ta:contour { { x; y } .. } ta:hole { .. } }: holes are cut out by a way there and back
                        const LhtNode* geo = obj.FindChild("geometry");
                        if (!geo) continue;
                        std::vector<std::pair<float, float>> ring;
                        for (const auto& loop : geo->children) {
                            const size_t start = ring.size();
                            for (const auto& row : loop.children) {
                                const size_t semi = row.name.find(';');
                                float x = 0, y = 0;
                                if (semi != std::string::npos && ParseLhtCoordMm(std::string_view(row.name).substr(0, semi), x) && ParseLhtCoordMm(std::string_view(row.name).substr(semi + 1), y)) ring.push_back({ x, -y });
                            }
                            if (ring.size() < start + 3u) { ring.resize(start); continue; }
                            ring.push_back(ring[start]);
                            for (size_t k = start; k + 1u < ring.size(); ++k) out.traces.push_back({ ring[k].first, ring[k].second, ring[k + 1u].first, ring[k + 1u].second, 0.1f, lid, 0 });
                            if (start > 0u) ring.push_back(ring[0]);
                        }
                        if (lid != EdaLayerId::EdgeCuts) DetailBoardFabEda::HatchPolygonHorizontal(ring, lid, 0, out);
                    } else if (ReaderText::StartsWithCI(obj.name, "text.")) {
                        std::string text = TextOf(&obj, "string");
                        const size_t var = text.find("%a.parent.refdes%");
                        if (var != std::string::npos) text.replace(var, 17u, refdes);
                        if (!text.empty()) out.labels.push_back({ CoordOf(obj, "x"), -CoordOf(obj, "y"), 1.1f, lid, PathUtils::Utf8ToWide(text) });
                    }
                    if (lid == EdaLayerId::EdgeCuts && out.traces.size() + out.circles.size() > before) haveOutline = true;
                }
            }
        }
        if (const auto* objs = node.FindChild("objects")) {
            for (const auto& obj : objs->children) {
                if (!ReaderText::StartsWithCI(obj.name, "padstack_ref.") || out.pads.size() + out.vias.size() >= 80000u) continue;
                const auto it = protos.find(static_cast<int>(NumberOf(obj, "proto", -1.0f)));
                if (it == protos.end()) continue;
                const PadstackProto& pp = it->second;
                const float px = CoordOf(obj, "x"), py = -CoordOf(obj, "y"), rot = NumberOf(obj, "rot");
                const LhtNode* attr = obj.FindChild("attributes");
                std::string term = TextOf(attr, "term");
                if (term.empty()) term = TextOf(attr, "name");
                if (!part && term.empty() && pp.drill > 0.0f && pp.plated) {
                    out.vias.push_back({ px, py, std::max(pp.w, pp.drill), pp.drill, 0 });
                    continue;
                }
                const bool mirror = IsSet(&obj, "xmirror"), otherSide = IsSet(&obj, "smirror");
                const float r = rot * 0.01745329252f, lx = mirror ? -pp.dx : pp.dx, ly = -pp.dy;
                const bool bottom = (pp.bottom && !pp.top) != otherSide;
                out.pads.push_back({ px + lx * std::cos(r) - ly * std::sin(r), py + lx * std::sin(r) + ly * std::cos(r), pp.w, pp.h,
                                     rot + (mirror ? -pp.rotDeg : pp.rotDeg), pp.drill, pp.shape,
                                     (pp.drill > 0.0f || (pp.top && pp.bottom)) ? EdaLayerId::PadsThrough : (bottom ? EdaLayerId::BottomCopper : EdaLayerId::TopCopper),
                                     PathUtils::Utf8ToWide(term), L"" });
            }
        }
    };

    // The parts: subcircuits among the objects of the data block, or the subcircuits of a footprint file
    std::vector<const LhtNode*> parts;
    if (isBoard) {
        const LhtNode* board = root.FindChild("data");
        if (!board) return false;
        readData(*board, groups, {}, false, nullptr);
        if (const auto* objs = board->FindChild("objects")) for (const auto& o : objs->children) if (ReaderText::StartsWithCI(o.name, "subc.")) parts.push_back(&o);
    } else {
        for (const auto& o : root.children) if (ReaderText::StartsWithCI(o.name, "subc.")) parts.push_back(&o);
    }
    for (const LhtNode* sub : parts) {
        const LhtNode* attr = sub->FindChild("attributes");
        const LhtNode* sd = sub->FindChild("data");
        if (!sd) continue;
        const std::string refdes = TextOf(attr, "refdes");
        const size_t padsBefore = out.pads.size();
        std::pair<float, float> org{ 1e9f, 1e9f };
        readData(*sd, nullptr, refdes, true, &org);
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        size_t onBottom = 0;
        for (size_t k = padsBefore; k < out.pads.size(); ++k) {
            const auto& p = out.pads[k];
            const float half = std::max(p.w, p.h) * 0.5f;
            x0 = std::min(x0, p.x - half); x1 = std::max(x1, p.x + half);
            y0 = std::min(y0, p.y - half); y1 = std::max(y1, p.y + half);
            onBottom += p.layer == EdaLayerId::BottomCopper;
        }
        EdaComponent3D comp{};
        comp.refDes = PathUtils::Utf8ToWide(refdes.empty() ? "U?" : refdes);
        comp.value = PathUtils::Utf8ToWide(TextOf(attr, "value"));
        comp.footprint = PathUtils::Utf8ToWide(TextOf(attr, "footprint"));
        comp.pinCount = static_cast<int>(out.pads.size() - padsBefore);
        comp.bottomSide = onBottom > 0;
        if (org.first < 1e8f) { comp.x = org.first; comp.y = -org.second; }
        else if (x0 < x1) { comp.x = (x0 + x1) * 0.5f; comp.y = (y0 + y1) * 0.5f; }
        if (x0 < x1) { comp.widthMm = x1 - x0; comp.lengthMm = y1 - y0; }
        comp.category = ClassifyComponent(comp.refDes, comp.footprint, comp.widthMm, comp.lengthMm, comp.heightMm, comp.pinCount);
        out.components.push_back(std::move(comp));
    }
    if (out.traces.empty() && out.pads.empty() && out.circles.empty() && out.components.empty() && out.vias.empty()) return false;

    // no outline drawn: the board is its size
    const LhtNode* meta = root.FindChild("meta");
    const LhtNode* area = meta ? meta->FindChild("size") : nullptr;
    if (isBoard && !haveOutline && area) {
        const float w = CoordOf(*area, "x"), h = CoordOf(*area, "y");
        if (w > 0.0f && h > 0.0f) DrawEdaBoxRect(out, 0.0f, -h, w, 0.0f, 0.15f, EdaLayerId::EdgeCuts, 0);
    }

    out.formatTitle = isSubc
        ? L"CoralEDA pcb-rnd Lihata Subcircuit (.lht)"
        : L"CoralEDA pcb-rnd Lihata Board (.lht)";
    FinalizeBoardBounds(out);
    out.valid = true;
    return true;
}

} // namespace Formats
