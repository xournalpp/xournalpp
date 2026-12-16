#include "ToolEnums.h"

#include <algorithm>  // for find
#include <array>

#include "enums/Action.enum.h"
#include "model/StrokeStyle.h"
#include "util/i18n.h"

namespace {

using xoj::tool::DRAWING_TYPE_COUNT;
using xoj::tool::DrawingTypeSpec;
using xoj::tool::ToolSpec;

constexpr std::array<double, 5> PEN_THICKNESS{0.42, 0.85, 1.41, 2.26, 5.67};
constexpr std::array<double, 5> ERASER_THICKNESS{1.0, 2.83, 8.50, 12.0, 18.0};
constexpr std::array<double, 5> HIGHLIGHTER_THICKNESS{1.0, 2.83, 8.50, 19.84, 30.0};
constexpr std::array<double, 5> LASER_PEN_THICKNESS{0.7, 1.41, 2.4, 4.0, 7.0};

constexpr unsigned int PEN_CAPS = TOOL_CAP_COLOR | TOOL_CAP_SIZE | TOOL_CAP_RULER | TOOL_CAP_RECTANGLE |
                                  TOOL_CAP_ELLIPSE | TOOL_CAP_ARROW | TOOL_CAP_DOUBLE_ARROW | TOOL_CAP_SPLINE |
                                  TOOL_CAP_RECOGNIZER | TOOL_CAP_FILL | TOOL_CAP_LINE_STYLE;

constexpr unsigned int HIGHLIGHTER_CAPS = TOOL_CAP_COLOR | TOOL_CAP_SIZE | TOOL_CAP_RULER | TOOL_CAP_RECTANGLE |
                                          TOOL_CAP_ELLIPSE | TOOL_CAP_ARROW | TOOL_CAP_DOUBLE_ARROW | TOOL_CAP_SPLINE |
                                          TOOL_CAP_RECOGNIZER | TOOL_CAP_FILL;

constexpr std::array<ToolSpec, TOOL_END_ENTRY> TOOL_SPECS{{
        {TOOL_NONE, "none", "", TOOL_CAP_NONE, Colors::black},
        {TOOL_PEN, "pen", N_("Pen"), PEN_CAPS, Colors::xopp_royalblue, PEN_THICKNESS, false, false, false, false, true,
         true, false, false, true},
        {TOOL_ERASER, "eraser", N_("Eraser"), TOOL_CAP_SIZE, Colors::black, ERASER_THICKNESS, false, false, false,
         false, true, true, false, false, false},
        {TOOL_HIGHLIGHTER, "highlighter", N_("Highlighter"), HIGHLIGHTER_CAPS, Colors::yellow, HIGHLIGHTER_THICKNESS,
         false, false, false, false, true, true, false, false, true},
        {TOOL_TEXT, "text", N_("Text"), TOOL_CAP_COLOR | TOOL_CAP_ALIGN | TOOL_CAP_JUSTIFY, Colors::black, std::nullopt,
         false, false, false, false, true, false, false, false, false},
        {TOOL_IMAGE, "image", N_("Image"), TOOL_CAP_NONE, Colors::black, std::nullopt, false, false, false, false, true,
         false, false, false, false},
        {TOOL_SELECT_RECT, "selectRect", N_("Select Rectangle"), TOOL_CAP_NONE, Colors::black, std::nullopt, true, true,
         false, false, false, false, true, false, false},
        {TOOL_SELECT_REGION, "selectRegion", N_("Select Region"), TOOL_CAP_NONE, Colors::black, std::nullopt, true, true,
         false, false, false, false, true, false, false},
        {TOOL_SELECT_MULTILAYER_RECT, "selectMultiLayerRect", N_("Select Rectangle Across Layers"), TOOL_CAP_NONE,
         Colors::black, std::nullopt, true, false, false, false, false, false, true, false, false},
        {TOOL_SELECT_MULTILAYER_REGION, "selectMultiLayerRegion", N_("Select Region Across Layers"), TOOL_CAP_NONE,
         Colors::black, std::nullopt, true, false, false, false, false, false, true, false, false},
        {TOOL_SELECT_OBJECT, "selectObject", N_("Select Object"), TOOL_CAP_NONE, Colors::black, std::nullopt, true, true,
         false, false, false, false, true, false, false},
        {TOOL_PLAY_OBJECT, "playObject", N_("Play Object"), TOOL_CAP_NONE, Colors::black},
        {TOOL_VERTICAL_SPACE, "verticalSpace", N_("Vertical Space"), TOOL_CAP_NONE, Colors::black, std::nullopt, false,
         false, false, false, true, false, false, false, false},
        {TOOL_HAND, "hand", N_("Hand"), TOOL_CAP_NONE, Colors::black, std::nullopt, false, false, false, false, false,
         false, false, false, true},
        {TOOL_DRAW_RECT, "drawRect", N_("Rectangle"), TOOL_CAP_NONE, Colors::black, std::nullopt, false, false, false,
         false, false, false, true, false, true},
        {TOOL_DRAW_ELLIPSE, "drawEllipse", N_("Ellipse"), TOOL_CAP_NONE, Colors::black, std::nullopt, false, false, false,
         false, false, false, true, false, true},
        {TOOL_DRAW_ARROW, "drawArrow", N_("Arrow"), TOOL_CAP_NONE, Colors::black, std::nullopt, false, false, false,
         false, false, false, true, false, true},
        {TOOL_DRAW_DOUBLE_ARROW, "drawDoubleArrow", N_("Double Arrow"), TOOL_CAP_NONE, Colors::black, std::nullopt, false,
         false, false, false, false, false, true, false, true},
        {TOOL_DRAW_COORDINATE_SYSTEM, "drawCoordinateSystem", N_("Coordinate System"), TOOL_CAP_NONE, Colors::black,
         std::nullopt, false, false, false, false, false, false, true, false, true},
        {TOOL_DRAW_SPLINE, "drawSpline", N_("Spline"), TOOL_CAP_NONE, Colors::black, std::nullopt, false, false, false,
         false, false, false, true, true, true},
        {TOOL_SELECT_PDF_TEXT_LINEAR, "selectPdfTextLinear", N_("Select Linear PDF Text"), TOOL_CAP_COLOR,
         Colors::black, std::nullopt, false, false, true, true, false, false, true, false, false},
        {TOOL_SELECT_PDF_TEXT_RECT, "selectPdfTextRect", N_("Select PDF Text in Rectangle"), TOOL_CAP_COLOR,
         Colors::black, std::nullopt, false, false, true, true, true, false, true, false, false},
        {TOOL_LASER_POINTER_PEN, "laserPointerPen", N_("Laser Pointer"), TOOL_CAP_COLOR | TOOL_CAP_SIZE, Colors::red,
         LASER_PEN_THICKNESS, false, false, false, false, false, false, false, false, true},
        {TOOL_LASER_POINTER_HIGHLIGHTER, "laserPointerHighlighter", N_("Laser Highlighter"),
         TOOL_CAP_COLOR | TOOL_CAP_SIZE, Colors::red, HIGHLIGHTER_THICKNESS, false, false, false, false, false, false,
         false, false, true},
        {TOOL_LINK, "link", N_("Link"), TOOL_CAP_NONE, Colors::black, std::nullopt, false, false, false, false, false,
         false, true, false, false},
        {TOOL_LATEX, "latex", N_("LaTeX"), TOOL_CAP_COLOR, Colors::black, std::nullopt, false, false, false, false,
         true, false, false, false, false},
        {TOOL_SMART_SELECT, "smartSelect", N_("Smart Select"), TOOL_CAP_COLOR, Colors::black, std::nullopt, true, true,
         false, true, false, false, true, false, false},
}};

constexpr bool verifyToolSpecs() {
    for (size_t i = 0; i < TOOL_SPECS.size(); ++i) {
        if (static_cast<size_t>(TOOL_SPECS[i].type) != i || TOOL_SPECS[i].name.empty()) {
            return false;
        }
        if (i >= TOOL_PEN && std::string_view(TOOL_SPECS[i].displayName).empty()) {
            return false;
        }
    }
    return true;
}
static_assert(verifyToolSpecs(), "TOOL_SPECS must stay aligned 1:1 with ToolType enum order");

constexpr std::array<DrawingTypeSpec, DRAWING_TYPE_COUNT> DRAWING_TYPE_SPECS{{
        {DRAWING_TYPE_DONT_CHANGE, "dontChange", ""},
        {DRAWING_TYPE_DEFAULT, "default", ""},
        {DRAWING_TYPE_LINE, "line", N_("Line"), true, false},
        {DRAWING_TYPE_RECTANGLE, "rectangle", N_("Rectangle"), true, false},
        {DRAWING_TYPE_ELLIPSE, "ellipse", N_("Ellipse"), true, false},
        {DRAWING_TYPE_ARROW, "arrow", N_("Arrow"), true, false},
        {DRAWING_TYPE_DOUBLE_ARROW, "doubleArrow", N_("Double Arrow"), true, false},
        {DRAWING_TYPE_COORDINATE_SYSTEM, "drawCoordinateSystem", N_("Coordinate System"), true, false},
        {DRAWING_TYPE_SHAPE_RECOGNIZER, "strokeRecognizer", N_("Shape Recognizer"), false, false},
        {DRAWING_TYPE_SPLINE, "spline", N_("Spline"), true, true},
}};

constexpr bool verifyDrawingTypeSpecs() {
    for (size_t i = 0; i < DRAWING_TYPE_SPECS.size(); ++i) {
        if (static_cast<size_t>(DRAWING_TYPE_SPECS[i].type) != i || DRAWING_TYPE_SPECS[i].name.empty()) {
            return false;
        }
    }
    return true;
}
static_assert(verifyDrawingTypeSpecs(), "DRAWING_TYPE_SPECS must stay aligned 1:1 with DrawingType enum order");

}  // namespace

auto toolSizeFromString(const std::string& size) -> ToolSize {
    auto it = std::find(toolSizeNames.begin(), toolSizeNames.end(), size);
    if (it != toolSizeNames.end()) {
        return static_cast<ToolSize>(std::distance(toolSizeNames.begin(), it));
    }
    return TOOL_SIZE_NONE;
}

std::string_view drawingTypeToString(DrawingType type) { return xoj::tool::getDrawingTypeSpec(type).name; }

auto drawingTypeFromString(const std::string& type) -> DrawingType {
    for (const auto& spec: DRAWING_TYPE_SPECS) {
        if (spec.name == type) {
            return spec.type;
        }
    }
    return DRAWING_TYPE_DEFAULT;
}

auto isSelectToolType(ToolType type) -> bool { return xoj::tool::getToolSpec(type).isSelect; }

auto isSelectToolTypeSingleLayer(ToolType type) -> bool { return xoj::tool::getToolSpec(type).isSelectSingleLayer; }

auto isSmartSelectToolType(ToolType type) -> bool { return type == TOOL_SMART_SELECT; }

auto requiresClearedSelection(ToolType type) -> bool {
    return xoj::tool::getToolSpec(type).requiresClearedSelection;
}

std::string_view toolTypeToString(ToolType type) { return xoj::tool::getToolSpec(type).name; }

auto toolTypeFromString(const std::string& type) -> ToolType {
    for (const auto& spec: TOOL_SPECS) {
        if (spec.name == type) {
            return spec.type;
        }
    }
    // recognize previous spelling of Highlighter, V1.0.19 (Dec 2020) and earlier
    if (type == "hilighter") {
        return TOOL_HIGHLIGHTER;
    }
    // recognize previous spelling of Ellipse, V1.1.0+dev (Jan 2021) and earlier
    if (type == "drawCircle") {
        return TOOL_DRAW_ELLIPSE;
    }
    return TOOL_NONE;
}

auto opacityFeatureFromString(const std::string& feature) -> OpacityFeature {
    auto it = std::find(opacityFeatureNames.begin(), opacityFeatureNames.end(), feature);
    if (it != opacityFeatureNames.end()) {
        return static_cast<OpacityFeature>(std::distance(opacityFeatureNames.begin(), it));
    }
    return OPACITY_NONE;
}

auto eraserTypeFromString(const std::string& type) -> EraserType {
    auto it = std::find(eraserTypeNames.begin(), eraserTypeNames.end(), type);
    if (it != eraserTypeNames.end()) {
        return static_cast<EraserType>(std::distance(eraserTypeNames.begin(), it));
    }
    return ERASER_TYPE_NONE;
}

auto strokeTypeToLineStyle(StrokeType type) -> LineStyle {
    switch (type) {
        case STROKE_TYPE_STANDARD:
            return {};
        case STROKE_TYPE_DASHED:
            return StrokeStyle::parseStyle("dash");
        case STROKE_TYPE_DASHDOTTED:
            return StrokeStyle::parseStyle("dashdot");
        case STROKE_TYPE_DOTTED:
            return StrokeStyle::parseStyle("dot");
        default:
            return {};
    }
}

auto strokeTypeFromString(const std::string& type) -> StrokeType {
    auto it = std::find(strokeTypeNames.begin(), strokeTypeNames.end(), type);
    if (it != strokeTypeNames.end()) {
        return static_cast<StrokeType>(std::distance(strokeTypeNames.begin(), it));
    }
    return STROKE_TYPE_NONE;
}

bool xoj::tool::isValidToolType(ToolType type) {
    return type >= TOOL_PEN && static_cast<size_t>(type) < TOOL_END_ENTRY;
}

const xoj::tool::ToolSpec& xoj::tool::getToolSpec(ToolType type) {
    const auto idx = static_cast<size_t>(type);
    if (type >= TOOL_NONE && idx < TOOL_SPECS.size()) {
        return TOOL_SPECS[idx];
    }
    return TOOL_SPECS[TOOL_NONE];
}

const std::array<xoj::tool::ToolSpec, TOOL_END_ENTRY>& xoj::tool::allToolSpecs() { return TOOL_SPECS; }

const xoj::tool::DrawingTypeSpec& xoj::tool::getDrawingTypeSpec(DrawingType type) {
    const auto idx = static_cast<size_t>(type);
    if (type >= DRAWING_TYPE_DONT_CHANGE && idx < DRAWING_TYPE_SPECS.size()) {
        return DRAWING_TYPE_SPECS[idx];
    }
    return DRAWING_TYPE_SPECS[DRAWING_TYPE_DONT_CHANGE];
}

Action xoj::tool::drawingTypeAction(DrawingType type) {
    switch (type) {
        case DRAWING_TYPE_LINE:
            return Action::TOOL_DRAW_LINE;
        case DRAWING_TYPE_RECTANGLE:
            return Action::TOOL_DRAW_RECTANGLE;
        case DRAWING_TYPE_ELLIPSE:
            return Action::TOOL_DRAW_ELLIPSE;
        case DRAWING_TYPE_ARROW:
            return Action::TOOL_DRAW_ARROW;
        case DRAWING_TYPE_DOUBLE_ARROW:
            return Action::TOOL_DRAW_DOUBLE_ARROW;
        case DRAWING_TYPE_COORDINATE_SYSTEM:
            return Action::TOOL_DRAW_COORDINATE_SYSTEM;
        case DRAWING_TYPE_SHAPE_RECOGNIZER:
            return Action::TOOL_DRAW_SHAPE_RECOGNIZER;
        case DRAWING_TYPE_SPLINE:
            return Action::TOOL_DRAW_SPLINE;
        default:
            return Action::ENUMERATOR_COUNT;
    }
}

bool xoj::tool::isPdfSelectionTool(ToolType toolType) { return getToolSpec(toolType).isPdfSelection; }

auto xoj::tool::typeToCapabilities(ToolType type) -> ToolCapabilities {
    return static_cast<ToolCapabilities>(getToolSpec(type).capabilities);
}
