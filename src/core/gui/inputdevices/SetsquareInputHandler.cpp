#include "SetsquareInputHandler.h"

#include <memory>  // for __shared_ptr_access, shar...

#include "control/Control.h"               // for Control
#include "control/SetsquareController.h"   // for SetsquareController, HYPOTENUSE
#include "control/ToolEnums.h"             // for TOOL_HAND, TOOL_HIGHLIGHTER
#include "control/ToolHandler.h"           // for ToolHandler
#include "gui/XournalView.h"               // for XournalView
#include "gui/inputdevices/InputEvents.h"  // for InputEvent
#include "model/Setsquare.h"               // for Setsquare::INITIAL_HEIGHT,...

constexpr double MIN_HEIGHT = 4.5;
constexpr double MAX_HEIGHT = 15.0;

SetsquareInputHandler::SetsquareInputHandler(XournalView* xournal, GeometryToolController* controller):
        GeometryToolInputHandler(xournal, controller) {}

SetsquareInputHandler::~SetsquareInputHandler() noexcept = default;

void SetsquareInputHandler::cancelActiveInput() {
    GeometryToolInputHandler::cancelActiveInput();
    auto* setsquareController = static_cast<SetsquareController*>(controller);
    if (setsquareController->existsEdgeStroke()) {
        setsquareController->finalizeEdgeStroke();
    } else if (setsquareController->existsRadialStroke()) {
        setsquareController->finalizeRadialStroke();
    }
}

auto SetsquareInputHandler::handlePointer(InputEvent const& event) -> bool {
    const auto coords = getCoords(event);
    SetsquareController* setsquareController = static_cast<SetsquareController*>(controller);

    // Handle active strokes/scrolling regardless of mid-drag tool changes.
    if (this->handScrolling) {
        if (event.type == MOTION_EVENT) {
            scrollMotion(event);
            return true;
        }
        if (event.type == BUTTON_RELEASE_EVENT || event.type == GRAB_BROKEN_EVENT) {
            this->handScrolling = false;
            return true;
        }
    }
    if (setsquareController->existsEdgeStroke()) {
        if (event.type == MOTION_EVENT) {
            const auto proj = setsquareController->posRelToSide(HYPOTENUSE, coords.x, coords.y).x;
            setsquareController->updateEdgeStroke(proj);
            return true;
        }
        if (event.type == BUTTON_RELEASE_EVENT || event.type == GRAB_BROKEN_EVENT) {
            setsquareController->finalizeEdgeStroke();
            return true;
        }
    } else if (setsquareController->existsRadialStroke()) {
        if (event.type == MOTION_EVENT) {
            setsquareController->updateRadialStroke(coords.x, coords.y);
            return true;
        }
        if (event.type == BUTTON_RELEASE_EVENT || event.type == GRAB_BROKEN_EVENT) {
            setsquareController->finalizeRadialStroke();
            return true;
        }
    }

    const auto toolHandler = xournal->getControl()->getToolHandler();
    switch (toolHandler->getToolType()) {
        case TOOL_HIGHLIGHTER:
        case TOOL_PEN:
            if (event.type == BUTTON_PRESS_EVENT) {
                if (controller->isInsideGeometryTool(coords.x, coords.y, 0) &&
                    setsquareController->posRelToSide(HYPOTENUSE, coords.x, coords.y).y >= -0.5) {
                    // initialize range
                    const auto proj = setsquareController->posRelToSide(HYPOTENUSE, coords.x, coords.y).x;
                    setsquareController->createEdgeStroke(proj);
                    return true;
                } else if (controller->isInsideGeometryTool(coords.x, coords.y, 0) &&
                           (setsquareController->posRelToSide(LEFT_LEG, coords.x, coords.y).y >= -0.5 ||
                            setsquareController->posRelToSide(RIGHT_LEG, coords.x, coords.y).y >= -0.5)) {

                    // initialize point
                    setsquareController->createRadialStroke(coords.x, coords.y);
                    return true;
                } else {
                    return false;
                }
            }
            return false;
        case TOOL_HAND:
            if (event.type == BUTTON_PRESS_EVENT) {
                if (!controller->isInsideGeometryTool(coords.x, coords.y, 0)) {
                    return false;
                }
                sequenceStart(event);
                this->handScrolling = true;
                return true;
            }
            return false;
        default:
            return false;
    }
}

auto SetsquareInputHandler::getMinHeight() const -> double { return MIN_HEIGHT; }
auto SetsquareInputHandler::getMaxHeight() const -> double { return MAX_HEIGHT; }
