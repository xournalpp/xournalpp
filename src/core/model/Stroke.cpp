#include "Stroke.h"

#include <algorithm>  // for min, max, copy
#include <cmath>      // for abs, hypot, sqrt
#include <cstdint>    // for uint64_t
#include <iterator>   // for back_insert_iterator
#include <limits>     // for numeric_limits
#include <memory>
#include <numeric>   // for accumulate
#include <optional>  // for optional, nullopt
#include <string>    // for to_string, operator<<

#include <cairo.h>  // for cairo_matrix_translate
#include <glib.h>   // for g_free, g_message

#include "eraser/PaddedBox.h"                     // for PaddedBox
#include "model/AudioContent.h"                   // for AudioContent
#include "model/Element.h"                        // for Element, ELEMENT_ST...
#include "model/LineStyle.h"                      // for LineStyle
#include "model/Point.h"                          // for Point, Point::NO_PR...
#include "util/Assert.h"                          // for xoj_assert
#include "util/BasePointerIterator.h"             // for BasePointerIterator
#include "util/Interval.h"                        // for Interval
#include "util/Matrix.h"                          // for Matrix
#include "util/PairView.h"                        // for PairView<>::BaseIte...
#include "util/PairView.h"                        // for PairView
#include "util/PlaceholderString.h"               // for PlaceholderString
#include "util/Point.h"                           // for xoj::util::Point<>
#include "util/Rectangle.h"                       // for Rectangle
#include "util/SmallVector.h"                     // for SmallVector
#include "util/TinyVector.h"                      // for TinyVector
#include "util/i18n.h"                            // for FC, FORMAT_STR
#include "util/raii/CairoWrappers.h"
#include "util/serdesstream.h"                    // for serdes_stream
#include "util/serializing/ObjectInputStream.h"   // for ObjectInputStream
#include "util/serializing/ObjectOutputStream.h"  // for ObjectOutputStream

#include "PathParameter.h"  // for PathParameter
#include "config-debug.h"   // for ENABLE_ERASER_DEBUG

using xoj::util::Rectangle;

#define COMMA ,
// #define ENABLE_ERASER_DEBUG // See config-debug.h.in
#ifdef ENABLE_ERASER_DEBUG
#include <iomanip>  // for operator<<, setw
#include <sstream>  // for operator<<, basic_o...

#define DEBUG_ERASER(f) f
#else
#define DEBUG_ERASER(f)
#endif

template <typename Float>
constexpr void updateBoundingBox(Rectangle<Float>& box, Point const& p, double half_width) {
    {
        Float x2 = box.x + box.width;
        Float y2 = box.y + box.height;

        box.x = std::min(box.x, p.x - half_width);
        box.y = std::min(box.y, p.y - half_width);
        x2 = std::max(x2, p.x + half_width);
        y2 = std::max(y2, p.y + half_width);
        box.width = x2 - box.x;
        box.height = y2 - box.y;
    }
}

template <typename Float>
constexpr void updateSnappedBounds(Rectangle<Float>& snap, Point const& p) {
    {
        Float snapx2 = snap.x + snap.width;
        Float snapy2 = snap.y + snap.height;

        snap.x = std::min(snap.x, p.x);
        snap.y = std::min(snap.y, p.y);
        snapx2 = std::max(snapx2, p.x);
        snapy2 = std::max(snapy2, p.y);
        snap.width = snapx2 - snap.x;
        snap.height = snapy2 - snap.y;
    }
}


Stroke::Stroke(): Element(ELEMENT_STROKE) {}

Stroke::~Stroke() = default;

/**
 * Clone style attributes, but not the data (position, pressure etc.)
 */
void Stroke::applyStyleFrom(const Stroke* other) {
    setColor(other->getColor());
    setToolType(other->getToolType());
    setWidth(other->getWidth());
    setFill(other->getFill());
    setStrokeCapStyle(other->getStrokeCapStyle());
    setLineStyle(other->getLineStyle());

    static_cast<AudioContent&>(*this) = *other;
}

auto Stroke::cloneStroke() const -> std::unique_ptr<Stroke> {
    auto s = std::make_unique<Stroke>();
    s->applyStyleFrom(this);
    s->points = this->points;
    s->boundingBox = this->boundingBox;
    s->snappedBounds = this->snappedBounds;
    s->sizeCalculated.store(this->sizeCalculated.load(std::memory_order_acquire), std::memory_order_relaxed);
    return s;
}

auto Stroke::clone() const -> ElementPtr { return this->cloneStroke(); }

std::unique_ptr<Stroke> Stroke::cloneSection(const PathParameter& lowerBound, const PathParameter& upperBound) const {
    xoj_assert(lowerBound.isValid() && upperBound.isValid());
    xoj_assert(lowerBound <= upperBound);
    xoj_assert(upperBound.index < this->points.size() - 1);

    auto s = std::make_unique<Stroke>();
    s->applyStyleFrom(this);

    s->points.reserve(upperBound.index - lowerBound.index + 2);

    s->points.emplace_back(this->getPoint(lowerBound));

    auto beginIt = std::next(this->points.cbegin(), (std::ptrdiff_t)lowerBound.index + 1);
    auto endIt = std::next(this->points.cbegin(), (std::ptrdiff_t)upperBound.index + 1);
    std::copy(beginIt, endIt, std::back_inserter(s->points));

    s->points.emplace_back(this->getPoint(upperBound));

    // Remove unused pressure value
    s->points.back().z = Point::NO_PRESSURE;

    return s;
}

std::unique_ptr<Stroke> Stroke::cloneCircularSectionOfClosedStroke(const PathParameter& startParam,
                                                                   const PathParameter& endParam) const {
    xoj_assert(startParam.isValid() && endParam.isValid());
    xoj_assert(endParam < startParam);
    xoj_assert(startParam.index < this->points.size() - 1);

    auto s = std::make_unique<Stroke>();
    s->applyStyleFrom(this);

    s->points.reserve(this->points.size() - startParam.index + endParam.index + 1);

    s->points.emplace_back(this->getPoint(startParam));

    auto startIt = std::next(this->points.cbegin(), (std::ptrdiff_t)startParam.index + 1);
    // Skip the last point: points.back().equalPos(points.front()) == true and we want this point only once
    xoj_assert(startIt != this->points.cend());
    std::copy(startIt, std::prev(this->points.cend()), std::back_inserter(s->points));

    auto endIt = std::next(this->points.cbegin(), (std::ptrdiff_t)endParam.index + 1);
    std::copy(this->points.cbegin(), endIt, std::back_inserter(s->points));

    s->points.emplace_back(this->getPoint(endParam));

    // Remove unused pressure value
    s->points.back().z = Point::NO_PRESSURE;

    return s;
}

void Stroke::serialize(ObjectOutputStream& out) const {
    out.writeObject("Stroke");

    this->Element::serialize(out);
    this->AudioContent::serialize(out);

    out.writeDouble(this->width);

    out.writeInt(this->toolType);

    out.writeInt(fill);

    out.writeInt(this->capStyle);

    out.writeData(this->points.data(), this->points.size(), sizeof(Point));

    this->lineStyle.serialize(out);

    out.endObject();
}

void Stroke::readSerialized(ObjectInputStream& in) {
    in.readObject("Stroke");

    this->Element::readSerialized(in);
    this->AudioContent::readSerialized(in);

    this->width = in.readDouble();

    this->toolType = static_cast<StrokeTool::Value>(in.readInt());

    this->fill = in.readInt();

    this->capStyle = static_cast<StrokeCapStyle::Value>(in.readInt());

    in.readData(this->points);
    this->lineStyle.readSerialized(in);

    in.endObject();
}

/**
 * Option to fill the shape:
 *  -1: The shape is not filled
 * 255: The shape is fully opaque filled
 * ...
 *   1: The shape is nearly fully transparent filled
 */
auto Stroke::getFill() const -> int { return fill; }

/**
 * Option to fill the shape:
 *  -1: The shape is not filled
 * 255: The shape is fully opaque filled
 * ...
 *   1: The shape is nearly fully transparent filled
 */
void Stroke::setFill(int fill) { this->fill = fill; }

void Stroke::setWidth(double width) {
    this->width = width;
    this->sizeCalculated = false;
}

auto Stroke::getWidth() const -> double { return this->width; }

auto Stroke::isInSelection(ShapeContainer* container) const -> bool {
    for (const auto& p: this->points) {
        if (!container->contains(p.x, p.y)) {
            return false;
        }
    }

    return true;
}

void Stroke::addPoint(const Point& p) {
    this->points.emplace_back(p);
    if (!sizeCalculated) {
        return;
    }

    if (hasPressure()) {
        updateBoundsLastTwoPressures();
    } else {
        updateBoundingBox(Element::boundingBox, p, 0.5 * this->width);
        updateSnappedBounds(Element::snappedBounds, p);
    }
}

auto Stroke::getPointCount() const -> size_t { return this->points.size(); }

auto Stroke::getPointVector() const -> std::vector<Point> const& { return points; }

void Stroke::deletePointsFrom(size_t index) {
    points.resize(std::min(index, points.size()));
    this->sizeCalculated = false;
}

auto Stroke::getPoint(size_t index) const -> Point {
    if (index < 0 || index >= this->points.size()) {
        g_warning("Stroke::getPoint(%zu) out of bounds!", index);
        return Point(0., 0., Point::NO_PRESSURE);
    }
    return points.at(index);
}

Point Stroke::getPoint(PathParameter parameter) const {
    xoj_assert(parameter.isValid() && parameter.index < this->points.size() - 1);

    const Point& p = this->points[parameter.index];
    Point res = p.relativeLineTo(this->points[parameter.index + 1], parameter.t);
    res.z = p.z;  // The point's width should be that of the segment's first point
    return res;
}

auto Stroke::getPoints() const -> const Point* { return this->points.data(); }

void Stroke::setPointVectorInternal(const Range* const snappingBox) {
    if (!snappingBox || this->points.empty() || this->points.front().z != Point::NO_PRESSURE) {
        // We cannot deduce the bounding box from the snapping box if the stroke has pressure values
        this->sizeCalculated = false;
    } else {
        xoj_assert(snappingBox->isValid());
        this->snappedBounds = xoj::util::Rectangle<double>(*snappingBox);

        this->boundingBox.x = snappingBox->minX - 0.5 * this->width;
        this->boundingBox.y = snappingBox->minY - 0.5 * this->width;
        this->boundingBox.width = snappingBox->getWidth() + this->width;
        this->boundingBox.height = snappingBox->getHeight() + this->width;
        this->sizeCalculated = true;
    }
}

void Stroke::setPointVector(const std::vector<Point>& other, const Range* const snappingBox) {
    this->points = other;
    this->setPointVectorInternal(snappingBox);
}

void Stroke::setPointVector(std::vector<Point>&& other, const Range* const snappingBox) {
    this->points = std::move(other);
    this->setPointVectorInternal(snappingBox);
}


void Stroke::freeUnusedPointItems() { this->points = {begin(this->points), end(this->points)}; }

void Stroke::setToolType(StrokeTool type) { this->toolType = type; }

auto Stroke::getToolType() const -> StrokeTool { return this->toolType; }

void Stroke::setLineStyle(const LineStyle& style) { this->lineStyle = style; }

auto Stroke::getLineStyle() const -> const LineStyle& { return this->lineStyle; }

void Stroke::move(double dx, double dy) {
    for (auto&& point: points) {
        point.x += dx;
        point.y += dy;
    }
    this->boundingBox = this->boundingBox.translated(dx, dy);
    Element::snappedBounds = Element::snappedBounds.translated(dx, dy);
}

auto Stroke::getOrigin() const -> const xoj::util::Point<double>& {
    xoj_assert(!this->points.empty());
    return points.front().getPosition();
}

void Stroke::rotate(double x0, double y0, double th) {
    auto matrix = xoj::util::Matrix::TRANSLATION(x0, y0);
    matrix = matrix.rotate(th);
    matrix = matrix.translate(-x0, -y0);

    for (auto&& p: points) {
        auto coords = matrix * p.getPosition();
        p.x = coords.x;
        p.y = coords.y;
    }
    this->sizeCalculated = false;
    // Width and Height will likely be changed after this operation
}

void Stroke::scale(double x0, double y0, double fx, double fy, double rotation, bool restoreLineWidth) {
    double fz = (restoreLineWidth) ? 1 : sqrt(std::abs(fx * fy));

    auto matrix = xoj::util::Matrix::TRANSLATION(x0, y0);
    matrix = matrix.rotate(rotation);
    matrix = matrix.scale(fx, fy);
    matrix = matrix.rotate(-rotation);
    matrix = matrix.translate(-x0, -y0);

    for (auto&& p: points) {
        auto coords = matrix * p.getPosition();
        p.x = coords.x;
        p.y = coords.y;
        if (p.z != Point::NO_PRESSURE) {
            p.z *= fz;
        }
    }
    this->width *= fz;

    this->sizeCalculated = false;
}

auto Stroke::hasPressure() const -> bool {
    if (!this->points.empty()) {
        return this->points[0].z != Point::NO_PRESSURE;
    }
    return false;
}

auto Stroke::getAvgPressure() const -> double {
    return std::accumulate(begin(this->points), end(this->points), 0.0,
                           [](double l, Point const& p) { return l + p.z; }) /
           static_cast<double>(this->points.size());
}

void Stroke::updateBoundsLastTwoPressures() {
    if (!sizeCalculated || this->points.empty()) {
        return;
    }

    auto const pointCount = this->getPointCount();
    xoj_assert(pointCount >= 2);

    Point& p = this->points.back();
    Point& p2 = this->points[pointCount - 2];
    double pressure = p2.z;

    updateSnappedBounds(snappedBounds, p);
    updateBoundingBox(boundingBox, p, 0.5 * pressure);
    updateBoundingBox(boundingBox, p2, 0.5 * pressure);
}

void Stroke::scalePressure(double factor) {
    if (!hasPressure()) {
        return;
    }
    for (auto&& p: this->points) {
        p.z *= factor;
    }
    this->sizeCalculated = false;
}

void Stroke::setLastPressure(double pressure) {
    if (!this->points.empty()) {
        xoj_assert(pressure != Point::NO_PRESSURE);
        Point& back = this->points.back();
        back.z = pressure;
    }
}

void Stroke::setSecondToLastPressure(double pressure) {
    auto const pointCount = this->getPointCount();
    if (pointCount >= 2) {
        Point& p = this->points[pointCount - 2];
        p.z = pressure;
        updateBoundsLastTwoPressures();
    }
}

void Stroke::setPressure(const std::vector<double>& pressure) {
    // The last pressure is not used - as there is no line drawn from this point
    if (this->points.size() - 1 != pressure.size()) {
        g_warning("invalid pressure point count: %s, expected %s", std::to_string(pressure.size()).data(),
                  std::to_string(this->points.size() - 1).data());
    }

    auto max_size = std::min(pressure.size(), this->points.size() - 1);
    for (size_t i = 0U; i != max_size; ++i) {
        this->points[i].z = pressure[i];
    }
}

/**
 * checks if the stroke is intersected by the eraser rectangle
 */
auto Stroke::intersects(double x, double y, double halfEraserSize) const -> bool {
    if (this->points.empty()) {
        return false;
    }

    double x1 = x - halfEraserSize;
    double x2 = x + halfEraserSize;
    double y1 = y - halfEraserSize;
    double y2 = y + halfEraserSize;

    double lastX = points[0].x;
    double lastY = points[0].y;
    for (auto&& point: points) {
        double px = point.x;
        double py = point.y;

        if (px >= x1 && py >= y1 && px <= x2 && py <= y2) {
            return true;
        }

        double len = hypot(px - lastX, py - lastY);
        if (len >= halfEraserSize) {
            /**
             * The distance of the center of the eraser box to the line passing through (lastx, lasty) and (px, py)
             */
            double p = std::abs((x - lastX) * (lastY - py) + (y - lastY) * (px - lastX)) / len;

            // If the distance p of the center of the eraser box to the (full) line is in the range,
            // we check whether the eraser box is not too far from the line segment through the two points.

            if (p <= halfEraserSize) {
                double centerX = (lastX + px) / 2;
                double centerY = (lastY + py) / 2;
                double distance = hypot(x - centerX, y - centerY);

                // For the above check we imagine a circle whose center is the mid point of the two points of the stroke
                // and whose radius is half the length of the line segment plus half the diameter of the eraser box
                // plus some small padding
                // If the center of the eraser box lies within that circle then we consider it to be close enough

                distance -= halfEraserSize * std::sqrt(2);

                constexpr double PADDING = 0.1;

                if (distance <= len / 2 + PADDING) {
                    return true;
                }
            }
        }

        lastX = px;
        lastY = py;
    }

    return false;
}

double Stroke::distanceTo(double x, double y) const {
    double distance = std::numeric_limits<double>::max();
    size_t first = 0;
    size_t last = this->points.empty() ? 0 : this->points.size() - 1;
    while (first < last && this->points[first].equalsPos(this->points[first + 1])) {
        ++first;
    }
    while (last > first && this->points[last].equalsPos(this->points[last - 1])) {
        --last;
    }
    for (auto&& [p1, p2]: PairView(this->points)) {
        xoj::util::Point<double> v(p2.x - p1.x, p2.y - p1.y);
        const double length = std::hypot(v.x, v.y);
        if (length == 0.) {
            if (hasPressure() || this->capStyle == StrokeCapStyle::ROUND) {
                const double width = p1.z == Point::NO_PRESSURE ? this->width : p1.z;
                distance = std::min(distance, std::max(std::hypot(x - p1.x, y - p1.y) - width / 2., 0.));
            }
            continue;
        }
        const double along = ((x - p1.x) * v.x + (y - p1.y) * v.y) / length;
        if (!hasPressure() && this->capStyle != StrokeCapStyle::ROUND) {
            const double halfWidth = this->width / 2.;
            const bool atStart = &p1 == &this->points[first];
            const bool atEnd = &p2 == &this->points[last];
            const bool square = this->capStyle == StrokeCapStyle::SQUARE;
            const double start = atStart && square ? -halfWidth : 0.;
            const double end = length + (atEnd && square ? halfWidth : 0.);
            const double across = std::abs((x - p1.x) * v.y - (y - p1.y) * v.x) / length;
            double d = std::hypot(std::max({start - along, along - end, 0.}), std::max(across - halfWidth, 0.));

            // Internal vertices have round joins; only the path ends use caps.
            if (!atStart) {
                d = std::min(d, std::max(std::hypot(x - p1.x, y - p1.y) - halfWidth, 0.));
            }
            if (!atEnd) {
                d = std::min(d, std::max(std::hypot(x - p2.x, y - p2.y) - halfWidth, 0.));
            }
            distance = std::min(distance, d);
            continue;
        }
        double ratio = std::clamp(along / length, 0., 1.);
        /// Projection of (x,y) onto the segment [p1,p2]
        xoj::util::Point<double> projection(p1.x + ratio * v.x, p1.y + ratio * v.y);
        double width = p1.z == Point::NO_PRESSURE ? this->width : p1.z;
        distance = std::clamp(std::hypot(x - projection.x, y - projection.y) - .5 * width, 0., distance);
    }
    return distance;
}

auto Stroke::getSelectionBounds() const -> Rectangle<double> {
    if (hasPressure() || this->capStyle == StrokeCapStyle::ROUND || this->points.size() < 2) {
        return getBoundingBox();
    }

    // Redraw bounds deliberately overestimate flat caps. Use Cairo's painted
    // extents for selection without changing the incremental redraw bounds.
    xoj::util::CairoSurfaceSPtr surface(cairo_recording_surface_create(CAIRO_CONTENT_ALPHA, nullptr), xoj::util::adopt);
    xoj::util::CairoSPtr cr(cairo_create(surface.get()), xoj::util::adopt);
    cairo_set_line_width(cr.get(), this->width);
    cairo_set_line_join(cr.get(), CAIRO_LINE_JOIN_ROUND);
    cairo_set_line_cap(cr.get(), this->capStyle == StrokeCapStyle::BUTT ? CAIRO_LINE_CAP_BUTT : CAIRO_LINE_CAP_SQUARE);
    cairo_move_to(cr.get(), this->points.front().x, this->points.front().y);
    for (size_t i = 1; i < this->points.size(); ++i) {
        cairo_line_to(cr.get(), this->points[i].x, this->points[i].y);
    }
    double x1, y1, x2, y2;
    cairo_stroke_extents(cr.get(), &x1, &y1, &x2, &y2);
    return Rectangle<double>(x1, y1, x2 - x1, y2 - y1);
}

/**
 * @brief Get the interval of length parameters where the line (pq) is in the rectangle.
 * @param p First point
 * @param q Second point
 * @param rectangle The rectangle
 * @return Optional interval res.
 * The line enters the rectangle at the point  res.min * p + (1 - res.min) * q
 * The line leaves the rectangle at the point  res.max * p + (1 - res.max) * q
 */
static std::optional<Interval<double>> intersectLineWithRectangle(const Point& p, const Point& q,
                                                                  const Rectangle<double>& rectangle) {
    auto intersectLineWithStrip = [](double a1, double a2, double stripAMin, double stripWidth) {
        // a1, a2 are coordinates along an axis orthogonal to the strip
        double norm = 1.0 / (a2 - a1);
        double t1 = (stripAMin - a1) * norm;
        double t2 = t1 + stripWidth * norm;
        return Interval<double>::getInterval(t1, t2);
    };

    if (p.x == q.x) {
        if (p.y == q.y) {
            // Single dot
            return std::nullopt;
        }
        // Vertical segment
        if (rectangle.x < p.x && p.x < rectangle.x + rectangle.width) {
            return intersectLineWithStrip(p.y, q.y, rectangle.y, rectangle.height);
        }
        return std::nullopt;
    }

    if (p.y == q.y) {
        // Horizontal segment
        if (rectangle.y < p.y && p.y < rectangle.y + rectangle.height) {
            return intersectLineWithStrip(p.x, q.x, rectangle.x, rectangle.width);
        }
        return std::nullopt;
    }

    // Generic case
    Interval<double> verticalIntersections = intersectLineWithStrip(p.y, q.y, rectangle.y, rectangle.height);
    Interval<double> horizontalIntersections = intersectLineWithStrip(p.x, q.x, rectangle.x, rectangle.width);

    return verticalIntersections.intersect(horizontalIntersections);
}

/**
 * Same as intersectLineWithRectangle but only returns parameters between 0 and 1
 * (corresponding to points between p and q)
 */
static TinyVector<double, 2> intersectLineSegmentWithRectangle(const Point& p, const Point& q,
                                                               const Rectangle<double>& rectangle) {
    std::optional<Interval<double>> intersections = intersectLineWithRectangle(p, q, rectangle);

    if (intersections) {
        TinyVector<double, 2> result;
        if (intersections->min > 0.0 && intersections->min <= 1.0) {
            result.emplace_back(intersections->min);
        }
        if (intersections->max > 0.0 && intersections->max <= 1.0) {
            result.emplace_back(intersections->max);
        }
        return result;
    }

    return {};
}

auto Stroke::intersectWithPaddedBox(const PaddedBox& box) const -> IntersectionParametersContainer {
    auto pointCount = this->points.size();
    if (pointCount < 2) {
        if (pointCount == 1 && this->points.back().isInside(box.getInnerRectangle())) {
            IntersectionParametersContainer result;
            result.emplace_back(0U, 0.0);
            result.emplace_back(0U, 0.0);
            return result;
        }
        return IntersectionParametersContainer();
    }
    return this->intersectWithPaddedBox(box, 0, pointCount - 2);
}

auto Stroke::intersectWithPaddedBox(const PaddedBox& box, size_t firstIndex, size_t lastIndex) const
        -> IntersectionParametersContainer {
    xoj_assert(firstIndex <= lastIndex && lastIndex < this->points.size() - 1);

    const auto innerBox = box.getInnerRectangle();
    const auto outerBox = box.getOuterRectangle();

    struct Flags {
        bool isInsideOuter;
        bool wentInsideInner;
        bool lastSegmentEndedOnBoundary;
    };

    auto initializeFlagsFromHalfTangentAtFirstKnot =
            [&outerBox, &innerBox](const Point& firstKnot, const Point& halfTangentControlPoint) -> Flags {
        if (firstKnot.isInside(innerBox)) {
            return {true, true, false};
        } else if (firstKnot.isInside(outerBox)) {
            std::optional<Interval<double>> innerLineIntersections =
                    intersectLineWithRectangle(firstKnot, halfTangentControlPoint, innerBox);
            // If the half tangent goes towards to inner box, say we've been inside the inner box
            return {true, innerLineIntersections && innerLineIntersections.value().max <= 0.0, false};
        }
        return {false, false, false};
    };

    size_t index = firstIndex;

    const PairView segments(this->points);
    auto segmentIt = std::next(segments.begin(), (std::ptrdiff_t)index);

    Flags flags = initializeFlagsFromHalfTangentAtFirstKnot(segmentIt.first(), segmentIt.second());

    DEBUG_ERASER(auto debugstream = serdes_stream<std::stringstream>();
                 debugstream << "Stroke::intersectWithPaddedBox debug:\n"; debugstream << std::boolalpha;
                 debugstream << "| * flags.isInsideOuter              = " << flags.isInsideOuter << std::endl;
                 debugstream << "| * flags.wentInsideInner            = " << flags.wentInsideInner << std::endl;
                 debugstream << "| * flags.lastSegmentEndedOnBoundary = " << flags.lastSegmentEndedOnBoundary
                             << std::endl;
                 debugstream << std::fixed;)

    IntersectionParametersContainer result;
    if (flags.isInsideOuter) {
        // We start inside the padded box. Add a fake intersection parameter
        result.emplace_back(firstIndex, 0.0);
    }

    auto processSegment = [&flags, &outerBox, &innerBox, &result DEBUG_ERASER(COMMA & debugstream)](
                                  const Point& firstKnot, const Point& secondKnot, size_t index) {
        DEBUG_ERASER(debugstream << "| * Segment " << std::setw(3) << index << std::setprecision(5);
                     debugstream << ": (" << std::setw(9) << firstKnot.x;
                     debugstream << " ; " << std::setw(9) << firstKnot.y;
                     debugstream << ") -- (" << std::setw(9) << secondKnot.x;
                     debugstream << " ; " << std::setw(9) << secondKnot.y;
                     debugstream << ")\n"
                                 << std::setprecision(17);  // High precision to detect numerical inaccuracy
        )

        auto outerIntersections = intersectLineSegmentWithRectangle(firstKnot, secondKnot, outerBox);
        if (!outerIntersections.empty() || firstKnot.isInside(outerBox) || secondKnot.isInside(outerBox)) {
            // Some part of the segment lies inside the padded box
            auto innerIntersections = intersectLineSegmentWithRectangle(firstKnot, secondKnot, innerBox);
            auto itInner = innerIntersections.begin();
            auto itInnerEnd = innerIntersections.end();

            auto skipInnerIntersectionsBelowValue = [&itInner, itInnerEnd](double upToValue) -> bool {
                bool skipSome = false;
                while (itInner != itInnerEnd && *itInner < upToValue) {
                    skipSome = true;
                    ++itInner;
                }
                return skipSome;
            };

            if (flags.lastSegmentEndedOnBoundary) {
                flags.lastSegmentEndedOnBoundary = false;
                Point p = secondKnot;
                if (!outerIntersections.empty()) {
                    double t = 0.5 * outerIntersections.front();
                    p = firstKnot.relativeLineTo(secondKnot, t);
                }
                if (p.isInside(outerBox) != (result.size() % 2 != 0)) {
                    // The stroke bounced back on the box border and never got in or out
                    // Remove the last intersection point
                    xoj_assert(!result.empty());
                    result.pop_back();
                }
            }

            for (auto outerIntersection: outerIntersections) {
                flags.wentInsideInner |= skipInnerIntersectionsBelowValue(outerIntersection);

                DEBUG_ERASER(debugstream << "|  |  ** "
                                         << "wentInsideInner = " << flags.wentInsideInner << std::endl;)

                if (!flags.isInsideOuter || flags.wentInsideInner) {
                    result.emplace_back(index, outerIntersection);
                    if (outerIntersection == 1.0) {
                        flags.lastSegmentEndedOnBoundary = true;
                    }

                    DEBUG_ERASER(
                            if (!flags.isInsideOuter) {
                                debugstream << "|  |  ** going-in  (" << std::setw(3) << index << "," << std::setw(20)
                                            << outerIntersection << ")" << std::endl;
                            } if (flags.wentInsideInner) {
                                debugstream << "|  |  ** going-out (" << std::setw(3) << index << "," << std::setw(20)
                                            << outerIntersection << ")" << std::endl;
                            })
                } else {
                    xoj_assert(!result.empty());
                    DEBUG_ERASER(debugstream << "|  |  ** popping   (" << std::setw(3) << result.back().index << ","
                                             << std::setw(20) << result.back().t << ")" << std::endl;)
                    result.pop_back();
                }
                flags.wentInsideInner = false;
                flags.isInsideOuter = !flags.isInsideOuter;
            }
            if (itInner != itInnerEnd) {
                flags.wentInsideInner = true;
            }
        }
        DEBUG_ERASER(debugstream << "|  |__** result.size() = " << std::setw(3) << result.size() << std::endl;)
    };

    auto endSegmentIt = std::next(segments.begin(), (std::ptrdiff_t)(lastIndex + 1));
    for (; segmentIt != endSegmentIt; segmentIt++, index++) {
        processSegment(segmentIt.first(), segmentIt.second(), index);
    }

    auto isHalfTangentAtLastKnotGoingTowardInnerBox =
            [&innerBox, &outerBox](const Point& lastKnot, const Point& halfTangentControlPoint) -> bool {
        xoj_assert(lastKnot.isInside(outerBox));
        std::optional<Interval<double>> innerLineIntersections =
                intersectLineWithRectangle(lastKnot, halfTangentControlPoint, innerBox);
        return innerLineIntersections && innerLineIntersections.value().max < 0.0;
    };

    /**
     * Due to numerical imprecision, we could get inconsistent results
     * (typically when a stroke's point lies on outerBox' boundary).
     * We try and detect those cases, and simply drop them
     */
    bool inconsistentResults = false;
    if (result.size() % 2) {
        // Not necessarily inconsistent: could be the stroke ends in outerBox
        --segmentIt;
        const Point& lastPoint = segmentIt.second();

        DEBUG_ERASER(debugstream << "|  |  Odd number of intersection points" << std::endl;)

        if (lastPoint.isInside(outerBox)) {
            if (flags.wentInsideInner || isHalfTangentAtLastKnotGoingTowardInnerBox(lastPoint, segmentIt.first())) {
                result.emplace_back(index - 1, 1.0);
                DEBUG_ERASER(debugstream << "|  |  ** pushing   (" << std::setw(3) << result.back().index << ","
                                         << std::setw(20) << result.back().t << ")" << std::endl;)
            } else {
                DEBUG_ERASER(debugstream << "|  |  ** popping   (" << std::setw(3) << result.back().index << ","
                                         << std::setw(20) << result.back().t << ")" << std::endl;)
                result.pop_back();
            }
        } else {
            inconsistentResults = true;
        }
    }

    // Returns true if the result is inconsistent
    auto checkSanity = [&outerBox,
                        this DEBUG_ERASER(COMMA & debugstream)](const IntersectionParametersContainer& res) -> bool {
        for (auto it1 = res.begin(), it2 = std::next(it1), end = res.end(); it1 != end; it1 += 2, it2 += 2) {
            const auto& paramStart = *it1;
            const auto& paramLast = *it2;
            DEBUG_ERASER(debugstream << "| SanityCheck on parameters (" << paramStart.index << " ; " << paramStart.t
                                     << ") -- (" << paramLast.index << " ; " << paramLast.t << ")" << std::endl;)
            Point testPoint;
            // Get a point on the stroke within the interval of parameters
            if (paramStart.index == paramLast.index) {
                testPoint = this->getPoint(PathParameter(paramStart.index, 0.5 * (paramStart.t + paramLast.t)));
                DEBUG_ERASER(debugstream << "| -------- getting point (" << paramStart.index << " ; "
                                         << 0.5 * (paramStart.t + paramLast.t) << ")" << std::endl;)
            } else {
                testPoint = this->getPoint((paramStart.index + paramLast.index + 1) / 2);
                DEBUG_ERASER(debugstream << "| -------- getting point (" << (paramStart.index + paramLast.index + 1) / 2
                                         << " ; 0.0)" << std::endl;)
            }
            if (!testPoint.isInside(outerBox)) {
                DEBUG_ERASER(debugstream << "| --------- It is not in !!" << std::endl;)
                return true;
            }
            DEBUG_ERASER(debugstream << "| --------- It is in." << std::endl;)
        }
        return false;
    };

    inconsistentResults = inconsistentResults || checkSanity(result);

    if (inconsistentResults) {
        DEBUG_ERASER(debugstream << "| Inconsistent results!\n"; debugstream << "| * innerBox = (";
                     debugstream << std::setprecision(5); debugstream << std::setw(9) << innerBox.x << " ; ";
                     debugstream << std::setw(9) << innerBox.x + innerBox.width << ") -- (";
                     debugstream << std::setw(9) << innerBox.y << " ; ";
                     debugstream << std::setw(9) << innerBox.y + innerBox.height << ")\n";
                     debugstream << "| * outerBox = ("; debugstream << std::setw(9) << outerBox.x << " ; ";
                     debugstream << std::setw(9) << outerBox.x + outerBox.width << ") -- (";
                     debugstream << std::setw(9) << outerBox.y << " ; ";
                     debugstream << std::setw(9) << outerBox.y + outerBox.height << ")\n";
                     std::cout << debugstream.str();)
        return {};
    }

    return result;
}

/**
 * Updates the size
 * The size is needed to only redraw the requested part instead of redrawing
 * the whole page (performance reason).
 * Also used for Selected Bounding box.
 */
void Stroke::calcSize() const {
    if (this->points.empty()) {
        Element::boundingBox = Rectangle<double>{};
        Element::snappedBounds = Rectangle<double>{};
    }

    double minSnapX = std::numeric_limits<double>::max();
    double maxSnapX = std::numeric_limits<double>::min();
    double minSnapY = std::numeric_limits<double>::max();
    double maxSnapY = std::numeric_limits<double>::min();

    auto halfThick = 0.0;

    // #pragma omp parralel
    for (auto&& p: points) {
        halfThick = std::max(halfThick, p.z);
        minSnapX = std::min(minSnapX, p.x);
        minSnapY = std::min(minSnapY, p.y);
        maxSnapX = std::max(maxSnapX, p.x);
        maxSnapY = std::max(maxSnapY, p.y);
    }

    halfThick = points[0].z != Point::NO_PRESSURE ? halfThick / 2.0 : this->width / 2.0;

    auto minX = minSnapX - halfThick;
    auto minY = minSnapY - halfThick;
    auto maxX = maxSnapX + halfThick;
    auto maxY = maxSnapY + halfThick;

    Element::boundingBox = Rectangle<double>(minX, minY, maxX - minX, maxY - minY);
    Element::snappedBounds = Rectangle<double>(minSnapX, minSnapY, maxSnapX - minSnapX, maxSnapY - minSnapY);
}

auto Stroke::getErasable() const -> ErasableStroke* { return this->erasable; }

void Stroke::setErasable(ErasableStroke* erasable) { this->erasable = erasable; }

auto Stroke::getStrokeCapStyle() const -> StrokeCapStyle { return this->capStyle; }

void Stroke::setStrokeCapStyle(const StrokeCapStyle capStyle) { this->capStyle = capStyle; }

void Stroke::debugPrint() const {
    const std::string msg = FS(FORMAT_STR("Stroke {1} / hasPressure() = {2}") % (int64_t)this % this->hasPressure());
    g_message("%s", msg.c_str());

    for (auto&& p: points) {
        g_message("%lf / %lf / %lf", p.x, p.y, p.z);
    }

    g_message("\n");
}
