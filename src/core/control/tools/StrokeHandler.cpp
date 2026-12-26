#include "StrokeHandler.h"

#include <algorithm>  // for max, min
#include <cmath>      // for ceil, pow, abs
#include <limits>     // for numeric_limits
#include <memory>     // for unique_ptr, mak...
#include <utility>    // for move
#include <vector>     // for vector

#include <gdk/gdk.h>         // for GdkEventKey
#include <gdk/gdkkeysyms.h>  // for GDK_KEY_Escape

#include "control/Control.h"                          // for Control
#include "control/ToolEnums.h"                        // for DRAWING_TYPE_ST...
#include "control/ToolHandler.h"                      // for ToolHandler
#include "control/layer/LayerController.h"            // for LayerController
#include "control/settings/Settings.h"                // for Settings
#include "control/settings/SettingsEnums.h"           // for EmptyLastPageAppendType
#include "control/shaperecognizer/ShapeRecognizer.h"  // for ShapeRecognizer
#include "control/tools/InputHandler.h"               // for InputHandler::P...
#include "control/tools/SnapToGridInputHandler.h"     // for SnapToGridInput...
#include "gui/inputdevices/InputEvents.h"             // for KeyEvent
#include "gui/inputdevices/PositionInputData.h"       // for PositionInputData
#include "model/Document.h"                           // for Document
#include "model/Element.h"
#include "model/Layer.h"                                    // for Layer
#include "model/LineStyle.h"                                // for LineStyle
#include "model/Stroke.h"                                   // for Stroke, STROKE_...
#include "model/XojPage.h"                                  // for XojPage
#include "undo/InsertUndoAction.h"                          // for InsertUndoAction
#include "undo/RecognizerUndoAction.h"                      // for RecognizerUndoA...
#include "undo/UndoRedoHandler.h"                           // for UndoRedoHandler
#include "util/Assert.h"                                    // for xoj_assert
#include "util/DispatchPool.h"                              // for DispatchPool
#include "util/Range.h"                                     // for Range
#include "util/Rectangle.h"                                 // for Rectangle, util
#include "view/overlays/StrokeToolFilledHighlighterView.h"  // for StrokeToolFilledHighlighterView
#include "view/overlays/StrokeToolFilledView.h"             // for StrokeToolFilledView
#include "view/overlays/StrokeToolView.h"                   // for StrokeToolView

#include "StrokeStabilizer.h"  // for Base, get

using xoj::util::Rectangle;

StrokeHandler::StrokeHandler(Control* control, const PageRef& page):
        InputHandler(control, page),
        snappingHandler(control->getSettings()),
        stabilizer(StrokeStabilizer::get(control->getSettings())),
        viewPool(std::make_shared<xoj::util::DispatchPool<xoj::view::StrokeToolView>>()) {
    snappingHandler.setPageRef(page);
}

StrokeHandler::~StrokeHandler() = default;

auto StrokeHandler::onKeyPressEvent(const KeyEvent& event) -> bool {
    if (this->liveShapeEdit && event.keyval == GDK_KEY_Escape) {
        revertLiveShapeToFreehand();
        return true;
    }
    return false;
}

void StrokeHandler::resetHoldToShapeTimer(const Point& pagePoint) {
    if (this->liveShapeEdit || this->holdToShapeSuppressed || !this->stroke) {
        return;
    }
    const Settings* settings = this->control->getSettings();
    if (!settings->isHoldToShapeEnabled()) {
        return;
    }
    if (this->control->getToolHandler()->getDrawingType() != DRAWING_TYPE_DEFAULT) {
        return;
    }
    if (this->holdTimer && pagePoint.lineLengthTo(this->holdAnchorPoint) < HOLD_MOVE_THRESHOLD) {
        return;
    }
    this->holdAnchorPoint = pagePoint;
    this->holdTimer = g_timeout_add(settings->getHoldToShapeDelayMs(), &StrokeHandler::onHoldToShapeTimeout, this);
}

gboolean StrokeHandler::onHoldToShapeTimeout(gpointer data) {
    auto* self = static_cast<StrokeHandler*>(data);
    self->holdTimer.consume();

    if (!self->stroke || self->liveShapeEdit) {
        return G_SOURCE_REMOVE;
    }
    if (self->stroke->getPointCount() < 3) {
        return G_SOURCE_REMOVE;
    }

    ShapeRecognizer reco;
    auto recognized =
            reco.recognizePatterns(self->stroke.get(), self->control->getSettings()->getStrokeRecognizerMinSize());
    if (!recognized) {
        return G_SOURCE_REMOVE;
    }

    recognized->setWidth(self->stroke->hasPressure() ? self->stroke->getAvgPressure() : self->stroke->getWidth());

    Range dirty = Range(self->stroke->getBoundingBox()).unite(Range(recognized->getBoundingBox()));
    dirty.addPadding(std::max(self->stroke->getWidth(), recognized->getWidth()) + 4.0);

    LiveShapeEdit edit;
    edit.basePoints = recognized->getPointVector();

    if (edit.basePoints.size() == 2) {
        const double d0 = edit.basePoints[0].lineLengthTo(self->holdAnchorPoint);
        const double d1 = edit.basePoints[1].lineLengthTo(self->holdAnchorPoint);
        if (d0 < d1) {
            edit.lineFixedIdx = 1;
            edit.lineMovingIdx = 0;
        } else {
            edit.lineFixedIdx = 0;
            edit.lineMovingIdx = 1;
        }
    } else {
        const auto bb = recognized->getBoundingBox();
        edit.center = Point(bb.x + bb.width * 0.5, bb.y + bb.height * 0.5);
        edit.anchorDist = std::max(5.0, self->holdAnchorPoint.lineLengthTo(edit.center));
        edit.anchorAngle = std::atan2(self->holdAnchorPoint.y - edit.center.y, self->holdAnchorPoint.x - edit.center.x);
        edit.isCircle = edit.basePoints.size() >= 16;
    }

    edit.shape = std::move(recognized);
    self->liveShapeEdit = std::move(edit);
    self->viewPool->dispatch(xoj::view::StrokeToolView::LIVE_PREVIEW_REQUEST, *self->liveShapeEdit->shape, dirty);
    return G_SOURCE_REMOVE;
}

void StrokeHandler::updateLiveShape(const Point& currentPoint, bool snapAngle) {
    if (!this->liveShapeEdit || !this->liveShapeEdit->shape || this->liveShapeEdit->basePoints.empty()) {
        return;
    }

    auto& edit = *this->liveShapeEdit;
    const Range oldRange(edit.shape->getBoundingBox());
    std::vector<Point> updated = edit.basePoints;

    if (updated.size() == 2) {
        const Point fixed = updated[edit.lineFixedIdx];
        Point target(currentPoint.x, currentPoint.y);
        if (snapAngle) {
            const double len = fixed.lineLengthTo(target);
            constexpr double step = M_PI / 12.0;  // 15-degree increments
            const double angle = std::round(std::atan2(target.y - fixed.y, target.x - fixed.x) / step) * step;
            target.x = fixed.x + len * std::cos(angle);
            target.y = fixed.y + len * std::sin(angle);
        }
        updated[edit.lineMovingIdx] = target;
    } else {
        const double dist = std::max(3.0, currentPoint.lineLengthTo(edit.center));
        const double scale = std::clamp(dist / edit.anchorDist, 0.15, 10.0);
        double dTheta = 0.0;
        if (!edit.isCircle) {
            const double curAngle = std::atan2(currentPoint.y - edit.center.y, currentPoint.x - edit.center.x);
            dTheta = curAngle - edit.anchorAngle;
            if (snapAngle) {
                constexpr double step = M_PI / 12.0;
                dTheta = std::round(dTheta / step) * step;
            }
        }
        const double cosA = std::cos(dTheta);
        const double sinA = std::sin(dTheta);
        const double cx = edit.center.x;
        const double cy = edit.center.y;

        for (auto& pt: updated) {
            const double dx = (pt.x - cx) * scale;
            const double dy = (pt.y - cy) * scale;
            pt.x = cx + dx * cosA - dy * sinA;
            pt.y = cy + dx * sinA + dy * cosA;
        }
    }

    edit.shape->setPointVector(std::move(updated));

    Range dirty = oldRange.unite(Range(edit.shape->getBoundingBox()));
    dirty.addPadding(edit.shape->getWidth() + 4.0);
    this->viewPool->dispatch(xoj::view::StrokeToolView::LIVE_PREVIEW_REQUEST, *edit.shape, dirty);
}

void StrokeHandler::revertLiveShapeToFreehand() {
    if (!this->liveShapeEdit || !this->stroke) {
        return;
    }
    Range dirty = Range(this->liveShapeEdit->shape->getBoundingBox()).unite(Range(this->stroke->getBoundingBox()));
    dirty.addPadding(std::max(this->liveShapeEdit->shape->getWidth(), this->stroke->getWidth()) + 4.0);
    this->liveShapeEdit.reset();
    this->holdToShapeSuppressed = true;
    this->viewPool->dispatch(xoj::view::StrokeToolView::LIVE_PREVIEW_REQUEST, *this->stroke, dirty);
}

auto StrokeHandler::onKeyReleaseEvent(const KeyEvent&) -> bool { return false; }

auto StrokeHandler::onMotionNotifyEvent(const PositionInputData& pos, double zoom) -> bool {
    if (!stroke) {
        return false;
    }

    if (pos.pressure == 0) {
        /**
         * Some devices emit a move event with pressure 0 when lifting the stylus tip
         * Ignore those events
         */
        return true;
    }

    const Point pagePoint(pos.x / zoom, pos.y / zoom);
    if (this->liveShapeEdit) {
        updateLiveShape(pagePoint, pos.isShiftDown());
        return true;
    }

    stabilizer->processEvent(pos);
    resetHoldToShapeTimer(pagePoint);
    return true;
}

void StrokeHandler::paintTo(Point point) {
    if (this->hasPressure && point.z > 0.0) {
        point.z *= this->stroke->getWidth();
    }

    size_t pointCount = stroke->getPointCount();

    if (pointCount > 0) {
        Point endPoint = stroke->getPoint(pointCount - 1);
        double distance = point.lineLengthTo(endPoint);
        if (distance < PIXEL_MOTION_THRESHOLD) {  //(!validMotion(point, endPoint)) {
            if (pointCount == 1 && this->hasPressure && endPoint.z < point.z) {
                // Record the possible increase in pressure for the first point
                this->stroke->setLastPressure(point.z);
                this->viewPool->dispatch(xoj::view::StrokeToolView::THICKEN_FIRST_POINT_REQUEST, point.z);
            }
            return;
        }
        if (this->hasPressure) {
            /**
             * Both device and tool are pressure sensitive
             */
            if (const double widthDelta = point.z - endPoint.z;
                -widthDelta > MAX_WIDTH_VARIATION || widthDelta > MAX_WIDTH_VARIATION) {
                /**
                 * If the width variation is to big, decompose into shorter segments.
                 * Those segments can not be shorter than PIXEL_MOTION_THRESHOLD
                 */
                double nbSteps = std::min(std::ceil(std::abs(widthDelta) / MAX_WIDTH_VARIATION),
                                          std::floor(distance / PIXEL_MOTION_THRESHOLD));
                double stepLength = 1.0 / nbSteps;
                Point increment((point.x - endPoint.x) * stepLength, (point.y - endPoint.y) * stepLength,
                                widthDelta * stepLength);
                endPoint.z += increment.z;

                for (int i = 1; i < static_cast<int>(nbSteps); i++) {  // The last step is done below
                    endPoint.x += increment.x;
                    endPoint.y += increment.y;
                    endPoint.z += increment.z;
                    drawSegmentTo(endPoint);
                }
            }
        }
    }
    drawSegmentTo(point);
}

void StrokeHandler::drawSegmentTo(const Point& point) {

    this->stroke->addPoint(this->hasPressure ? point : Point(point.x, point.y));
    this->viewPool->dispatch(xoj::view::StrokeToolView::ADD_POINT_REQUEST, this->stroke->getPointVector().back());
    return;
}

void StrokeHandler::onSequenceCancelEvent() {
    this->holdTimer.cancel();
    this->holdToShapeSuppressed = false;
    Range cancelRange;
    if (this->liveShapeEdit && this->liveShapeEdit->shape) {
        cancelRange = Range(this->liveShapeEdit->shape->getBoundingBox());
        cancelRange.addPadding(this->liveShapeEdit->shape->getWidth() + 4.0);
    }
    this->liveShapeEdit.reset();
    if (this->stroke) {
        cancelRange = cancelRange.unite(Range(this->stroke->getBoundingBox()));
        this->viewPool->dispatchAndClear(xoj::view::StrokeToolView::CANCELLATION_REQUEST, cancelRange);
        stroke.reset();
    }
}

void StrokeHandler::finalizeStroke(double pressure) {
    if (!stroke) {
        return;
    }

    /**
     * The stabilizer may have added a gap between the end of the stroke and the input device
     * Fill this gap.
     */
    stabilizer->finalizeStroke();

    // Backward compatibility and also easier to handle for me;-)
    // I cannot draw a line with one point, to draw a visible line I need two points,
    // twice the same Point is also OK
    if (auto const& pv = stroke->getPointVector(); pv.size() == 1) {
        const Point pt = pv.front();  // Make a copy, otherwise stroke->addPoint(pt); in UB
        if (this->hasPressure) {
            // Pressure inference provides a pressure value to the last event. Most devices set this value to 0.
            const double newPressure = std::max(pt.z, pressure * this->stroke->getWidth());
            this->stroke->setLastPressure(newPressure);
            this->viewPool->dispatch(xoj::view::StrokeToolView::THICKEN_FIRST_POINT_REQUEST, newPressure);
        }
        stroke->addPoint(pt);
    }

    stroke->freeUnusedPointItems();
}

void StrokeHandler::onButtonReleaseEvent(const PositionInputData& pos, double zoom) {
    this->holdTimer.cancel();
    if (!stroke) {
        this->liveShapeEdit.reset();
        return;
    }
    if (this->liveShapeEdit) {
        stroke->freeUnusedPointItems();
    } else {
        finalizeStroke(pos.pressure);
    }

    Layer* layer = page->getSelectedLayer();

    UndoRedoHandler* undo = control->getUndoRedoHandler();
    undo->addUndoAction(std::make_unique<InsertUndoAction>(page, layer, stroke.get()));

    Settings* settings = control->getSettings();
    if (settings->getEmptyLastPageAppend() == EmptyLastPageAppendType::OnDrawOfLastPage) {
        auto* doc = control->getDocument();
        doc->lock_shared();
        auto pdfPageCount = doc->getPdfPageCount();
        auto lastPage = doc->getPageCount() - 1;
        doc->unlock_shared();
        if (pdfPageCount == 0) {
            auto currentPage = control->getCurrentPageNo();
            if (currentPage == lastPage) {
                control->insertNewPage(currentPage + 1, true);
            }
        }
    }

    if (this->liveShapeEdit && this->liveShapeEdit->shape) {
        auto committed = std::move(this->liveShapeEdit->shape);
        this->liveShapeEdit.reset();
        strokeRecognizerDetected(std::move(committed), layer);
        return;
    }

    ToolHandler* h = control->getToolHandler();
    if (h->getDrawingType() == DRAWING_TYPE_SHAPE_RECOGNIZER) {
        ShapeRecognizer reco;

        auto recognized = reco.recognizePatterns(stroke.get(), control->getSettings()->getStrokeRecognizerMinSize());

        if (recognized) {
            // strokeRecognizerDetected handles the repainting and the deletion of the views.
            strokeRecognizerDetected(std::move(recognized), layer);
            return;
        }
    }

    auto ptr = stroke.get();
    Document* doc = control->getDocument();
    doc->lock();
    layer->addElement(std::move(stroke));
    doc->unlock();

    // Blitt the stroke to the page's buffer and delete all views.
    // Passing the empty Range() as no actual redrawing is necessary at this point
    this->viewPool->dispatchAndClear(xoj::view::StrokeToolView::FINALIZATION_REQUEST, Range());

    page->fireElementChanged(ptr);
}

void StrokeHandler::strokeRecognizerDetected(std::unique_ptr<Stroke> recognized, Layer* layer) {
    recognized->setWidth(stroke->hasPressure() ? stroke->getAvgPressure() : stroke->getWidth());

    // snapping
    if (control->getSettings()->getSnapRecognizedShapesEnabled()) {
        Rectangle<double> oldSnappedBounds = recognized->getSnappedBounds();
        Point topLeft = Point(oldSnappedBounds.x, oldSnappedBounds.y);
        Point topLeftSnapped = snappingHandler.snapToGrid(topLeft, false);

        recognized->move(topLeftSnapped.x - topLeft.x, topLeftSnapped.y - topLeft.y);
        Rectangle<double> snappedBounds = recognized->getSnappedBounds();
        Point belowRight = Point(snappedBounds.x + snappedBounds.width, snappedBounds.y + snappedBounds.height);
        Point belowRightSnapped = snappingHandler.snapToGrid(belowRight, false);

        double fx = (std::abs(snappedBounds.width) > std::numeric_limits<double>::epsilon()) ?
                            (belowRightSnapped.x - topLeftSnapped.x) / snappedBounds.width :
                            1;
        double fy = (std::abs(snappedBounds.height) > std::numeric_limits<double>::epsilon()) ?
                            (belowRightSnapped.y - topLeftSnapped.y) / snappedBounds.height :
                            1;
        recognized->scale(topLeftSnapped.x, topLeftSnapped.y, fx, fy, 0, false);
    }

    UndoRedoHandler* undo = control->getUndoRedoHandler();
    auto recognizedPtr = recognized.get();
    auto strokePtr = stroke.get();
    undo->addUndoAction(std::make_unique<RecognizerUndoAction>(page, layer, std::move(stroke), recognizedPtr));

    Document* doc = control->getDocument();
    doc->lock();
    layer->addElement(std::move(recognized));
    doc->unlock();

    Range range = Range(recognizedPtr->getBoundingBox()).unite(Range(strokePtr->getBoundingBox()));

    this->viewPool->dispatch(xoj::view::StrokeToolView::STROKE_REPLACEMENT_REQUEST, *recognizedPtr);

    // Blitt the new stroke to the page's buffer, delete all the views and refresh the area (so the recognized stroke
    // gets displayed instead of the old one).
    this->viewPool->dispatchAndClear(xoj::view::StrokeToolView::FINALIZATION_REQUEST, range);
    page->fireElementChanged(recognizedPtr);
}

void StrokeHandler::onButtonPressEvent(const PositionInputData& pos, double zoom) {
    xoj_assert(!stroke);
    this->holdTimer.cancel();
    this->liveShapeEdit.reset();
    this->holdToShapeSuppressed = false;

    this->buttonDownPoint.x = pos.x / zoom;
    this->buttonDownPoint.y = pos.y / zoom;

    stroke = createStroke(this->control);

    this->hasPressure = this->stroke->getToolType().isPressureSensitive() && pos.pressure != Point::NO_PRESSURE;

    const double width = this->hasPressure ? pos.pressure * stroke->getWidth() : Point::NO_PRESSURE;
    stroke->addPoint(Point(this->buttonDownPoint.x, this->buttonDownPoint.y, width));

    stabilizer->initialize(this, zoom, pos);
}

void StrokeHandler::onButtonDoublePressEvent(const PositionInputData&, double) {
    // nothing to do
}

auto StrokeHandler::createView(xoj::view::Repaintable* parent) const -> std::unique_ptr<xoj::view::OverlayView> {
    xoj_assert(this->stroke);
    const Stroke& s = *this->stroke;
    if (s.getFill() != -1) {
        if (s.getToolType() == StrokeTool::HIGHLIGHTER) {
            // Filled highlighter requires to wipe the mask entirely at every iteration
            // It has a dedicated view class.
            return std::make_unique<xoj::view::StrokeToolFilledHighlighterView>(this, s, parent);
        } else {
            return std::make_unique<xoj::view::StrokeToolFilledView>(this, s, parent);
        }
    } else {
        return std::make_unique<xoj::view::StrokeToolView>(this, s, parent);
    }
}

auto StrokeHandler::getViewPool() const -> const std::shared_ptr<xoj::util::DispatchPool<xoj::view::StrokeToolView>>& {
    return viewPool;
}
