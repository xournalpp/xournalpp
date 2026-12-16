//
// Created by ulrich on 08.04.19.
//

#include "TouchInputHandler.h"

#include <cmath>  // for abs

#include "control/Control.h"                        // for Control
#include "control/settings/Settings.h"              // for Settings
#include "control/zoom/ZoomControl.h"               // for ZoomControl
#include "gui/Layout.h"                             // for Layout
#include "gui/XournalView.h"                        // for XournalView
#include "gui/inputdevices/AbstractInputHandler.h"  // for AbstractInputHandler

#include "InputContext.h"  // for InputContext

TouchInputHandler::TouchInputHandler(InputContext* inputContext): AbstractInputHandler(inputContext) {}

auto TouchInputHandler::handleImpl(InputEvent const&) -> bool {
    // Touchscreen panning and pinch-to-zoom are driven directly by InputContext's native
    // GTK4 GtkGestureZoom and GtkGestureDrag callbacks. Subclasses (e.g. TestingHandler)
    // may override handleImpl for testing/logging.
    return false;
}

void TouchInputHandler::onPanBegin(xoj::util::Point<double> pos) {
    if (this->isBlocked()) {
        return;
    }
    this->panning = true;
    this->lastPanPos = pos;
}

void TouchInputHandler::onPanUpdate(xoj::util::Point<double> pos) {
    if (this->isBlocked() || !this->panning || this->zooming) {
        return;
    }

    const auto offset = pos - this->lastPanPos;
    this->lastPanPos = pos;

    if (auto* view = inputContext->getView()) {
        view->getLayout()->scrollRelative(-offset.x, -offset.y);
    }
}

void TouchInputHandler::onPanEnd() { this->panning = false; }

void TouchInputHandler::onZoomBegin(xoj::util::Point<double> center) {
    if (this->isBlocked()) {
        return;
    }

    this->panning = false;
    this->zooming = true;
    this->canBlockZoom = true;
    this->lastZoomScrollCenter = center;
    this->zoomSequenceStarted = false;

    auto* view = this->inputContext->getView();
    if (!view) {
        return;
    }

    if (this->inputContext->getSettings()->isZoomGesturesEnabled()) {
        ZoomControl* zoomControl = view->getControl()->getZoomControl();
        if (zoomControl->isZoomFitMode()) {
            zoomControl->setZoomFitMode(false);
        }
        zoomControl->startZoomSequence(center);
        this->zoomSequenceStarted = true;
    }
}

void TouchInputHandler::onZoomUpdate(double scale, xoj::util::Point<double> center) {
    if (this->isBlocked() || !this->zooming) {
        return;
    }

    auto* view = this->inputContext->getView();
    if (!view) {
        return;
    }

    const auto delta = center - this->lastZoomScrollCenter;
    this->lastZoomScrollCenter = center;

    if (!this->zoomSequenceStarted) {
        view->getLayout()->scrollRelative(-delta.x, -delta.y);
        return;
    }

    const double zoomTriggerThreshold = this->inputContext->getSettings()->getTouchZoomStartThreshold();
    const double zoomChangePercentage = std::abs(scale - 1.0) * 100.0;

    double effectiveScale = scale;
    if (this->canBlockZoom && zoomChangePercentage < zoomTriggerThreshold) {
        effectiveScale = 1.0;
    } else {
        this->canBlockZoom = false;
    }

    ZoomControl* zoomControl = view->getControl()->getZoomControl();
    zoomControl->zoomSequenceChange(effectiveScale, true, delta);
}

void TouchInputHandler::onZoomEnd() {
    if (this->zoomSequenceStarted) {
        if (auto* view = this->inputContext->getView()) {
            view->getControl()->getZoomControl()->endZoomSequence();
        }
        this->zoomSequenceStarted = false;
    }
    this->zooming = false;
    this->canBlockZoom = false;
}

void TouchInputHandler::onZoomCancel() {
    if (this->zoomSequenceStarted) {
        if (auto* view = this->inputContext->getView()) {
            view->getControl()->getZoomControl()->cancelZoomSequence();
        }
        this->zoomSequenceStarted = false;
    }
    this->zooming = false;
    this->canBlockZoom = false;
}

void TouchInputHandler::onBlock() {
    if (this->zooming) {
        onZoomEnd();
    }
    onPanEnd();
}

void TouchInputHandler::onUnblock() {
    this->zooming = false;
    this->zoomSequenceStarted = false;
    this->panning = false;
    this->canBlockZoom = false;
    this->lastPanPos = {};
    this->lastZoomScrollCenter = {};
}
