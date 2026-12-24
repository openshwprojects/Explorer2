#pragma once
// What the board / schematic readers produce and EdaViewer draws. No Windows headers: the readers also build
// on Linux (see linux/).
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace Explorer2 {

enum class EdaDocKind : int {
    None = 0,
    KiCadPcb = 1,
    KiCadSch = 2,
    EagleBrd = 3,
    EagleSch = 4,
    GerberLayer = 5,
    ExcellonDrill = 6,
    AutoCadDxf = 7
};

enum class EdaLayerId : uint8_t {
    TopCopper = 0,
    BottomCopper = 1,
    InnerCopper = 2,
    TopSilk = 3,
    BottomSilk = 4,
    EdgeCuts = 5,
    PadsThrough = 6,
    Drills = 7,
    SchWire = 8,
    SchSymbol = 9,
    SchLabel = 10
};

enum class EdaPartCategory : uint8_t {
    GenericSMD = 0,
    IC_Package = 1,
    ResistorSMD = 2,
    CapacitorSMD = 3,
    ElectrolyticCap = 4,
    Connector = 5,
    TransistorSOT = 6,
    DiodeLED = 7,
    Inductor = 8,
    Crystal = 9,
    MountingHole = 10
};

struct EdaTraceSeg {
    float x1 = 0.0f, y1 = 0.0f;
    float x2 = 0.0f, y2 = 0.0f;
    float width = 0.25f;
    EdaLayerId layer = EdaLayerId::TopCopper;
    int netId = 0;
    uint32_t color = 0; // 0xFFRRGGBB in drawings, which have colours of their own; 0: the layer's
};

struct EdaCirclePrim {
    float cx = 0.0f, cy = 0.0f;
    float radius = 1.0f;
    float width = 0.2f;
    bool filled = false;
    EdaLayerId layer = EdaLayerId::TopSilk;
    uint32_t color = 0;
};

struct EdaPoint { float x = 0.0f, y = 0.0f; };

// A filled area of a drawing: rings one after another, each closed by itself; a ring inside another is a hole
struct EdaFillPrim {
    std::vector<EdaPoint> points;
    std::vector<uint32_t> ends; // behind the last point of each ring
    uint32_t color = 0;
    EdaLayerId layer = EdaLayerId::TopCopper;
};

struct EdaPadPrim {
    float x = 0.0f, y = 0.0f;
    float w = 1.2f, h = 1.2f;
    float rotDeg = 0.0f;
    float drill = 0.0f;
    uint8_t shape = 0; // 0=circle, 1=rect, 2=roundrect, 3=oval
    EdaLayerId layer = EdaLayerId::TopCopper;
    std::wstring pinName;
    std::wstring netName;
};

struct EdaViaPrim {
    float x = 0.0f, y = 0.0f;
    float diameter = 0.8f;
    float drill = 0.4f;
    int netId = 0;
    uint32_t color = 0;
};

struct EdaTextLabel {
    float x = 0.0f, y = 0.0f;
    float size = 1.2f;
    EdaLayerId layer = EdaLayerId::TopSilk;
    std::wstring text;
    uint32_t color = 0;
    bool drawn = false; // its letters are among the traces already
    float height = 0.0f; // of its capitals, in board units, with (x, y) on the base line; 0: a small text of one size
    float angle = 0.0f; // degrees, counter-clockwise
    uint8_t align = 0; // (x, y) is at the text's 0: beginning, 1: middle, 2: end
    bool bold = false;
};

// A picture of a drawing, e.g. the logo in a title block
struct EdaImagePrim {
    float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f; // bottom left, top right
    uint32_t w = 0, h = 0;
    std::vector<uint8_t> bgra; // premultiplied, top row first
};

struct EdaComponent3D {
    std::wstring refDes;
    std::wstring value;
    std::wstring footprint;
    float x = 0.0f, y = 0.0f;
    float rotDeg = 0.0f;
    float widthMm = 3.0f;
    float lengthMm = 2.0f;
    float heightMm = 1.2f;
    bool bottomSide = false;
    EdaPartCategory category = EdaPartCategory::GenericSMD;
    int pinCount = 2;
};

struct ParsedEdaBoard {
    std::wstring filePath;
    std::wstring formatTitle;
    EdaDocKind kind = EdaDocKind::None;
    bool valid = false;

    std::vector<EdaTraceSeg> traces;
    std::vector<EdaCirclePrim> circles;
    std::vector<EdaPadPrim> pads;
    std::vector<EdaViaPrim> vias;
    std::vector<EdaTextLabel> labels;
    std::vector<EdaFillPrim> fills;
    std::vector<EdaImagePrim> images;
    std::vector<EdaComponent3D> components;

    float minX = -25.0f, minY = -20.0f;
    float maxX = 25.0f,  maxY = 20.0f;
    size_t netCount = 0;
    const wchar_t* unit = L"mm"; // of the coordinates; empty when a drawing does not say
    uint32_t ground = 0; // 0xFFRRGGBB: a drawing on paper with this colour around it; its bounds are those the reader set
};

} // namespace Explorer2
