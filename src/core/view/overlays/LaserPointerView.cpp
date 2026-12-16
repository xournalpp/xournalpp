#include "LaserPointerView.h"

#include "control/tools/LaserPointerHandler.h"
#include "control/tools/StrokeHandler.h"
#include "model/Stroke.h"
#include "util/Range.h"
#include "util/Util.h"
#include "util/raii/CairoWrappers.h"
#include "view/Repaintable.h"
#include "view/StrokeViewHelper.h"
#include "view/View.h"

#include "StrokeToolView.h"

using namespace xoj::view;

LaserPointerView::LaserPointerView(const LaserPointerHandler* handler, Repaintable* parent):
        OverlayView(parent), handler(handler) {
    this->registerToPool(handler->getViewPool());
}

LaserPointerView::~LaserPointerView() noexcept { this->unregisterFromPool(); }

void LaserPointerView::draw(cairo_t* cr) const {
    if (this->maskNeedsRecreate(cr)) {
        Mask newMask = createMask(cr);
        if (newMask.isInitialized()) {
            this->mask = std::move(newMask);
            this->replayFinishedStrokes(this->mask.get());
        }
    }
    if (this->mask.isInitialized() && this->extents.isValid() && !this->extents.empty()) {
        double cx1 = 0.0;
        double cy1 = 0.0;
        double cx2 = 0.0;
        double cy2 = 0.0;
        cairo_clip_extents(cr, &cx1, &cy1, &cx2, &cy2);
        const Range paintRange = this->extents.intersect(Range(cx1, cy1, cx2, cy2));
        if (paintRange.isValid() && !paintRange.empty()) {
            xoj::util::CairoSaveGuard saveGuard(cr);
            cairo_rectangle(cr, paintRange.minX, paintRange.minY, paintRange.getWidth(), paintRange.getHeight());
            cairo_clip(cr);
            cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
            this->mask.paintToWithAlpha(cr, this->alpha);
        }
    }
    if (this->activeStrokeView) {
        this->activeStrokeView->draw(cr);
    }
}

bool LaserPointerView::isViewOf(const OverlayBase* overlay) const { return overlay == this->handler; }

void xoj::view::LaserPointerView::on(StartNewStrokeRequest, StrokeHandler* handler) {
    this->activeStrokeView = std::make_unique<StrokeToolView>(handler, *handler->getStroke(), parent);
    if (!this->extents.empty()) {
        on(SET_ALPHA_REQUEST, 255);
    }
}

void xoj::view::LaserPointerView::on(SetAlphaRequest, uint8_t alpha) {
    this->alpha = alpha;
    this->parent->flagDirtyRegion(this->extents);
}

void xoj::view::LaserPointerView::on(FinishStrokeRequest, const Range& strokeBox) {
    xoj_assert(this->activeStrokeView);
    if (this->mask.isInitialized()) {
        this->activeStrokeView->draw(this->mask.get());
    }
    auto pts = this->activeStrokeView->collectAllPoints();
    if (!pts.empty()) {
        this->finishedStrokes.push_back({this->activeStrokeView->getStrokeColor(),
                                         this->activeStrokeView->getLineStyle(),
                                         this->activeStrokeView->getStrokeWidth(),
                                         this->activeStrokeView->getCairoOp(),
                                         this->activeStrokeView->isSingleDot(),
                                         std::move(pts)});
    }
    this->activeStrokeView.reset();
    this->extents = this->extents.unite(strokeBox);
}

void xoj::view::LaserPointerView::on(InputCancellationRequest, const Range& rg) {
    this->activeStrokeView.reset();
    this->parent->flagDirtyRegion(rg);
}

void xoj::view::LaserPointerView::deleteOn(FinalizationRequest) {
    this->parent->deleteOverlayView(this, this->extents);
}


auto xoj::view::LaserPointerView::createMask(cairo_t* tgtcr) const -> Mask {
    const double zoom = this->parent->getZoom();
    Range visibleRange = this->parent->getVisiblePart();

    if (!visibleRange.isValid()) {
        /*
         * The user might be drawing on a page that is not visible at all:
         * e.g. https://github.com/xournalpp/xournalpp/pull/4158#issuecomment-1385954494
         */
        return Mask();
    }

    Mask mask = Mask::createForTarget(cairo_get_target(tgtcr), this->parent->getDpiScaleFactor(), visibleRange, zoom,
                                      CAIRO_CONTENT_COLOR_ALPHA);
    cairo_t* cr = mask.get();

    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    return mask;
}

bool xoj::view::LaserPointerView::maskNeedsRecreate(cairo_t* cr) const {
    if (!this->mask.isInitialized()) {
        return true;
    }
    const double currentZoom = this->parent->getZoom();
    const double currentDpiScale = Mask::targetDpiScale(cairo_get_target(cr), this->parent->getDpiScaleFactor());
    if (this->mask.getZoom() != currentZoom || this->mask.getDpiScale() != currentDpiScale) {
        return true;
    }
    const Range visibleRange = this->parent->getVisiblePart();
    if (visibleRange.isValid() && this->extents.isValid() && !this->extents.empty()) {
        const Range needed = this->extents.intersect(visibleRange);
        const Range& ext = this->mask.getExtent();
        if (needed.isValid() && !needed.empty() &&
            (!ext.isValid() || ext.minX > needed.minX || ext.minY > needed.minY || ext.maxX < needed.maxX ||
             ext.maxY < needed.maxY)) {
            return true;
        }
    }
    return false;
}

void xoj::view::LaserPointerView::replayFinishedStrokes(cairo_t* maskCr) const {
    for (const auto& s: this->finishedStrokes) {
        if (s.points.empty()) {
            continue;
        }
        xoj::util::CairoSaveGuard guard(maskCr);
        cairo_set_operator(maskCr, s.op);
        Util::cairo_set_source_argb(maskCr, s.color);
        cairo_set_line_cap(maskCr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(maskCr, CAIRO_LINE_JOIN_ROUND);
        if (s.points.size() > 1) {
            if (s.points.front().z == Point::NO_PRESSURE) {
                StrokeViewHelper::drawNoPressure(maskCr, s.points, s.width, s.lineStyle, 0.0);
            } else {
                StrokeViewHelper::drawWithPressure(maskCr, s.points, s.lineStyle, 0.0);
            }
        } else if (s.singleDot) {
            const auto& p = s.points.back();
            cairo_set_line_width(maskCr, p.z == Point::NO_PRESSURE ? s.width : p.z);
            cairo_move_to(maskCr, p.x, p.y);
            cairo_line_to(maskCr, p.x, p.y);
            cairo_stroke(maskCr);
        }
    }
}
