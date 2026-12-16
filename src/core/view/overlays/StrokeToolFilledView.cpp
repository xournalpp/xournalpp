#include "StrokeToolFilledView.h"

#include <algorithm>
#include <cmath>

#include "model/Stroke.h"
#include "util/Assert.h"
#include "util/Color.h"
#include "util/Range.h"
#include "util/raii/CairoWrappers.h"
#include "view/Repaintable.h"
#include "view/StrokeViewHelper.h"

using namespace xoj::view;

static const Point& setupFirstPoint(const Stroke& s) {
    const auto& pts = s.getPointVector();
    xoj_assert(!pts.empty());
    return pts.front();
}

StrokeToolFilledView::StrokeToolFilledView(const StrokeHandler* strokeHandler, const Stroke& stroke,
                                           Repaintable* parent):
        StrokeToolView(strokeHandler, stroke, parent), filling(stroke.getFill() / 255.0, setupFirstPoint(stroke)) {}

StrokeToolFilledView::~StrokeToolFilledView() noexcept = default;

void StrokeToolFilledView::drawFilling(cairo_t* cr, const std::vector<Point>& pts) const {
    this->filling.appendSegments(pts);

    bool recreated = false;
    if (this->maskNeedsRecreate(this->fillMask, cr)) {
        Mask newMask = this->createMask(cr);
        if (!newMask.isInitialized()) {
            return;
        }
        this->fillMask = std::move(newMask);
        recreated = true;
    }

    if (recreated) {
        if (!this->singleDot && this->filling.contour.size() > 1) {
            StrokeViewHelper::pathToCairo(this->fillMask.get(), this->filling.contour);
            cairo_fill(this->fillMask.get());
        }
    } else if (pts.size() > 1) {
        const Range wipe = this->computePaddedWipeRange(pts, this->fillMask.getZoom());
        if (wipe.isValid() && !wipe.empty()) {
            this->fillMask.wipeRange(wipe);
            xoj::util::CairoSaveGuard maskGuard(this->fillMask.get());
            cairo_rectangle(this->fillMask.get(), wipe.minX, wipe.minY, wipe.getWidth(), wipe.getHeight());
            cairo_clip(this->fillMask.get());
            StrokeViewHelper::pathToCairo(this->fillMask.get(), this->filling.contour);
            cairo_fill(this->fillMask.get());
        }
    }

    if (this->fillMask.isInitialized()) {
        xoj::util::CairoSaveGuard fillGuard(cr);
        Util::cairo_set_source_rgbi(cr, strokeColor, this->filling.alpha);
        this->blitMaskClipped(cr, this->fillMask);
    }
}

void StrokeToolFilledView::on(StrokeToolView::AddPointRequest, const Point& p) {
    this->singleDot = false;
    xoj_assert(!this->pointBuffer.empty());
    Point lastPoint = this->pointBuffer.back();
    this->pointBuffer.emplace_back(p);
    this->recordSegmentBounds(lastPoint, p);
    auto rg = this->getRepaintRange(lastPoint, p);
    // Add the first point, so that the range covers all the filling changes
    rg.addPoint(this->filling.firstPoint.x, this->filling.firstPoint.y);
    this->parent->flagDirtyRegion(rg);
}

void StrokeToolFilledView::on(StrokeToolView::ThickenFirstPointRequest, double newWidth) {
    StrokeToolView::on(THICKEN_FIRST_POINT_REQUEST, newWidth);
    if (!this->filling.contour.empty()) {
        this->filling.contour.back().z = newWidth;
    }
}

void StrokeToolFilledView::on(StrokeToolView::StrokeReplacementRequest, const Stroke& newStroke) {
    StrokeToolView::on(STROKE_REPLACEMENT_REQUEST, newStroke);
    this->fillMask.reset();
    this->filling.contour = this->pointBuffer;
    if (!this->pointBuffer.empty()) {
        const Point& fp = this->pointBuffer.front();
        this->filling.firstPoint = xoj::util::Point<double>(fp.x, fp.y);
    }
}

Range StrokeToolFilledView::computePaddedWipeRange(const std::vector<Point>& pts, double maskZoom) const {
    Range wipe(this->filling.firstPoint.x, this->filling.firstPoint.y);
    for (const auto& p: pts) {
        wipe.addPoint(p.x, p.y);
    }
    if (wipe.isValid()) {
        const double zoom = std::max(0.1, maskZoom);
        const double pad = 0.5 * this->strokeWidth + 2.0 / zoom;
        wipe.addPadding(pad);
        wipe.minX = std::floor(wipe.minX * zoom) / zoom;
        wipe.minY = std::floor(wipe.minY * zoom) / zoom;
        wipe.maxX = std::ceil(wipe.maxX * zoom) / zoom;
        wipe.maxY = std::ceil(wipe.maxY * zoom) / zoom;
    }
    return wipe;
}

void StrokeToolFilledView::FillingData::appendSegments(const std::vector<Point>& pts) {
    xoj_assert(!pts.empty());
    // Add new points to the contour
    // contour.back() == pts.front(), so we skip it.
    std::copy(std::next(pts.begin()), pts.end(), std::back_inserter(contour));
}
