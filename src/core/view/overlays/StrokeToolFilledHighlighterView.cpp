#include "StrokeToolFilledHighlighterView.h"

#include <vector>

#include "model/Point.h"
#include "util/Color.h"
#include "util/Range.h"
#include "util/raii/CairoWrappers.h"
#include "view/StrokeViewHelper.h"

using namespace xoj::view;

StrokeToolFilledHighlighterView::StrokeToolFilledHighlighterView(const StrokeHandler* strokeHandler,
                                                                 const Stroke& stroke, Repaintable* parent):
        StrokeToolFilledView(strokeHandler, stroke, parent) {}

StrokeToolFilledHighlighterView::~StrokeToolFilledHighlighterView() noexcept = default;

void StrokeToolFilledHighlighterView::draw(cairo_t* cr) const {
    std::vector<Point> pts = this->flushBuffer();
    if (pts.empty()) {
        // The input sequence has probably been cancelled. This view should soon be deleted
        return;
    }

    this->appendReplayPoints(pts);
    this->filling.appendSegments(pts);

    bool fullRedraw = false;
    if (this->maskNeedsRecreate(this->mask, cr)) {
        Mask newMask = this->createMask(cr);
        if (!newMask.isInitialized()) {
            /*
             * The user might be drawing on a page that is not visible at all:
             * e.g. https://github.com/xournalpp/xournalpp/pull/4158#issuecomment-1385954494
             */
            return;
        }
        this->mask = std::move(newMask);
        this->needsFullMaskRedraw = false;
        fullRedraw = true;
    } else if (this->needsFullMaskRedraw) {
        this->needsFullMaskRedraw = false;
        fullRedraw = true;
    }

    if (fullRedraw) {
        if (this->singleDot) {
            this->drawDot(this->mask.get(), this->replayPoints.back());
        } else if (this->filling.contour.size() > 1) {
            cairo_set_line_width(this->mask.get(), this->strokeWidth);
            StrokeViewHelper::pathToCairo(this->mask.get(), this->filling.contour);
            cairo_fill_preserve(this->mask.get());
            cairo_stroke(this->mask.get());
        }
    } else if (this->singleDot) {
        this->drawDot(this->mask.get(), pts.back());
    } else if (pts.size() > 1) {
        /*
         * Upon adding a segment, the filling can actually shrink.
         * We wipe the portion of the mask that can change: the convex hull of the added points + the first point
         */
        const Range wipe = this->computePaddedWipeRange(pts, this->mask.getZoom());
        if (wipe.isValid() && !wipe.empty()) {
            this->mask.wipeRange(wipe);

            xoj::util::CairoSaveGuard maskGuard(this->mask.get());
            cairo_rectangle(this->mask.get(), wipe.minX, wipe.minY, wipe.getWidth(), wipe.getHeight());
            cairo_clip(this->mask.get());

            /*
             * Draw both the filling and the stroke alike on the mask
             */
            cairo_set_line_width(this->mask.get(), this->strokeWidth);
            StrokeViewHelper::pathToCairo(this->mask.get(), this->filling.contour);
            cairo_fill_preserve(this->mask.get());
            cairo_stroke(this->mask.get());
        }
    }

    xoj::util::CairoSaveGuard saveGuard(cr);
    Util::cairo_set_source_argb(cr, this->strokeColor);
    cairo_set_operator(cr, this->cairoOp);

    this->blitMaskClipped(cr, this->mask);
}
