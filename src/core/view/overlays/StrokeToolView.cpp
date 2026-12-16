#include "StrokeToolView.h"

#include <algorithm>
#include <functional>
#include <memory>
#include <numeric>

#include "control/tools/StrokeHandler.h"
#include "model/LineStyle.h"
#include "model/Stroke.h"
#include "util/Assert.h"
#include "util/Color.h"
#include "util/PairView.h"
#include "util/Range.h"
#include "util/raii/CairoWrappers.h"  // for CairoSaveGuard
#include "view/Repaintable.h"
#include "view/StrokeViewHelper.h"

using namespace xoj::view;

StrokeToolView::StrokeToolView(const StrokeHandler* strokeHandler, const Stroke& stroke, Repaintable* parent):
        BaseStrokeToolView(parent, stroke),
        strokeHandler(strokeHandler),
        singleDot(stroke.getPointVector().size() <= 1),
        pointBuffer(stroke.getPointVector()) {
    this->registerToPool(strokeHandler->getViewPool());
    this->updateStrokeBoundsForPoints(this->pointBuffer);
    parent->flagDirtyRegion(Range(stroke.getBoundingBox()));
}

StrokeToolView::~StrokeToolView() noexcept { this->unregisterFromPool(); }

bool StrokeToolView::isViewOf(const OverlayBase* overlay) const { return overlay == this->strokeHandler; }

void StrokeToolView::draw(cairo_t* cr) const {
    std::vector<Point> pts = this->flushBuffer();
    if (pts.empty()) {
        // The input sequence has probably been cancelled. This view should soon be deleted
        return;
    }
    // pts.front() is the last point we painted on the mask during the last iteration (see flushBuffer())
    this->appendReplayPoints(pts);

    bool replayed = false;
    if (this->maskNeedsRecreate(this->mask, cr)) {
        Mask newMask = createMask(cr);
        if (!newMask.isInitialized()) {
            /*
             * The user might be drawing on a page that is not visible at all:
             * e.g. https://github.com/xournalpp/xournalpp/pull/4158#issuecomment-1385954494
             */
            return;
        }
        this->mask = std::move(newMask);
        this->dashOffset = 0;
        this->needsFullMaskRedraw = false;
        this->drawSegmentsToMask(this->mask.get(), this->replayPoints, this->dashOffset);
        replayed = true;
    } else if (this->needsFullMaskRedraw) {
        this->dashOffset = 0;
        this->needsFullMaskRedraw = false;
        this->drawSegmentsToMask(this->mask.get(), this->replayPoints, this->dashOffset);
        replayed = true;
    }

    xoj::util::CairoSaveGuard saveGuard(cr);
    cairo_set_operator(cr, this->cairoOp);

    this->drawFilling(cr, pts);  // Noop in the base class.

    Util::cairo_set_source_argb(cr, strokeColor);

    if (!replayed) {
        this->drawSegmentsToMask(this->mask.get(), pts, this->dashOffset);
    }

    this->blitMaskClipped(cr, this->mask);
}

void StrokeToolView::on(StrokeToolView::AddPointRequest, const Point& p) {
    this->singleDot = false;
    xoj_assert(!this->pointBuffer.empty());  // front() is the last point we painted on the mask (see flushBuffer())
    Point lastPoint = this->pointBuffer.back();
    this->pointBuffer.emplace_back(p);
    this->recordSegmentBounds(lastPoint, p);
    this->parent->flagDirtyRegion(this->getRepaintRange(lastPoint, p));
}

void StrokeToolView::on(StrokeToolView::ThickenFirstPointRequest, double newWidth) {
    xoj_assert(newWidth > 0.0);
    xoj_assert(this->pointBuffer.size() == 1);
    Point& p = this->pointBuffer.back();
    xoj_assert(p.z <= newWidth);  // Thicken means thicken
    p.z = newWidth;
    if (this->replayPoints.size() == 1) {
        this->replayPoints.back().z = newWidth;
    }
    Range rg = Range(p.x, p.y);
    rg.addPadding(0.5 * newWidth);
    Range padded(p.x, p.y);
    padded.addPadding(std::max(this->strokeWidth, newWidth));
    this->strokeBounds = this->strokeBounds.unite(padded);
    this->parent->flagDirtyRegion(rg);
}

void StrokeToolView::deleteOn(StrokeToolView::CancellationRequest, const Range& rg) {
    this->pointBuffer.clear();
    this->parent->drawAndDeleteToolView(this, rg);
}

void StrokeToolView::on(StrokeToolView::StrokeReplacementRequest, const Stroke& newStroke) {
    if (this->mask.isInitialized()) {
        // only wipe mask it actually exists (the view has already been drawn at least once)
        this->mask.wipe();
        this->needsFullMaskRedraw = true;
    }
    this->pointBuffer = newStroke.getPointVector();
    this->replayPoints.clear();
    this->dashOffset = 0;
    this->strokeWidth = newStroke.getWidth();
    this->singleDot = this->pointBuffer.size() <= 1;
    this->strokeBounds = Range();
    this->updateStrokeBoundsForPoints(this->pointBuffer);
    xoj_assert(this->strokeColor == strokeColorWithAlpha(newStroke));
    xoj_assert(this->lineStyle == newStroke.getLineStyle());
}

void StrokeToolView::deleteOn(StrokeToolView::FinalizationRequest, const Range& rg) {
    this->parent->drawAndDeleteToolView(this, rg);
}

auto StrokeToolView::getRepaintRange(const Point& lastPoint, const Point& addedPoint) const -> Range {
    const double width = lastPoint.z == Point::NO_PRESSURE ? this->strokeWidth : lastPoint.z;
    Range rg(lastPoint.x, lastPoint.y);
    rg.addPoint(addedPoint.x, addedPoint.y);
    rg.addPadding(0.5 * width);
    return rg;
}

void StrokeToolView::drawDot(cairo_t* cr, const Point& p) const {
    cairo_set_line_width(cr, p.z == Point::NO_PRESSURE ? this->strokeWidth : p.z);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_move_to(cr, p.x, p.y);
    cairo_line_to(cr, p.x, p.y);
    cairo_stroke(cr);
}

std::vector<Point> StrokeToolView::flushBuffer() const {
    std::vector<Point> pts;
    std::swap(this->pointBuffer, pts);
    if (!pts.empty()) {
        // Keep the last point in the buffer - to be used in the next iteration
        this->pointBuffer.emplace_back(pts.back());
    }
    return pts;
}

std::vector<Point> StrokeToolView::collectAllPoints() const {
    std::vector<Point> pts = this->replayPoints;
    if (pts.empty()) {
        pts = this->pointBuffer;
    } else if (this->pointBuffer.size() > 1) {
        pts.insert(pts.end(), std::next(this->pointBuffer.begin()), this->pointBuffer.end());
    }
    return pts;
}

void StrokeToolView::appendReplayPoints(const std::vector<Point>& pts) const {
    if (pts.empty()) {
        return;
    }
    if (this->replayPoints.empty()) {
        this->replayPoints.assign(pts.begin(), pts.end());
    } else {
        this->replayPoints.insert(this->replayPoints.end(), std::next(pts.begin()), pts.end());
    }
}

void StrokeToolView::drawSegmentsToMask(cairo_t* maskCr, const std::vector<Point>& pts, double& dashOffsetRef) const {
    if (pts.size() > 1) {
        if (pts.front().z == Point::NO_PRESSURE) {
            StrokeViewHelper::drawNoPressure(maskCr, pts, this->strokeWidth, this->lineStyle, dashOffsetRef);
            if (this->lineStyle.hasDashes()) {
                PairView segments(pts);
                dashOffsetRef = std::transform_reduce(segments.begin(), segments.end(), dashOffsetRef, std::plus<>(),
                                                      [](auto& seg) { return seg.front().lineLengthTo(seg.back()); });
            }
        } else {
            dashOffsetRef = StrokeViewHelper::drawWithPressure(maskCr, pts, this->lineStyle, dashOffsetRef);
        }
    } else if (this->singleDot && !pts.empty()) {
        this->drawDot(maskCr, pts.back());
    }
}

bool StrokeToolView::maskNeedsRecreate(const Mask& m, cairo_t* cr) const {
    if (!m.isInitialized()) {
        return true;
    }
    const double currentZoom = this->parent->getZoom();
    const double currentDpiScale = Mask::targetDpiScale(cairo_get_target(cr), this->parent->getDpiScaleFactor());
    if (m.getZoom() != currentZoom || m.getDpiScale() != currentDpiScale) {
        return true;
    }
    const Range visibleRange = this->parent->getVisiblePart();
    if (visibleRange.isValid() && this->strokeBounds.isValid() && !this->strokeBounds.empty()) {
        const Range needed = this->strokeBounds.intersect(visibleRange);
        const Range& ext = m.getExtent();
        if (needed.isValid() && !needed.empty() &&
            (!ext.isValid() || ext.minX > needed.minX || ext.minY > needed.minY || ext.maxX < needed.maxX ||
             ext.maxY < needed.maxY)) {
            return true;
        }
    }
    return false;
}

void StrokeToolView::blitMaskClipped(cairo_t* cr, const Mask& m) const {
    if (!m.isInitialized()) {
        return;
    }
    if (!this->strokeBounds.isValid() || this->strokeBounds.empty()) {
        return;
    }
    double cx1 = 0.0;
    double cy1 = 0.0;
    double cx2 = 0.0;
    double cy2 = 0.0;
    cairo_clip_extents(cr, &cx1, &cy1, &cx2, &cy2);
    Range paddedBounds = this->strokeBounds;
    paddedBounds.addPadding(2.0 / std::max(0.1, m.getZoom()));
    const Range blitRange = paddedBounds.intersect(Range(cx1, cy1, cx2, cy2));
    if (!blitRange.isValid() || blitRange.empty()) {
        return;
    }
    xoj::util::CairoSaveGuard clipGuard(cr);
    cairo_rectangle(cr, blitRange.minX, blitRange.minY, blitRange.getWidth(), blitRange.getHeight());
    cairo_clip(cr);
    m.blitTo(cr);
}

void StrokeToolView::updateStrokeBoundsForPoints(const std::vector<Point>& pts) {
    for (const auto& p: pts) {
        const double pad = std::max(this->strokeWidth, p.z);
        Range rg(p.x, p.y);
        rg.addPadding(pad);
        this->strokeBounds = this->strokeBounds.unite(rg);
    }
}

void StrokeToolView::recordSegmentBounds(const Point& lastPoint, const Point& addedPoint) {
    const double pad = std::max(this->strokeWidth, std::max(lastPoint.z, addedPoint.z));
    Range ptBounds(lastPoint.x, lastPoint.y);
    ptBounds.addPoint(addedPoint.x, addedPoint.y);
    ptBounds.addPadding(pad);
    this->strokeBounds = this->strokeBounds.unite(ptBounds);
}
