/*
 * Xournal++
 *
 * Virtual class for showing overlays (e.g. active tools, selections and so on)
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <cairo.h>

#include "util/Range.h"

class OverlayBase;

namespace xoj::view {
class Repaintable;
class OverlayView {
public:
    OverlayView(Repaintable* parent): parent(parent) {}
    virtual ~OverlayView() = default;

    /**
     * @brief Draws the overlay to the given context
     */
    virtual void draw(cairo_t* cr) const = 0;

    virtual bool isViewOf(const OverlayBase* overlay) const = 0;

    /**
     * @brief Optional page-coordinate bounds if the overlay can extend beyond the page rectangle.
     */
    [[nodiscard]] virtual Range getOverlayBounds() const { return {}; }

protected:
    Repaintable* parent;
};

class ToolView: public OverlayView {
public:
    ToolView(Repaintable* parent): OverlayView(parent) {}

    /**
     * @brief Draws without putative drawing aids (e.g. spline knots and tangents, text frame)
     */
    virtual void drawWithoutDrawingAids(cairo_t* cr) const { this->draw(cr); }
};
};  // namespace xoj::view
