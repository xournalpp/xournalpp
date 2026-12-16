#include "util/Range.h"

#include "util/Rectangle.h"


Range::Range(const xoj::util::Rectangle<double>& r): minX(r.x), minY(r.y), maxX(r.x + r.width), maxY(r.y + r.height) {}

bool Range::contains(const xoj::util::Rectangle<double>& r) const {
    if (!isValid() || r.width < 0.0 || r.height < 0.0) {
        return false;
    }
    return this->minX <= r.x && this->maxX >= r.x + r.width && this->minY <= r.y && this->maxY >= r.y + r.height;
}
