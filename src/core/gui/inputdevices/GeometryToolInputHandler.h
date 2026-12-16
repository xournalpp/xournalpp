/*
 * Xournal++
 *
 * Input handler for the geometry tool.
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <map>      // for map
#include <utility>  // for pair
#include <vector>   // for vector

#include "model/Point.h"        // for Point
#include "util/DispatchPool.h"  // for xoj::util::Listener
#include "util/Point.h"         // for Point

#include "InputContext.h"  // for InputContext::DeviceType, InputContext

class GeometryToolController;
struct InputEvent;
struct KeyEvent;

/**
 * @brief Input handler for the geometry tool
 *
 * The geometry tool is designed to be used with touch/keyboard with one hand and mouse/stylus with the other hand
 * Keyboard and Touch are used to move the geometry tool (and the page), to rotate it and change its size, whereas
 * Stylus/Mouse are used to draw/annotate.
 *
 * The touch handling part is adopted from the TouchInputHandler class
 */
class GeometryToolInputHandler {

protected:
    /**
     * @brief the XournalView attached to this handler
     */
    XournalView* xournal;

    /**
     * @brief the geometry tool controller
     *
     */
    GeometryToolController* controller;

    /**
     * @brief saves which devices are blocked, so they don't need to be handled
     *        This is currently used for the automatic hand recognition, that can be turned on in the settings
     */
    std::map<InputContext::DeviceType, bool> isBlocked{};

    /**
     * @brief The current position of the pointer/finger in page coordinates
     */
    xoj::util::Point<double> priLastPageRel{-1.0, -1.0};

    /**
     * @brief The previous mid point between the two fingers in a zoom sequence
     */
    xoj::util::Point<double> lastZoomScrollCenter{};

    /**
     * @brief Native GTK4 multi-touch gesture incremental state
     */
    double lastGestureScale{1.0};
    double lastGestureAngleDelta{0.0};
    bool touchPanning{false};
    bool touchTransforming{false};

    /**
     * @brief whether resizing the geometry tool can be blocked, because the distance between the fingers hasn't changed
     * enough
     */
    bool canBlockZoom{false};

    /**
     * @brief whether a scrolling for the hand tool takes place (after touching the geometry tool with the hand tool)
     */
    bool handScrolling{false};

    /**
     * @brief the line segment endpoints (from 2-point strokes of the current layer) used for rotation snapping
     */
    std::vector<std::pair<Point, Point>> lines;

protected:
    /**
     * @brief initializes an input sequence (for hand scrolling)
     * @param event the input event initializing the sequence
     */
    void sequenceStart(InputEvent const& event);

    /**
     * @brief scrolling method
     * @param event the current input event
     */
    void scrollMotion(InputEvent const& event);

    /**
     * @brief handles input from mouse and stylus for the geometry tool
     */
    virtual bool handlePointer(InputEvent const& event) = 0;

    /**
     * @brief the document coordinates derived from an input event
     * @param event an input event
     */
    xoj::util::Point<double> getCoords(InputEvent const& event) const;
    xoj::util::Point<double> widgetToPageCoords(xoj::util::Point<double> widgetPos) const;
    xoj::util::Point<double> layoutToPageCoords(xoj::util::Point<double> layoutPos) const;
    void collectSnapLines();
    void applyPanOffset(xoj::util::Point<double> offset);

    virtual double getMinHeight() const = 0;
    virtual double getMaxHeight() const = 0;

public:
    explicit GeometryToolInputHandler(XournalView* xournalView, GeometryToolController* controller);
    virtual ~GeometryToolInputHandler();

    bool handle(InputEvent const& event);
    GeometryToolController* getController() const { return controller; }
    virtual void cancelActiveInput();
    void blockDevice(InputContext::DeviceType deviceType);
    void unblockDevice(InputContext::DeviceType deviceType);

    /// Native GTK4 capture-phase touch gesture entry points (widget-relative coordinates)
    bool canHandleTouch() const;
    bool isInsideTool(xoj::util::Point<double> widgetPos) const;
    void onTouchPanBegin(xoj::util::Point<double> widgetPos);
    void onTouchPanUpdate(xoj::util::Point<double> widgetPos);
    void onTouchPanEnd();
    void onTouchTransformBegin(xoj::util::Point<double> centerWidgetPos);
    void onTouchScaleUpdate(double scale, xoj::util::Point<double> centerWidgetPos);
    void onTouchRotateUpdate(double angleDelta, xoj::util::Point<double> centerWidgetPos, bool secondFingerInside);
    void onTouchTransformEnd();

    bool keyPressed(KeyEvent const& event);
    // bool keyReleased(KeyEvent const& event); // Implement if needed
};
