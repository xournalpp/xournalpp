/*
 * Xournal++
 *
 * Handle touchscreen zooming and panning via native GTK4 gestures.
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include "util/Point.h"  // for Point

#include "AbstractInputHandler.h"  // for AbstractInputHandler

class InputContext;
struct InputEvent;

class TouchInputHandler: public AbstractInputHandler {
private:
    bool zooming = false;
    bool zoomSequenceStarted = false;
    bool panning = false;
    bool canBlockZoom = false;

    xoj::util::Point<double> lastPanPos{};
    xoj::util::Point<double> lastZoomScrollCenter{};

public:
    explicit TouchInputHandler(InputContext* inputContext);
    ~TouchInputHandler() override = default;

    /// Native GTK4 gesture entry points (coordinates are widget-relative)
    void onPanBegin(xoj::util::Point<double> pos);
    void onPanUpdate(xoj::util::Point<double> pos);
    void onPanEnd();

    void onZoomBegin(xoj::util::Point<double> center);
    void onZoomUpdate(double scale, xoj::util::Point<double> center);
    void onZoomEnd();
    void onZoomCancel();

    bool isZooming() const { return zooming; }

    bool handleImpl(InputEvent const& event) override;
    void onBlock() override;
    void onUnblock() override;
};
