#include "GeometryToolInputHandler.h"

#include <algorithm>  // for max
#include <cmath>      // for atan2, abs, cos, remainder
#include <memory>     // for __shared_ptr_access, shar...

#include <gdk/gdkkeysyms.h>  // for GDK_KEY_Down, GDK_KEY_Left
#include <glib.h>            // for g_warning

#include "control/Control.h"                 // for Control
#include "control/GeometryToolController.h"  // for GeometryToolController
#include "control/ToolEnums.h"               // for TOOL_HAND, TOOL_HIGHLIGHTER
#include "control/ToolHandler.h"             // for ToolHandler
#include "control/settings/Settings.h"       // for Settings
#include "gui/XournalView.h"                 // for XournalView
#include "gui/inputdevices/InputContext.h"   // for InputContext::DeviceType
#include "gui/inputdevices/InputEvents.h"    // for InputEvent, BUTTON_PRESS_...
#include "gui/scroll/ScrollHandling.h"       // for ScrollHandling
#include "model/Document.h"                  // for Document
#include "model/Element.h"                   // for Element, ELEMENT_STROKE
#include "model/GeometryTool.h"              // for HALF_CM
#include "model/Layer.h"                     // for Layer
#include "model/Snapping.h"                  // for distanceLine
#include "model/Stroke.h"                    // for Stroke
#include "model/XojPage.h"                   // for XojPage

constexpr double MOVE_AMOUNT = HALF_CM / 2.0;
constexpr double MOVE_AMOUNT_SMALL = HALF_CM / 20.0;
constexpr double ROTATE_AMOUNT = M_PI * 5.0 / 180.0;
constexpr double ROTATE_AMOUNT_SMALL = M_PI * 0.2 / 180.0;
constexpr double SCALE_AMOUNT = 1.1;
constexpr double SCALE_AMOUNT_SMALL = 1.01;
constexpr double SNAPPING_DISTANCE_TOLERANCE = 5.0;                 // pt
constexpr double SNAPPING_ROTATION_TOLERANCE = 3.0 * M_PI / 180.0;  // rad

GeometryToolInputHandler::GeometryToolInputHandler(XournalView* xournal, GeometryToolController* controller):
        xournal(xournal), controller(controller) {}

GeometryToolInputHandler::~GeometryToolInputHandler() = default;

auto GeometryToolInputHandler::handle(InputEvent const& event) -> bool {
    if (xournal->getSelection() || xournal->getControl()->getTextEditor()) {
        return false;
    }
    const auto device = event.deviceClass;
    if ((device == INPUT_DEVICE_MOUSE && isBlocked[InputContext::DeviceType::MOUSE]) ||
        ((device == INPUT_DEVICE_PEN || device == INPUT_DEVICE_ERASER) &&
         isBlocked[InputContext::DeviceType::STYLUS]) ||
        (device == INPUT_DEVICE_TOUCHSCREEN && isBlocked[InputContext::DeviceType::TOUCHSCREEN])) {
        return false;  // don't intervene
    }

    switch (device) {
        case INPUT_DEVICE_TOUCHSCREEN:
            // Touch gestures on the geometry tool are handled by GTK4 capture-phase gesture controllers.
            return false;
        case INPUT_DEVICE_PEN:
        case INPUT_DEVICE_MOUSE:
            return this->handlePointer(event);
        case INPUT_DEVICE_ERASER:
        case INPUT_DEVICE_IGNORE:
            // The eraser end and disabled devices have no role on the geometry tool: let the regular tool handle them
            return false;
        default:
            g_warning("Device class %d not handled by geometry tool", event.deviceClass);
            return false;
    }
}

void GeometryToolInputHandler::cancelActiveInput() { this->handScrolling = false; }

auto GeometryToolInputHandler::keyPressed(KeyEvent const& event) -> bool {
    double xdir = 0;
    double ydir = 0;
    double angle = 0.0;
    double scale = 1.0;
    switch (event.keyval) {
        case GDK_KEY_Left:
            xdir = -1;
            break;
        case GDK_KEY_Up:
            ydir = -1;
            break;
        case GDK_KEY_Right:
            xdir = 1;
            break;
        case GDK_KEY_Down:
            ydir = 1;
            break;
        case GDK_KEY_r:
            angle = (event.state & GDK_ALT_MASK) ? -ROTATE_AMOUNT_SMALL : -ROTATE_AMOUNT;
            break;
        case GDK_KEY_R:  // r like "rotate"
            angle = (event.state & GDK_ALT_MASK) ? ROTATE_AMOUNT_SMALL : ROTATE_AMOUNT;
            break;
        case GDK_KEY_s:
            scale = (event.state & GDK_ALT_MASK) ? SCALE_AMOUNT_SMALL : SCALE_AMOUNT;
            break;
        case GDK_KEY_S:
            scale = (event.state & GDK_ALT_MASK) ? 1. / SCALE_AMOUNT_SMALL : 1. / SCALE_AMOUNT;
            break;
        case GDK_KEY_m:
            controller->markOrigin();
            return true;
    }

    if (xdir != 0 || ydir != 0) {
        xoj::util::Point<double> offset;
        const double amount = (event.state & GDK_ALT_MASK) ? MOVE_AMOUNT_SMALL : MOVE_AMOUNT;
        if (event.state & GDK_SHIFT_MASK) {
            double angle = controller->getGeometryTool()->getRotation();
            const double c = std::cos(angle);
            const double s = std::sin(angle);
            offset = {amount * (c * xdir - s * ydir), amount * (s * xdir + c * ydir)};
        } else {
            offset = {amount * xdir, amount * ydir};
        }
        controller->translate(offset);
        return true;
    }

    if (angle != 0) {
        controller->rotate(angle);
        return true;
    }
    if (scale != 1.0) {
        const double h = controller->getGeometryTool()->getHeight() * scale;
        if (h <= getMaxHeight() && h >= getMinHeight()) {
            controller->scale(scale);
            return true;
        }
    }
    return false;
}

void GeometryToolInputHandler::collectSnapLines() {
    const auto page = controller->getPage();

    const Layer* layer = page->getSelectedLayer();
    this->lines.clear();
    Document* doc = xournal->getDocument();
    doc->lock_shared();
    for (const auto& e: layer->getElementsView()) {
        if (e->getType() == ELEMENT_STROKE) {
            auto* s = dynamic_cast<const Stroke*>(e);
            if (s->getPointCount() == 2) {
                lines.emplace_back(s->getPoint(0), s->getPoint(1));
            }
        }
    }
    doc->unlock_shared();
}

void GeometryToolInputHandler::applyPanOffset(xoj::util::Point<double> offset) {
    const auto& origin = controller->getGeometryTool()->getOrigin();
    const auto pos = Point(origin.x + offset.x, origin.y + offset.y);
    double minDist = SNAPPING_DISTANCE_TOLERANCE;
    double diffAngle{NAN};
    for (const auto& [first, second]: lines) {
        const double dist = Snapping::distanceLine(pos, first, second);
        const double angleLine = std::atan2(second.y - first.y, second.x - first.x);
        const double diff = std::remainder(angleLine - controller->getGeometryTool()->getRotation(), M_PI_2);
        if (dist < minDist && std::abs(diff) <= SNAPPING_ROTATION_TOLERANCE) {
            minDist = dist;
            diffAngle = diff;
        }
    }
    if (!std::isnan(diffAngle)) {
        controller->rotate(diffAngle, xoj::util::Point<double>(pos.x, pos.y));
    }
    controller->translate(offset);
}

void GeometryToolInputHandler::sequenceStart(InputEvent const& event) {
    this->priLastPageRel = this->getCoords(event);
    collectSnapLines();
}

void GeometryToolInputHandler::scrollMotion(InputEvent const& event) {
    const xoj::util::Point<double> coords = this->getCoords(event);
    const xoj::util::Point<double> offset = coords - this->priLastPageRel;
    this->priLastPageRel = coords;
    applyPanOffset(offset);
}

auto GeometryToolInputHandler::layoutToPageCoords(xoj::util::Point<double> layoutPos) const
        -> xoj::util::Point<double> {
    const double zoom = xournal->getZoom();
    const auto viewPos = controller->getView()->getPixelPosition();
    return (layoutPos - xoj::util::Point<double>(viewPos.x, viewPos.y)) / zoom;
}

auto GeometryToolInputHandler::getCoords(InputEvent const& event) const -> xoj::util::Point<double> {
    return layoutToPageCoords(event.relative);
}

auto GeometryToolInputHandler::widgetToPageCoords(xoj::util::Point<double> widgetPos) const
        -> xoj::util::Point<double> {
    const auto scroll = xournal->getScrollHandling()->getPosition();
    return layoutToPageCoords(widgetPos + scroll);
}

auto GeometryToolInputHandler::canHandleTouch() const -> bool {
    if (xournal->getSelection() || xournal->getControl()->getTextEditor()) {
        return false;
    }
    auto it = isBlocked.find(InputContext::DeviceType::TOUCHSCREEN);
    return it == isBlocked.end() || !it->second;
}

auto GeometryToolInputHandler::isInsideTool(xoj::util::Point<double> widgetPos) const -> bool {
    const auto coords = widgetToPageCoords(widgetPos);
    return controller->isInsideGeometryTool(coords.x, coords.y, 0.0);
}

void GeometryToolInputHandler::onTouchPanBegin(xoj::util::Point<double> widgetPos) {
    this->touchPanning = true;
    this->priLastPageRel = widgetToPageCoords(widgetPos);
    collectSnapLines();
}

void GeometryToolInputHandler::onTouchPanUpdate(xoj::util::Point<double> widgetPos) {
    if (!this->touchPanning || this->touchTransforming) {
        return;
    }
    const auto coords = widgetToPageCoords(widgetPos);
    const auto offset = coords - this->priLastPageRel;
    this->priLastPageRel = coords;
    applyPanOffset(offset);
}

void GeometryToolInputHandler::onTouchPanEnd() { this->touchPanning = false; }

void GeometryToolInputHandler::onTouchTransformBegin(xoj::util::Point<double> centerWidgetPos) {
    this->touchPanning = false;
    this->touchTransforming = true;
    this->canBlockZoom = true;
    this->lastZoomScrollCenter = widgetToPageCoords(centerWidgetPos);
    this->lastGestureScale = 1.0;
    this->lastGestureAngleDelta = 0.0;
}

void GeometryToolInputHandler::onTouchScaleUpdate(double scale, xoj::util::Point<double> centerWidgetPos) {
    if (!this->touchTransforming || scale <= 0.0) {
        return;
    }

    const auto center = widgetToPageCoords(centerWidgetPos);
    const auto offset = center - this->lastZoomScrollCenter;
    this->lastZoomScrollCenter = center;
    controller->translate(offset);

    const double zoomTriggerThreshold = xournal->getControl()->getSettings()->getTouchZoomStartThreshold();
    const double zoomChangePercentage = std::abs(scale - 1.0) * 100.0;
    const bool zoomGesturesEnabled = xournal->getControl()->getSettings()->isZoomGesturesEnabled();
    if (zoomChangePercentage >= zoomTriggerThreshold && zoomGesturesEnabled) {
        this->canBlockZoom = false;
    }

    const double scaleFactor = scale / this->lastGestureScale;
    this->lastGestureScale = scale;
    const double h = controller->getGeometryTool()->getHeight() * scaleFactor;
    if (!this->canBlockZoom && h <= getMaxHeight() && h >= getMinHeight()) {
        controller->scale(scaleFactor, center);
    }
}

void GeometryToolInputHandler::onTouchRotateUpdate(double angleDelta, xoj::util::Point<double> centerWidgetPos,
                                                   bool secondFingerInside) {
    if (!this->touchTransforming) {
        return;
    }
    const double angleIncrease = angleDelta - this->lastGestureAngleDelta;
    this->lastGestureAngleDelta = angleDelta;
    if (secondFingerInside) {
        const auto center = widgetToPageCoords(centerWidgetPos);
        controller->rotate(angleIncrease, center);
    }
}

void GeometryToolInputHandler::onTouchTransformEnd() {
    this->touchTransforming = false;
    this->canBlockZoom = false;
    this->lastGestureScale = 1.0;
    this->lastGestureAngleDelta = 0.0;
}

void GeometryToolInputHandler::blockDevice(InputContext::DeviceType deviceType) {
    isBlocked[deviceType] = true;
    if (deviceType == InputContext::DeviceType::TOUCHSCREEN) {
        onTouchTransformEnd();
        onTouchPanEnd();
    }
}

void GeometryToolInputHandler::unblockDevice(InputContext::DeviceType deviceType) { isBlocked[deviceType] = false; }
