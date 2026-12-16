/*
 * Xournal++
 *
 * Range
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <algorithm>
#include <limits>

#include "util/Point.h"

namespace xoj::util {
template <typename Float>
class Rectangle;
};

class Range final {
public:
    constexpr Range() = default;  // Empty range
    constexpr Range(double x, double y): minX(x), minY(y), maxX(x), maxY(y) {}
    constexpr Range(double minX, double minY, double maxX, double maxY):
            minX(minX), minY(minY), maxX(maxX), maxY(maxY) {}
    explicit Range(const xoj::util::Rectangle<double>& r);

    constexpr void addPoint(double x, double y) {
        this->minX = std::min(this->minX, x);
        this->maxX = std::max(this->maxX, x);

        this->minY = std::min(this->minY, y);
        this->maxY = std::max(this->maxY, y);
    }
    constexpr void addPoint(const xoj::util::Point<double>& p) { addPoint(p.x, p.y); }

    [[nodiscard]] constexpr Range unite(const Range& o) const {
        return Range(std::min(minX, o.minX), std::min(minY, o.minY), std::max(maxX, o.maxX), std::max(maxY, o.maxY));
    }
    [[nodiscard]] constexpr Range intersect(const Range& o) const {
        Range rg(std::max(minX, o.minX), std::max(minY, o.minY), std::min(maxX, o.maxX), std::min(maxY, o.maxY));
        return rg.isValid() ? rg : Range();
    }

    [[nodiscard]] constexpr double getX() const { return this->minX; }
    [[nodiscard]] constexpr double getY() const { return this->minY; }
    [[nodiscard]] constexpr double getWidth() const { return isValid() ? (this->maxX - this->minX) : 0.0; }
    [[nodiscard]] constexpr double getHeight() const { return isValid() ? (this->maxY - this->minY) : 0.0; }

    constexpr void addPadding(double padding) {
        if (empty()) {
            return;
        }
        this->minX -= padding;
        this->maxX += padding;
        this->minY -= padding;
        this->maxY += padding;
    }
    constexpr void translate(double dx, double dy) {
        if (empty()) {
            return;
        }
        this->minX += dx;
        this->maxX += dx;
        this->minY += dy;
        this->maxY += dy;
    }

    [[nodiscard]] constexpr bool empty() const {
        return this->minX == std::numeric_limits<double>::max() &&
               this->minY == std::numeric_limits<double>::max() &&
               this->maxX == std::numeric_limits<double>::lowest() &&
               this->maxY == std::numeric_limits<double>::lowest();
    }
    [[nodiscard]] constexpr bool isValid() const {
        return minX <= maxX && minY <= maxY;
    }  ///< A valid range is in particular not empty
    [[nodiscard]] constexpr bool contains(double x, double y) const {
        return x >= minX && x <= maxX && y >= minY && y <= maxY;
    }
    [[nodiscard]] bool contains(const xoj::util::Rectangle<double>& r) const;

    double minX = std::numeric_limits<double>::max();
    double minY = std::numeric_limits<double>::max();
    double maxX = std::numeric_limits<double>::lowest();
    double maxY = std::numeric_limits<double>::lowest();
};
