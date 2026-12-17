//
// Created by ulrich on 06.04.19.
//

#include "PenInputHandler.h"

#include <algorithm>  // for max, min
#include <cmath>      // for abs, atan, sqrt
#include <utility>    // for move, exchange

#include <glib.h>     // for gdouble, gint, g_message
#include <gtk/gtk.h>  // for gtk_adjustment_get_value

#include "control/Control.h"                    // for Control
#include "control/ToolEnums.h"                  // for TOOL_HAND, TOOL_IMAGE
#include "control/ToolHandler.h"                // for ToolHandler
#include "control/settings/Settings.h"          // for Settings
#include "control/tools/CursorSelectionType.h"  // for CursorSelectionType
#include "control/tools/EditSelection.h"        // for EditSelection
#include "control/zoom/ZoomControl.h"           // for ZoomControl
#include "gui/Layout.h"                         // for Layout
#include "gui/MainWindow.h"
#include "gui/PageView.h"  // for XojPageView
#include "gui/PdfFloatingToolbox.h"
#include "gui/XournalView.h"            // for XournalView
#include "gui/XournalppCursor.h"        // for XournalppCursor
#include "gui/scroll/ScrollHandling.h"  // for ScrollHandling
#include "gui/widgets/XournalWidget.h"  // for GtkXournal
#include "model/Point.h"                // for Point, Point::NO_PRES...
#include "util/Assert.h"                // for xoj_assert
#include "util/Point.h"                 // for Point
#include "util/Util.h"                  // for execInUiThread
#include "util/safe_casts.h"

#include "AbstractInputHandler.h"  // for AbstractInputHandler
#include "InputContext.h"          // for InputContext
#include "PositionInputData.h"     // for PositionInputData
#include "config-debug.h"          // for DEBUG_INPUT

#define WIDGET_SCROLL_BORDER 25

PenInputHandler::PenInputHandler(InputContext* inputContext): AbstractInputHandler(inputContext) {}

PenInputHandler::~PenInputHandler() {
    this->leaveScrollTimer.cancel();
    this->aliveFlag.invalidate();
}

void PenInputHandler::updateLastEvent(InputEvent const& event) {
    if (!event) {
        return;
    }
    this->updateLastEvent(event, getPageAtCurrentPosition(event));
}

void PenInputHandler::updateLastEvent(InputEvent const& event, XojPageView* currentPage) {
    if (!event) {
        return;
    }
    this->lastEvent = event;
    if (currentPage) {
        this->lastHitEvent = event;
    }
}

bool PenInputHandler::isActiveFreehandStroke() const {
    if (!this->deviceClassPressed || !this->inputRunning || this->temporaryPan || this->inputStartedOutsidePageArea) {
        return false;
    }
    auto* view = this->inputContext ? this->inputContext->getView() : nullptr;
    if (!view || view->isPickingColor() || this->inputContext->getXournal()->selection != nullptr) {
        return false;
    }
    ToolHandler* toolHandler = this->inputContext->getToolHandler();
    if (!toolHandler) {
        return false;
    }
    const ToolType tt = toolHandler->getToolType();
    if (tt == TOOL_PEN || tt == TOOL_HIGHLIGHTER) {
        const DrawingType dt = toolHandler->getDrawingType();
        return dt == DRAWING_TYPE_DEFAULT || dt == DRAWING_TYPE_SHAPE_RECOGNIZER;
    }
    return tt == TOOL_ERASER || tt == TOOL_LASER_POINTER_PEN || tt == TOOL_LASER_POINTER_HIGHLIGHTER;
}

void PenInputHandler::cancelActiveInput() {
    this->leaveScrollTimer.cancel();
    this->scrollOffsetVector = xoj::util::Point<double>(0., 0.);
    this->scrollDispatchPending = false;

    const bool hadActiveSequence =
            this->deviceClassPressed || this->inputRunning || this->sequenceStartPage != nullptr || this->temporaryPan;
    if (hadActiveSequence) {
        const DeviceId deviceId = this->lastEvent.deviceId;
        if (XojPageView* page = this->sequenceStartPage ? this->sequenceStartPage :
                                                          this->getPageAtCurrentPosition(this->lastEvent)) {
            page->onSequenceCancelEvent(deviceId);
        }
        if (auto* view = this->inputContext ? this->inputContext->getView() : nullptr) {
            view->getCursor()->setMouseDown(false);
            view->getCursor()->setTemporaryHand(view->isSpacePanHeld());
        }
    }

    this->deviceClassPressed = false;
    this->inputRunning = false;
    this->temporaryPan = false;
    this->inputStartedOutsidePageArea = false;
    this->sequenceStartPage = nullptr;
    this->modifier2 = false;
    this->modifier3 = false;
    this->modifier4 = false;
    this->modifier5 = false;
}

void PenInputHandler::handleScrollEvent(InputEvent const& event) {
    // use root coordinates as reference point because
    // scrolling changes window relative coordinates
    // see github Gnome/evince@1adce5486b10e763bed869

    // GTK handles event compression/filtering differently between versions - this may be needed on certain hardware/GTK
    // combinations.
    if (std::abs((this->scrollStartPosition.x - event.absolute.x)) < 0.1 &&
        std::abs((this->scrollStartPosition.y - event.absolute.y)) < 0.1) {
        return;
    }

    this->scrollOffsetVector += this->scrollStartPosition - event.absolute;
    this->scrollStartPosition = event.absolute;

    if (!this->scrollDispatchPending) {
        this->scrollDispatchPending = true;
        Util::execInUiThread([this, alive = this->aliveFlag.token()]() {
            if (!alive) {
                return;
            }
            const auto offset = std::exchange(this->scrollOffsetVector, xoj::util::Point<double>(0., 0.));
            this->scrollDispatchPending = false;
            if (auto* xournal = this->inputContext ? this->inputContext->getXournal() : nullptr;
                xournal && xournal->layout) {
                xournal->layout->scrollRelative(offset.x, offset.y);
            }
        });
    }
}

auto PenInputHandler::actionStart(InputEvent const& event) -> bool {
    this->inputContext->focusWidget();

    this->lastActionStartTimeStamp = event.timestamp;
    this->sequenceStartPosition = event.absolute;

    XojPageView* currentPage = this->getPageAtCurrentPosition(event);
    // set reference data for handling of entering/leaving page
    this->updateLastEvent(event, currentPage);

    // Change the tool depending on the key
    if (!changeTool(event))
        return false;

    this->temporaryPan = this->inputContext->getView()->isSpacePanHeld();
    if (this->temporaryPan) {
        this->inputRunning = true;
        this->penInWidget = true;
        this->scrollStartPosition = event.absolute;
        auto* cursor = this->inputContext->getView()->getCursor();
        cursor->setTemporaryHand(true);
        cursor->setMouseDown(true);
        return true;
    }

    this->inputContext->getView()->getControl()->getWindow()->getPdfToolbox()->hide();

    // Used for pressure inference
    this->lastPressure = 0.0;

    ToolHandler* toolHandler = this->inputContext->getToolHandler();

    ToolType toolType = toolHandler->getToolType();

    if (toolType != TOOL_IMAGE) {
        // Flag running input
        this->inputRunning = true;
    } else {
        this->deviceClassPressed = false;
    }

    this->penInWidget = true;
    this->sequenceStartPage = currentPage;

    GtkXournal* xournal = this->inputContext->getXournal();

    // hand tool don't change the selection, so you can scroll e.g. with your touchscreen without remove the selection
    bool changeSelection = xournal->selection && toolType != TOOL_HAND;
    if ((event.state & GDK_SHIFT_MASK)) {
        // When tap single selection is enabled
        if (toolHandler->supportsTapFilter() && inputContext->getSettings()->getStrokeFilterEnabled()) {
            changeSelection = false;
        }
        // Selection tools does not change selection with Shift pressed
        if (isSelectToolTypeSingleLayer(toolType) && !isSmartSelectToolType(toolType)) {
            changeSelection = false;
        }
    }
    if (changeSelection) {
        EditSelection* selection = xournal->selection;

        XojPageView* view = selection->getView();
        PositionInputData selectionPos = this->getInputDataRelativeToCurrentPage(view, event);

        // Check if event modifies selection instead of page
        CursorSelectionType selType =
                selection->getSelectionTypeForPos(selectionPos.x, selectionPos.y, xournal->view->getZoom());
        if (selType) {

            if (selType == CURSOR_SELECTION_MOVE && modifier3) {
                selection->copySelection();
            }

            xournal->view->getCursor()->setMouseDown(true);
            xournal->selection->mouseDown(selType, selectionPos.x, selectionPos.y);
            return true;
        }
        if (currentPage) {
            if (!isSmartSelectToolType(toolHandler->getToolType())) {
                xournal->view->clearSelection();
                changeTool(event);
            }
            // stop early to prevent drawing when clicking outside of the selection with the intention of deselecting
            if (toolHandler->isDrawingTool()) {
                return true;
            }
        }
    }

    if (!currentPage && toolHandler->pointActiveToolToToolType(TOOL_HAND)) {
        // If the input starts outside a page, we make it act as hand tool instead.
        this->inputStartedOutsidePageArea = true;
        toolHandler->fireToolChanged();
    }

    // By this point the tool may have changed due either `changeTool` or `pointActiveToolToToolType` above.
    toolType = toolHandler->getToolType();

    // Save the starting offset when hand-tool is selected to get a reference for the scroll-offset
    if (toolType == TOOL_HAND) {
        this->scrollStartPosition = event.absolute;
    }

    XournalppCursor* cursor = xournal->view->getCursor();
    cursor->setMouseDown(true);

    // Forward event to page
    if (currentPage) {
        PositionInputData pos = this->getInputDataRelativeToCurrentPage(currentPage, event);
        if (pos.pressure != Point::NO_PRESSURE) {
            pressureMode = PressureMode::DEVICE_PRESSURE;
        } else if (this->inputContext->getSettings()->isPressureGuessingEnabled()) {
            pressureMode = PressureMode::INFERRED_PRESSURE;
        } else {
            pressureMode = PressureMode::NO_PRESSURE;
        }
        pos.pressure = this->filterPressure(pos, currentPage);

        return currentPage->onButtonPressEvent(pos);
    }

    return true;
}

double PenInputHandler::inferPressureValue(PositionInputData const& pos, XojPageView* page) {
    PositionInputData lastPos = getInputDataRelativeToCurrentPage(page, this->lastEvent);

    double dt = (pos.timestamp - lastPos.timestamp) / 10.0;
    double distance = xoj::util::Point<double>(pos.x, pos.y).distance(xoj::util::Point<double>(lastPos.x, lastPos.y));
    double inverseSpeed = dt / (distance + 0.001);

    // This doesn't have to be exact. Arctan is used here for its sigmoid-like shape,
    // so that lim inverseSpeed->infinity (newPressure) is some finite value.
    double newPressure = 3.142 / 2.0 + std::atan(inverseSpeed * 3.14 - 1.3);

    // This weighted average both smooths abrupt changes in newPressure caused
    // by changes to inverseSpeed and causes an initial increase in pressure.
    newPressure = std::min(newPressure, 2.0) / 5.0 + this->lastPressure * 4.0 / 5.0;

    // Handle the single-point case.
    if (distance == 0) {
        newPressure = std::sqrt(dt / 10.0) - 0.1;
    }

    this->lastPressure = newPressure;

    // Final pressure tweaks...
    return (newPressure * 1.1 + 0.8) / 2.0;
}

double PenInputHandler::filterPressure(PositionInputData const& pos, XojPageView* page) {
    if (pressureMode == PressureMode::NO_PRESSURE) {
        return Point::NO_PRESSURE;
    }

    double filteredPressure;
    if (pressureMode == PressureMode::INFERRED_PRESSURE) {
        filteredPressure = inferPressureValue(pos, page);
    } else {
        xoj_assert(pressureMode == PressureMode::DEVICE_PRESSURE);
        /**
         * On some devices, the pressure value of some events is missing. Use the last recorded pressure value then.
         */
        if (pos.pressure == Point::NO_PRESSURE) {
            g_debug("Pressure-sensitive device omitted pressure this time");
            filteredPressure = lastPressure;
        } else {
            filteredPressure = pos.pressure;
            lastPressure = pos.pressure;  // Record in case the pressure value is omitted in the next event
        }
    }

    Settings* settings = this->inputContext->getSettings();
    xoj_assert(settings->getMinimumPressure() >= 0.01);
    return std::max(settings->getMinimumPressure(), filteredPressure * settings->getPressureMultiplier());
}

bool PenInputHandler::isCurrentTapSelection(InputEvent const& event) const {
    if (sequenceStartPage && (event.state & GDK_SHIFT_MASK) && sequenceStartPage->isConnectingTap()) {
        return false;  // Explicit Shift-click ink takes precedence over optional tap-to-select.
    }
    if (!inputContext->getToolHandler()->supportsTapFilter()) {
        return false;
    }

    auto* settings = inputContext->getSettings();
    if (!settings->getStrokeFilterEnabled()) {
        return false;
    }

    int tapMaxDuration = 0, filterRepetitionTime = 0;
    double tapMaxDistance = NAN;  // in mm

    settings->getStrokeFilter(&tapMaxDuration, &tapMaxDistance, &filterRepetitionTime);

    const double dpmm = inputContext->getView()->getControl()->getZoomControl()->getZoom100Value() *
                        Util::DPI_NORMALIZATION_FACTOR / 25.4;
    const double dist = this->sequenceStartPosition.distance(event.absolute);

    const bool noMovement = dist < tapMaxDistance * dpmm;
    const bool fastEnoughTap = event.timestamp - this->lastActionStartTimeStamp < as_unsigned(tapMaxDuration);
    const bool notAnAftershock = event.timestamp - this->lastActionEndTimeStamp > as_unsigned(filterRepetitionTime);

    auto* selection = inputContext->getView()->getSelection();
    const bool notInSelectionDeleteButton = !selection || !selection->isDeleting();

    return noMovement && fastEnoughTap && notAnAftershock && notInSelectionDeleteButton;
}

auto PenInputHandler::actionMotion(InputEvent const& event) -> bool {
    if (this->temporaryPan) {
        this->updateLastEvent(event, nullptr);
        if (this->deviceClassPressed) {
            this->handleScrollEvent(event);
        }
        return true;
    }

    if (!this->penInWidget) {
        /*
         * Workaround for misbehaving devices where Enter events are not published every time
         * This is required to disable outside scrolling again
         */
        gdouble eventX = event.relative.x;
        gdouble eventY = event.relative.y;

        GtkAdjustment* adjHorizontal = this->inputContext->getScrollHandling()->getHorizontal();
        GtkAdjustment* adjVertical = this->inputContext->getScrollHandling()->getVertical();
        double h = gtk_adjustment_get_value(adjHorizontal);
        double v = gtk_adjustment_get_value(adjVertical);
        eventX -= h;
        eventY -= v;

        GtkWidget* widget = this->inputContext->getView()->getWidget();
        gint width = gtk_widget_get_width(widget);
        gint height = gtk_widget_get_height(widget);

        if (eventX > WIDGET_SCROLL_BORDER && eventY > WIDGET_SCROLL_BORDER && eventX < width - WIDGET_SCROLL_BORDER &&
            eventY < height - WIDGET_SCROLL_BORDER) {
            this->penInWidget = true;
            this->leaveScrollTimer.cancel();
        }
    }

    GtkXournal* xournal = this->inputContext->getXournal();
    ToolHandler* toolHandler = this->inputContext->getToolHandler();

    // If this is a drag starting outside the page area, we'd have set active tool to HAND.
    // In this case we don't want changeTool to change it back to the toolbar / button tool.
    if (!event.isBacklog && !this->inputStartedOutsidePageArea) {
        this->changeTool(event);
    }

    if (toolHandler->getToolType() == TOOL_HAND) {
        if (!this->deviceClassPressed && !event.isBacklog) {
            // Hover feedback (PDF links) for the Hand tool too
            auto* previous = getPageAtCurrentPosition(this->lastEvent);
            auto* current = getPageAtCurrentPosition(event);
            if (previous && previous != current) {
                previous->clearHover(true);
            }
            if (current) {
                current->updateHover(getInputDataRelativeToCurrentPage(current, event));
            }
            this->updateLastEvent(event, current);
        } else {
            this->updateLastEvent(event);
        }
        if (this->deviceClassPressed) {
            this->handleScrollEvent(event);
            return true;
        }
        return false;
    }

    XojPageView* precomputedCurrentPage = nullptr;
    bool hasPrecomputedCurrentPage = false;
    if (!this->deviceClassPressed && !event.isBacklog) {
        auto* previous = getPageAtCurrentPosition(this->lastEvent);
        auto* current = getPageAtCurrentPosition(event);
        precomputedCurrentPage = current;
        hasPrecomputedCurrentPage = true;
        if (previous && previous != current) {
            previous->clearHover(true);
        }
        if (current) {
            current->updateHover(getInputDataRelativeToCurrentPage(current, event));
        }
    }

    bool isShiftDown = (event.state & GDK_SHIFT_MASK);
    bool handleSelectionMove = xournal->selection != nullptr;

    // Smart Select uses an existing selection only when the press actually
    // hit one of its handles.  Otherwise the selection is retained for a
    // Shift-aggregate rectangle (or discarded when the Smart gesture commits
    // another route), and page routing must receive the motion.
    if (xournal->selection && isSmartSelectToolType(toolHandler->getToolType()) && this->deviceClassPressed &&
        !xournal->selection->isMoving()) {
        handleSelectionMove = false;
    }

    if (xournal->selection && isSelectToolTypeSingleLayer(toolHandler->getToolType()) &&
        !xournal->selection->isMoving()) {
        if (isShiftDown || this->deviceClassPressed) {
            handleSelectionMove = false;
            // Cursor mode to match the multiple-selection mode
            xournal->view->getCursor()->setMouseSelectionType(CURSOR_SELECTION_NONE);
        }
    }

    if (handleSelectionMove) {
        EditSelection* selection = xournal->selection;
        XojPageView* view = selection->getView();

        PositionInputData pos = this->getInputDataRelativeToCurrentPage(view, event);

        if (xournal->selection->isMoving()) {
            selection->mouseMove(pos.x, pos.y, pos.isAltDown(), pos.isShiftDown());
        } else if (!isShiftDown) {
            CursorSelectionType selType = selection->getSelectionTypeForPos(pos.x, pos.y, xournal->view->getZoom());
            xournal->view->getCursor()->setMouseSelectionType(selType);
        }
        this->updateLastEvent(event);
        return true;
    }

    const bool singlePageTool = toolHandler->isSinglePageTool();
    XojPageView* currentPage = nullptr;
    bool stayedOnActivePage = false;

    if (this->deviceClassPressed && this->sequenceStartPage && !singlePageTool &&
        this->sequenceStartPage->isVisible() &&
        this->sequenceStartPage->containsPoint(round_cast<int>(event.relative.x), round_cast<int>(event.relative.y),
                                               false)) {
        currentPage = this->sequenceStartPage;
        stayedOnActivePage = true;
    } else {
        currentPage = hasPrecomputedCurrentPage ? precomputedCurrentPage : getPageAtCurrentPosition(event);
    }

    if (!singlePageTool && !stayedOnActivePage) {
        XojPageView* lastEventPage = getPageAtCurrentPosition(this->lastEvent);
        XojPageView* lastHitEventPage = getPageAtCurrentPosition(this->lastHitEvent);
        /*
         * Get all events where the input sequence moved from one page to another without stopping the input.
         * Only trigger once the new page was entered to ensure that an input device can leave the page temporarily.
         * For these events we need to fake an end point in the old page and a start point in the new page.
         */
        if (this->deviceClassPressed && currentPage && currentPage != sequenceStartPage && lastHitEventPage) {
#ifdef DEBUG_INPUT
            g_message("PenInputHandler: Start new input on switching page...");
#endif
            this->actionEnd(this->lastHitEvent);
            this->updateLastEvent(event, currentPage);

            bool result = this->actionStart(event);
            this->updateLastEvent(event, currentPage);
            return result;
        }
        /*
         * Get all events where the input sequence started outside of a page and moved into one.
         * For these events we need to fake a start point in the current page.
         */
        if (this->deviceClassPressed && currentPage && !lastEventPage && !lastHitEventPage) {
#ifdef DEBUG_INPUT
            g_message("PenInputHandler: Start new input on entering page...");
#endif
            bool result = this->actionStart(event);
            this->updateLastEvent(event, currentPage);
            return result;
        }
    }

    // Update the cursor
    if (!event.isBacklog) {
        xournal->view->getCursor()->setInsidePage(currentPage != nullptr);
    }

    // Selections and single-page elements will always work on one page so we need to handle them differently
    if (this->sequenceStartPage && singlePageTool) {
        // Relay the event to the page
        PositionInputData pos = getInputDataRelativeToCurrentPage(sequenceStartPage, event);

        if (!toolHandler->acceptsOutOfPageEvents()) {
            // Enforce input to stay within page
            pos.x = std::clamp(pos.x, 0.0, static_cast<double>(sequenceStartPage->getDisplayWidth()));
            pos.y = std::clamp(pos.y, 0.0, static_cast<double>(sequenceStartPage->getDisplayHeight()));
        }

        pos.pressure = this->filterPressure(pos, sequenceStartPage);

        bool result = sequenceStartPage->onMotionNotifyEvent(pos);

        this->updateLastEvent(event, currentPage);  // Update the last position of the input device
        return result;
    }

    if (currentPage && this->penInWidget) {
        // Relay the event to the page
        PositionInputData pos = getInputDataRelativeToCurrentPage(currentPage, event);
        pos.pressure = this->filterPressure(pos, currentPage);

        bool result = currentPage->onMotionNotifyEvent(pos);

        this->updateLastEvent(event, currentPage);  // Update the last position of the input device
        return result;
    }

    this->updateLastEvent(event, currentPage);  // Update the last position of the input device
    return false;
}

auto PenInputHandler::actionEnd(InputEvent const& event) -> bool {
    this->leaveScrollTimer.cancel();
    GtkXournal* xournal = inputContext->getXournal();
    XournalppCursor* cursor = xournal->view->getCursor();
    ToolHandler* toolHandler = inputContext->getToolHandler();
    EditSelection* selection = xournal->view->getSelection();

    cursor->setMouseDown(false);
    if (!this->inputRunning && !this->sequenceStartPage && !this->temporaryPan) {
        return false;
    }
    if (this->temporaryPan) {
        this->temporaryPan = false;
        this->inputRunning = false;
        this->sequenceStartPage = nullptr;
        cursor->setTemporaryHand(xournal->view->isSpacePanHeld());
        return true;
    }

    this->inputStartedOutsidePageArea = false;

    bool cancelAction = isCurrentTapSelection(event);

    // Holding shift (with selections) also does not imply drawing
    if (toolHandler->supportsTapFilter()) {
        if (inputContext->getSettings()->getStrokeFilterEnabled()) {
            // Tapping/Clicking in the selection delete button should still delete the selection
            cancelAction |= (event.state & GDK_SHIFT_MASK) && xournal->selection != nullptr && !selection->isDeleting();
        }
    }

    if (cancelAction) {
        // Cancel the sequence and trigger the necessary action
        XojPageView* pageUnderTap = this->sequenceStartPage ? this->sequenceStartPage : getPageAtCurrentPosition(event);
        if (pageUnderTap) {
            PositionInputData pos = getInputDataRelativeToCurrentPage(pageUnderTap, event);
            pageUnderTap->onSequenceCancelEvent(pos.deviceId);
            pageUnderTap->onTapEvent(pos);
        }
        this->sequenceStartPage = nullptr;
        this->inputRunning = false;
        this->lastActionEndTimeStamp = event.timestamp;
        return false;
    }
    this->lastActionEndTimeStamp = event.timestamp;

    if (selection) {
        selection->mouseUp();
    }

    // Selections and single-page elements will always work on one page so we need to handle them differently
    if (this->sequenceStartPage && toolHandler->isSinglePageTool()) {
        PositionInputData pos = getInputDataRelativeToCurrentPage(this->sequenceStartPage, event);
        pos.pressure = this->filterPressure(pos, this->sequenceStartPage);

        this->sequenceStartPage->onButtonReleaseEvent(pos);
    } else {
        // Relay the event to the page
        XojPageView* currentPage = getPageAtCurrentPosition(event);

        /*
         * Use the last active page if you can't find a page under the cursor position.
         * This is a workaround for input leaving the page while being active and then stopping outside.
         */
        if (!currentPage && this->lastHitEvent) {
            currentPage = getPageAtCurrentPosition(this->lastHitEvent);
        }

        if (currentPage) {
            PositionInputData pos = getInputDataRelativeToCurrentPage(currentPage, event);
            pos.pressure = this->filterPressure(pos, currentPage);

            currentPage->onButtonReleaseEvent(pos);
        }
    }

    this->sequenceStartPage = nullptr;

    const bool toolRestored = toolHandler->pointActiveToolToToolbarTool();
    if (toolRestored) {
        toolHandler->fireToolChanged();
    }

    if (EditSelection* activeSelection = xournal->selection) {
        if (toolRestored) {
            xournal->view->syncSelectionEditTools();
        }
        if (!(event.state & GDK_SHIFT_MASK) || !isSelectToolTypeSingleLayer(toolHandler->getToolType())) {
            auto pos = getInputDataRelativeToCurrentPage(activeSelection->getView(), event);
            cursor->setMouseSelectionType(
                    activeSelection->getSelectionTypeForPos(pos.x, pos.y, xournal->view->getZoom()));
        }
        if (isSmartSelectToolType(toolHandler->getToolType())) {
            auto scroll = xournal->view->getScrollHandling()->getPosition();
            xournal->view->getControl()->getWindow()->getPdfToolbox()->showForObjectSelection(
                    round_cast<int>(event.relative.x - scroll.x), round_cast<int>(event.relative.y - scroll.y));
        }
    }

    this->inputRunning = false;

    return false;
}

void PenInputHandler::actionPerform(InputEvent const& event) {
#ifdef DEBUG_INPUT
    g_message("Discrete input action; modifier1=%s, modifier2=%s", this->modifier2 ? "true" : "false",
              this->modifier3 ? "true" : "false");
#endif

    XojPageView* currentPage = this->getPageAtCurrentPosition(event);
    if (currentPage == nullptr) {
        return;
    }

    PositionInputData pos = this->getInputDataRelativeToCurrentPage(currentPage, event);
    if (event.type == BUTTON_2_PRESS_EVENT) {
        currentPage->onButtonDoublePressEvent(pos);
    } else if (event.type == BUTTON_3_PRESS_EVENT) {
        currentPage->onButtonTriplePressEvent(pos);
    }
}

void PenInputHandler::actionLeaveWindow(InputEvent const& event) {
    if (auto* page = getPageAtCurrentPosition(this->lastHitEvent)) {
        page->clearHover(true);
    }
    if (!this->penInWidget) {
        return;
    }

    if (!this->inputContext->getSettings()->getInputSystemDrawOutsideWindowEnabled()) {
        this->penInWidget = false;
    }

    // Stop input sequence if the tool is not a selection tool
    ToolHandler* toolHandler = this->inputContext->getToolHandler();
    if (this->inputRunning && !toolHandler->isSinglePageTool()) {
        if (!this->inputContext->getSettings()->getInputSystemDrawOutsideWindowEnabled()) {
            this->actionEnd(this->lastHitEvent);
        }
    } else if (this->deviceClassPressed) {
        // scroll if we have an active selection
        gdouble eventX = event.relative.x;
        gdouble eventY = event.relative.y;

        GtkAdjustment* adjHorizontal = this->inputContext->getScrollHandling()->getHorizontal();
        GtkAdjustment* adjVertical = this->inputContext->getScrollHandling()->getVertical();
        double h = gtk_adjustment_get_value(adjHorizontal);
        double v = gtk_adjustment_get_value(adjVertical);
        eventX -= h;
        eventY -= v;

        GtkWidget* widget = this->inputContext->getView()->getWidget();
        gint width = gtk_widget_get_width(widget);
        gint height = gtk_widget_get_height(widget);

        int offsetX = 0, offsetY = 0;

        // TODO(fabian): make offset dependent on how big the distance between pen and view is
        if (eventX < WIDGET_SCROLL_BORDER) {
            offsetX = -10;
        }

        if (eventY < WIDGET_SCROLL_BORDER) {
            offsetY = -10;
        }

        if (eventX > width - WIDGET_SCROLL_BORDER) {
            offsetX = 10;
        }

        if (eventY > height - WIDGET_SCROLL_BORDER) {
            offsetY = 10;
        }

#ifdef DEBUG_INPUT
        g_message("Offset: X:%d\tY:%d", offsetX, offsetY);
#endif

        this->leaveScrollOffset = {offsetX, offsetY};
        this->leaveScrollTimer.cancel();

        if (!this->penInWidget && (offsetX != 0 || offsetY != 0)) {
            if (GtkXournal* xournal = this->inputContext->getXournal(); xournal && xournal->layout) {
                xournal->layout->scrollRelative(this->leaveScrollOffset.x, this->leaveScrollOffset.y);
            }
            this->leaveScrollTimer = g_timeout_add(
                    500,
                    +[](gpointer data) -> gboolean {
                        auto* self = static_cast<PenInputHandler*>(data);
                        if (self->penInWidget || !self->deviceClassPressed) {
                            self->leaveScrollTimer.consume();
                            return G_SOURCE_REMOVE;
                        }
                        if (GtkXournal* xournal = self->inputContext ? self->inputContext->getXournal() : nullptr;
                            xournal && xournal->layout) {
                            xournal->layout->scrollRelative(self->leaveScrollOffset.x, self->leaveScrollOffset.y);
                        }
                        return G_SOURCE_CONTINUE;
                    },
                    this);
        }
    }
}

void PenInputHandler::actionEnterWindow(InputEvent const& event) {
    this->penInWidget = true;
    this->leaveScrollTimer.cancel();

    if (!this->inputContext->getSettings()->getInputSystemDrawOutsideWindowEnabled()) {
        // Restart input sequence if the tool is pressed and not a single-page tool
        ToolHandler* toolHandler = this->inputContext->getToolHandler();
        if (this->deviceClassPressed && !toolHandler->isSinglePageTool()) {
            this->actionStart(event);
        }
    }
}
