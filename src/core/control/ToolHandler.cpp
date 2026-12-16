#include "ToolHandler.h"

#include <algorithm>  // for clamp
#include <cstdint>    // for uint32_t
#include <cstdio>     // for size_t
#include <optional>   // for nullopt, optional
#include <string>     // for operator==, string, basic_string
#include <utility>    // for move

#include <glib.h>  // for g_warning, g_error

#include "control/Tool.h"  // for Tool, Tool::toolSizes
#include "control/settings/ButtonConfig.h"
#include "control/settings/Settings.h"  // for SElement, Settings
#include "model/StrokeStyle.h"          // for StrokeStyle
#include "model/TextAlignment.h"
#include "util/Assert.h"
#include "util/Color.h"
#include "util/Stacktrace.h"  // for Stac...
#include "util/safe_casts.h"  // for as_unsigned


class LineStyle;


ToolListener::~ToolListener() = default;

ToolHandler::ToolHandler(ToolListener* stateChangeListener, Settings* settings):
        stateChangeListener(stateChangeListener), settings(settings) {
    initTools();
}

class ToolSelectPDFText: public Tool {
public:
    ToolSelectPDFText(std::string name, ToolType type, Color color): Tool(name, type, color, std::nullopt) {
        // The base constructor cannot dispatch the virtual setter. Apply it
        // once more so a marker color without an alpha component gets the
        // default marker opacity.
        setColor(color);
    }

    ~ToolSelectPDFText() override{};

    void setColor(Color color) override {
        if (color.alpha == 0) {
            color.alpha = DEFAULT_SELECT_PDF_TEXT_MARKER_OPACITY;
        }
        Tool::setColor(color);
    }

private:
    static const int DEFAULT_SELECT_PDF_TEXT_MARKER_OPACITY = 60;
};

void ToolHandler::initTools() {
    const auto& specs = xoj::tool::allToolSpecs();
    const auto& noneSpec = specs[TOOL_NONE];
    this->noneTool = std::make_unique<Tool>(std::string(noneSpec.name), noneSpec.type, noneSpec.defaultColor,
                                            noneSpec.defaultThickness);

    for (size_t i = TOOL_PEN; i < TOOL_END_ENTRY; ++i) {
        const auto& spec = specs[i];
        if (spec.isPdfMarker) {
            tools[i - TOOL_PEN] =
                    std::make_unique<ToolSelectPDFText>(std::string(spec.name), spec.type, spec.defaultColor);
        } else {
            tools[i - TOOL_PEN] = std::make_unique<Tool>(std::string(spec.name), spec.type, spec.defaultColor,
                                                         spec.defaultThickness);
        }
    }

    this->toolbarSelectedTool = &getTool(TOOL_PEN);
    this->activeTool = &getTool(TOOL_PEN);
}

ToolHandler::~ToolHandler() {
    // Do not delete settings!
    this->settings = nullptr;
}

void ToolHandler::setEraserType(EraserType eraserType) {
    Tool& tool = this->getTool(TOOL_ERASER);
    tool.setEraserType(eraserType);
    this->stateChangeListener->eraserTypeChanged();
}

void ToolHandler::setButtonEraserType(EraserType eraserType, Button button) {
    Tool* tool = getButtonTool(button);
    xoj_assert(tool);
    tool->setEraserType(eraserType);
}

auto ToolHandler::getEraserType() const -> EraserType {
    // if active tool is eraser get its type
    if (this->activeTool->type == TOOL_ERASER)
        return this->activeTool->getEraserType();
    else  // otherwise get EraserType of Toolbar Eraser
        return this->getTool(TOOL_ERASER).getEraserType();
}

void ToolHandler::selectTool(ToolType type) {
    if (!xoj::tool::isValidToolType(type)) {
        g_warning("unknown tool selected: %i\n", type);
        return;
    }
    this->toolbarSelectedTool = &getTool(type);
    // set activeTool is necessary for fireToolChanged()
    // if called after this method
    // to result in the correct Button shown as active
    this->activeTool = this->toolbarSelectedTool;
}

void ToolHandler::fireToolChanged() const {
    for (auto&& listener: this->toolChangeListeners) { listener(this->activeTool->type); }

    stateChangeListener->toolChanged();
}

void ToolHandler::addToolChangedListener(ToolChangedCallback listener) {
    toolChangeListeners.emplace_back(std::move(listener));
}

auto ToolHandler::getTool(ToolType type) const -> Tool& {
    if (!xoj::tool::isValidToolType(type)) {
        g_warning("ToolHandler::getTool: Invalid tool type %d", static_cast<int>(type));
        return *(this->noneTool);
    }
    return *(this->tools[type - TOOL_PEN]);
}

auto ToolHandler::getActiveTool() const -> Tool* {return this->activeTool; }

auto ToolHandler::getToolType() const -> ToolType {
    Tool* tool = this->activeTool;
    return tool->type;
}

auto ToolHandler::hasCapability(ToolCapabilities cap, SelectedTool selectedTool) const -> bool {
    Tool* tool = getSelectedTool(selectedTool);
    return (tool->capabilities & cap) != 0;
}

auto ToolHandler::isDrawingTool() const -> bool {
    Tool* tool = this->activeTool;
    return tool->isDrawingTool();
}

auto ToolHandler::getSize(SelectedTool selectedTool) const -> ToolSize {
    Tool* tool = getSelectedTool(selectedTool);
    return tool->getSize();
}

auto ToolHandler::getPenSize() const -> ToolSize { return getTool(TOOL_PEN).getSize(); }

auto ToolHandler::getEraserSize() const -> ToolSize { return getTool(TOOL_ERASER).getSize(); }

auto ToolHandler::getHighlighterSize() const -> ToolSize { return getTool(TOOL_HIGHLIGHTER).getSize(); }

void ToolHandler::setPenSize(ToolSize size) {
    getTool(TOOL_PEN).setSize(size);

    if (this->activeTool->type == TOOL_PEN) {
        this->stateChangeListener->toolSizeChanged();
    }
}

void ToolHandler::setEraserSize(ToolSize size) {
    getTool(TOOL_ERASER).setSize(size);

    if (this->activeTool->type == TOOL_ERASER) {
        this->stateChangeListener->toolSizeChanged();
    }
}

void ToolHandler::setHighlighterSize(ToolSize size) {
    getTool(TOOL_HIGHLIGHTER).setSize(size);

    if (this->activeTool->type == TOOL_HIGHLIGHTER) {
        this->stateChangeListener->toolSizeChanged();
    }
}

void ToolHandler::setPenFillEnabled(bool fill) {
    getTool(TOOL_PEN).setFill(fill);

    if (this->activeTool->type == TOOL_PEN) {
        this->stateChangeListener->toolFillChanged();
    }
}

auto ToolHandler::getPenFillEnabled() const -> bool { return getTool(TOOL_PEN).getFill(); }

void ToolHandler::setPenFill(int alpha) { getTool(TOOL_PEN).setFillAlpha(alpha); }

auto ToolHandler::getPenFill() const -> int { return getTool(TOOL_PEN).getFillAlpha(); }

void ToolHandler::setHighlighterFillEnabled(bool fill) {
    getTool(TOOL_HIGHLIGHTER).setFill(fill);

    if (this->activeTool->type == TOOL_HIGHLIGHTER) {
        this->stateChangeListener->toolFillChanged();
    }
}

auto ToolHandler::getHighlighterFillEnabled() const -> bool { return getTool(TOOL_HIGHLIGHTER).getFill(); }

void ToolHandler::setHighlighterFill(int alpha) { getTool(TOOL_HIGHLIGHTER).setFillAlpha(alpha); }

auto ToolHandler::getHighlighterFill() const -> int { return getTool(TOOL_HIGHLIGHTER).getFillAlpha(); }

static void inline setColorAlpha(Tool& tool, int alpha) {
    if (tool.hasCapability(TOOL_CAP_COLOR)) {
        Color color = tool.getColor();
        color.alpha = static_cast<uint8_t>(alpha);
        tool.setColor(color);
    } else {
        g_warning("setColorAlpha : tool='%s' has no color capability!", tool.getName().c_str());
        Stacktrace::printStacktrace();
    }
}

void ToolHandler::setSelectPDFTextMarkerOpacity(int alpha) {
    // Use same marker opacity for 'select linear pdf text' or 'select pdf text in rectangle'
    setColorAlpha(this->getTool(TOOL_SELECT_PDF_TEXT_LINEAR), alpha);
    setColorAlpha(this->getTool(TOOL_SELECT_PDF_TEXT_RECT), alpha);
    setColorAlpha(this->getTool(TOOL_SMART_SELECT), alpha);
}

auto ToolHandler::getSelectPDFTextMarkerOpacity() const -> int {
    // Use same marker opacity for 'select linear pdf text' or 'select pdf text in rectangle'
    return this->getTool(TOOL_SELECT_PDF_TEXT_LINEAR).getColor().alpha;
}

void ToolHandler::setTextAlignment(TextAlignment a) { this->getTool(TOOL_TEXT).setTextAlignment(a); }

auto ToolHandler::getTextAlignment() const -> TextAlignment { return this->getTool(TOOL_TEXT).getTextAlignment(); }

void ToolHandler::setTextJustify(bool j) { this->getTool(TOOL_TEXT).setTextJustify(j); }

auto ToolHandler::getTextJustify() const -> bool { return this->getTool(TOOL_TEXT).getTextJustify(); }

auto ToolHandler::getThickness() const -> double {
    Tool* tool = this->activeTool;
    if (tool->thickness) {
        return tool->thickness.value()[tool->getSize()];
    }

    g_warning("Request size of \"%s\"", tool->getName().c_str());
    return 0;
}

void ToolHandler::setSize(ToolSize size) {
    ToolSize clippedSize = std::clamp(size, TOOL_SIZE_VERY_FINE, TOOL_SIZE_VERY_THICK);
    if (clippedSize != size)
        g_warning("ToolHandler::setSize: Invalid size! %i", size);

    Tool* tool = this->toolbarSelectedTool;
    tool->setSize(clippedSize);
    this->stateChangeListener->toolSizeChanged();
}

void ToolHandler::setButtonSize(ToolSize size, Button button) {
    ToolSize clippedSize = std::clamp(size, TOOL_SIZE_VERY_FINE, TOOL_SIZE_VERY_THICK);
    if (clippedSize != size)
        g_warning("ToolHandler::setSize: Invalid size! %i", size);

    Tool* tool = getButtonTool(button);
    xoj_assert(tool);
    tool->setSize(clippedSize);
}

void ToolHandler::setLineStyle(const LineStyle& style) {
    Tool* tool = this->toolbarSelectedTool;
    tool->setLineStyle(style);
    this->stateChangeListener->toolLineStyleChanged();
}

void ToolHandler::setColor(Color color, bool userSelection) {
    if (this->activeTool != this->toolbarSelectedTool && !this->hasCapability(TOOL_CAP_COLOR, SelectedTool::active)) {
        this->toolbarSelectedTool->setColor(color);
    }
    Tool* tool = this->activeTool;
    int currentAlpha = tool->getColor().alpha;
    tool->setColor(color);
    this->stateChangeListener->toolColorChanged();
    if (userSelection) {
        // ensure that tool color alpha is re-applied on new selected color;
        setColorAlpha(*tool, currentAlpha);
        this->stateChangeListener->changeColorOfSelection();
    }
}

void ToolHandler::setButtonColor(Color color, Button button) {
    Tool* tool = this->getButtonTool(button);
    xoj_assert(tool);
    tool->setColor(color);
}

auto ToolHandler::getColor() const -> Color { return this->activeTool->getColor(); }

auto ToolHandler::getColorMaskAlpha() const -> Color {
    Color c = this->activeTool->getColor();
    c.alpha = 0xff;
    return c;
}

void ToolHandler::setFillEnabled(bool fill) {
    Tool* tool = this->toolbarSelectedTool;
    tool->setFill(fill);
    this->stateChangeListener->toolFillChanged();
}

auto ToolHandler::getFill() const -> int {
    Tool* tool = this->activeTool;
    if (!tool->getFill()) {
        return -1;
    }
    return tool->getFillAlpha();
}

auto ToolHandler::getLineStyle() const -> const LineStyle& {
    Tool* tool = this->activeTool;
    return tool->getLineStyle();
}

auto ToolHandler::getDrawingType(SelectedTool selectedTool) const -> DrawingType {
    Tool* tool = getSelectedTool(selectedTool);
    return tool->getDrawingType();
}

void ToolHandler::setDrawingType(DrawingType drawingType) {
    Tool* tool = this->toolbarSelectedTool;
    tool->setDrawingType(drawingType);
}

void ToolHandler::setButtonDrawingType(DrawingType drawingType, Button button) {
    Tool* tool = getButtonTool(button);
    xoj_assert(tool);
    tool->setDrawingType(drawingType);
}

void ToolHandler::setButtonStrokeType(StrokeType strokeType, Button button) {
    this->setButtonStrokeType(strokeTypeToLineStyle(strokeType), button);
}

void ToolHandler::setButtonStrokeType(const LineStyle& lineStyle, Button button) {
    Tool* tool = getButtonTool(button);
    xoj_assert(tool);
    tool->setLineStyle(lineStyle);
}

auto ToolHandler::getTools() const -> std::array<std::unique_ptr<Tool>, TOOL_COUNT> const& { return tools; }

void ToolHandler::saveState() const {
    SElement& s = settings->getCustomElement("tools");
    s.clear();

    s.setString("current", this->activeTool->getName());

    for (auto&& tool: tools) {
        SElement& st = s.child(tool->getName());
        if (tool->hasCapability(TOOL_CAP_COLOR)) {
            st.setIntHex("color", int(uint32_t(tool->getColor())));
        }

        static constexpr unsigned int SHAPE_CAPS = TOOL_CAP_RULER | TOOL_CAP_RECTANGLE | TOOL_CAP_ELLIPSE |
                                                   TOOL_CAP_ARROW | TOOL_CAP_DOUBLE_ARROW | TOOL_CAP_RECOGNIZER |
                                                   TOOL_CAP_SPLINE;
        if (tool->capabilities & SHAPE_CAPS) {
            st.setString("drawingType", drawingTypeToString(tool->getDrawingType()).data());
        }

        if (tool->hasCapability(TOOL_CAP_SIZE)) {
            std::string value;
            switch (tool->getSize()) {
                case TOOL_SIZE_VERY_FINE:
                    value = "VERY_FINE";
                    break;
                case TOOL_SIZE_FINE:
                    value = "THIN";
                    break;
                case TOOL_SIZE_MEDIUM:
                    value = "MEDIUM";
                    break;
                case TOOL_SIZE_THICK:
                    value = "BIG";
                    break;
                case TOOL_SIZE_VERY_THICK:
                    value = "VERY_BIG";
                    break;
                default:
                    value = "";
            }

            st.setString("size", value);
        }

        if (tool->hasCapability(TOOL_CAP_FILL)) {
            st.setInt("fill", tool->getFill());
            st.setInt("fillAlpha", tool->getFillAlpha());
        }

        if (tool->hasCapability(TOOL_CAP_LINE_STYLE)) {
            st.setString("style", StrokeStyle::formatStyle(tool->getLineStyle()));
        }

        if (tool->type == TOOL_ERASER) {
            if (this->getEraserType() == ERASER_TYPE_DELETE_STROKE) {
                st.setString("type", "deleteStroke");
            } else if (this->getEraserType() == ERASER_TYPE_WHITEOUT) {
                st.setString("type", "whiteout");
            } else  // ERASER_TYPE_DEFAULT
            {
                st.setString("type", "default");
            }
        }

        if (tool->hasCapability(TOOL_CAP_ALIGN)) {
            st.setInt("align", static_cast<int>(tool->getTextAlignment()));
        }

        if (tool->hasCapability(TOOL_CAP_JUSTIFY)) {
            st.setBool("justify", tool->getTextJustify());
        }
    }

    settings->customSettingsChanged();
}

void ToolHandler::loadState() {
    SElement& s = settings->getCustomElement("tools");

    std::string selectedTool;
    if (s.getString("current", selectedTool)) {
        for (auto&& tool: tools) {
            SElement& st = s.child(tool->getName());

            if (selectedTool == tool->getName()) {
                this->activeTool = tool.get();
            }

            int iColor{};
            if (tool->hasCapability(TOOL_CAP_COLOR) && st.getInt("color", iColor)) {
                tool->setColor(Color(as_unsigned(iColor)));
            }

            std::string drawingType;
            if (st.getString("drawingType", drawingType)) {
                tool->setDrawingType(drawingTypeFromString(drawingType));
            }

            int fill = -1;
            if (st.getInt("fill", fill)) {
                tool->setFill(fill);
            }
            int fillAlpha = -1;
            if (st.getInt("fillAlpha", fillAlpha)) {
                tool->setFillAlpha(fillAlpha);
            }

            std::string style;
            if (st.getString("style", style)) {
                tool->setLineStyle(StrokeStyle::parseStyle(style));
            }

            std::string value;
            if (tool->hasCapability(TOOL_CAP_SIZE) && st.getString("size", value)) {
                if (value == "VERY_FINE") {
                    tool->setSize(TOOL_SIZE_VERY_FINE);
                } else if (value == "THIN") {
                    tool->setSize(TOOL_SIZE_FINE);
                } else if (value == "MEDIUM") {
                    tool->setSize(TOOL_SIZE_MEDIUM);
                } else if (value == "BIG") {
                    tool->setSize(TOOL_SIZE_THICK);
                } else if (value == "VERY_BIG") {
                    tool->setSize(TOOL_SIZE_VERY_THICK);
                } else {
                    g_warning("Settings::Unknown tool size: %s\n", value.c_str());
                }
            }

            if (tool->type == TOOL_ERASER) {
                std::string type;

                if (st.getString("type", type)) {
                    if (type == "deleteStroke") {
                        tool->setEraserType(ERASER_TYPE_DELETE_STROKE);
                    } else if (type == "whiteout") {
                        tool->setEraserType(ERASER_TYPE_WHITEOUT);
                    } else {
                        tool->setEraserType(ERASER_TYPE_DEFAULT);
                    }
                }
            }

            int align;
            if (tool->hasCapability(TOOL_CAP_ALIGN) && st.getInt("align", align)) {
                TextAlignment al = static_cast<TextAlignment::Value>(align);
                al.validate();
                tool->setTextAlignment(al);
            }

            bool justify;
            if (tool->hasCapability(TOOL_CAP_JUSTIFY) && st.getBool("justify", justify)) {
                tool->setTextJustify(justify);
            }
        }
    }
}

void ToolHandler::loadButtonSettings() {
    std::vector<Button> buttons{Button::BUTTON_ERASER,     Button::BUTTON_STYLUS_ONE,   Button::BUTTON_STYLUS_TWO,
                                Button::BUTTON_MOUSE_LEFT, Button::BUTTON_MOUSE_MIDDLE, Button::BUTTON_MOUSE_RIGHT,
                                Button::BUTTON_MOUSE_4,    Button::BUTTON_MOUSE_5,      Button::BUTTON_TOUCH};
    ButtonConfig* cfg;
    for (auto b: buttons) {
        cfg = settings->getButtonConfig(b);
        cfg->initButton(this, b);
    }
}

bool ToolHandler::pointActiveToolToButtonTool(Button button) {
    Tool* tool = getButtonTool(button);
    if (!tool || this->activeTool == tool) {
        return false;
    }
    this->activeTool = tool;
    return true;
}

bool ToolHandler::pointActiveToolToToolType(ToolType type) {
    if (!xoj::tool::isValidToolType(type)) {
        g_warning("ToolHandler::pointActiveToolToToolType: Invalid tool type %d", static_cast<int>(type));
        return false;
    }
    if (this->activeTool->type == type) {
        return false;
    }
    this->activeTool = &getTool(type);
    return true;
}

bool ToolHandler::pointActiveToolToToolbarTool() {
    if (this->activeTool == this->toolbarSelectedTool)
        return false;
    this->activeTool = this->toolbarSelectedTool;
    return true;
}

auto ToolHandler::getToolThickness(ToolType type) const -> const double* {
    if (!xoj::tool::isValidToolType(type)) {
        g_warning("ToolHandler::getToolThickness: Invalid tool type %d", static_cast<int>(type));
        return nullptr;
    }
    const auto& thickness = this->tools[type - TOOL_PEN]->thickness;
    return thickness ? thickness->data() : nullptr;
}

/**
 * Change the selection tools capabilities, depending on the selected elements
 */
void ToolHandler::setSelectionEditTools(bool setColor, bool setSize, bool setFill, bool setLineStyle) {
    // For all selection tools, apply the features
    for (auto& t: tools) {
        const ToolType type = t->getToolType();
        if (!isSelectToolType(type)) {
            continue;
        }
        // Smart Select always keeps its PDF marker color capability. Its other
        // editing capabilities follow the currently selected objects.
        const bool smartSelect = isSmartSelectToolType(type);
        t->setCapability(TOOL_CAP_COLOR, smartSelect ? true : setColor);
        t->setCapability(TOOL_CAP_SIZE, setSize);
        t->setCapability(TOOL_CAP_FILL, setFill);
        t->setCapability(TOOL_CAP_LINE_STYLE, setLineStyle);
        t->setSize(TOOL_SIZE_NONE);
        if (!smartSelect) {
            t->setColor(Colors::white);
        }
        t->setFill(false);
    }

    if (isSelectToolType(this->activeTool->type) || this->activeTool->type == TOOL_PLAY_OBJECT) {
        this->stateChangeListener->toolColorChanged();
        this->stateChangeListener->toolSizeChanged();
        this->stateChangeListener->toolFillChanged();
        this->stateChangeListener->toolLineStyleChanged();
        this->fireToolChanged();
    }
}

auto ToolHandler::isSinglePageTool() const -> bool {
    ToolType toolType = this->getToolType();
    if (xoj::tool::getToolSpec(toolType).singlePage) {
        return true;
    }
    if (toolType == TOOL_PEN || toolType == TOOL_HIGHLIGHTER) {
        return xoj::tool::getDrawingTypeSpec(this->getDrawingType()).singlePage;
    }
    return false;
}

auto ToolHandler::acceptsOutOfPageEvents() const -> bool {
    ToolType toolType = this->getToolType();
    if (xoj::tool::getToolSpec(toolType).acceptsOutOfPage) {
        return true;
    }
    if (toolType == TOOL_PEN || toolType == TOOL_HIGHLIGHTER) {
        return xoj::tool::getDrawingTypeSpec(this->getDrawingType()).acceptsOutOfPage;
    }
    return false;
}

auto ToolHandler::supportsTapFilter() const -> bool {
    return xoj::tool::getToolSpec(this->getToolType()).supportsTapFilter;
}

auto ToolHandler::getSelectedTool(SelectedTool selectedTool) const -> Tool* {
    switch (selectedTool) {
        case SelectedTool::active:
            return this->activeTool;
        case SelectedTool::toolbar:
            return this->toolbarSelectedTool;
        default:
            g_error("This button does not exist.");
    }
}

auto ToolHandler::getButtonTool(Button button) const -> Tool* {
    switch (button) {
        case Button::BUTTON_ERASER:
            return this->eraserButtonTool.get();
        case Button::BUTTON_STYLUS_ONE:
            return this->stylusButton1Tool.get();
        case Button::BUTTON_STYLUS_TWO:
            return this->stylusButton2Tool.get();
        case Button::BUTTON_MOUSE_LEFT:
            return this->mouseLeftButtonTool.get();
        case Button::BUTTON_MOUSE_MIDDLE:
            return this->mouseMiddleButtonTool.get();
        case Button::BUTTON_MOUSE_RIGHT:
            return this->mouseRightButtonTool.get();
        case Button::BUTTON_MOUSE_4:
            return this->mouseButton4Tool.get();
        case Button::BUTTON_MOUSE_5:
            return this->mouseButton5Tool.get();
        case Button::BUTTON_TOUCH:
            return this->touchDrawingButtonTool.get();
        default:
            g_error("This button is not defined for ToolHandler.");
    }
}

void ToolHandler::resetButtonTool(ToolType type, Button button) {
    auto t = xoj::tool::isValidToolType(type) ? std::make_unique<Tool>(getTool(type)) : nullptr;
    switch (button) {
        case Button::BUTTON_ERASER:
            this->eraserButtonTool = std::move(t);
            break;
        case Button::BUTTON_STYLUS_ONE:
            this->stylusButton1Tool = std::move(t);
            break;
        case Button::BUTTON_STYLUS_TWO:
            this->stylusButton2Tool = std::move(t);
            break;
        case Button::BUTTON_MOUSE_LEFT:
            this->mouseLeftButtonTool = std::move(t);
            break;
        case Button::BUTTON_MOUSE_MIDDLE:
            this->mouseMiddleButtonTool = std::move(t);
            break;
        case Button::BUTTON_MOUSE_RIGHT:
            this->mouseRightButtonTool = std::move(t);
            break;
        case Button::BUTTON_MOUSE_4:
            this->mouseButton4Tool = std::move(t);
            break;
        case Button::BUTTON_MOUSE_5:
            this->mouseButton5Tool = std::move(t);
            break;
        case Button::BUTTON_TOUCH:
            this->touchDrawingButtonTool = std::move(t);
            break;
        default:
            g_error("This button is not defined for ToolHandler.");
    }
}
