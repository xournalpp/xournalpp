/*
 * Xournal++
 *
 * Turns scroll deltas into whole steps, so that smooth (touchpad) scrolling does not zoom once per event.
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <cmath>

class ScrollStepAccumulator final {
public:
    /**
     * Add a scroll delta (expressed in steps, e.g. 1.0 = one wheel notch) and return the number of whole steps that
     * are now due: negative for negative deltas, 0 if the accumulated delta is still below one step.
     * Reversing the scroll direction drops the remainder of the previous direction.
     */
    int add(double delta) {
        if (delta == 0.0 || std::isnan(delta)) {
            return 0;
        }
        if ((delta < 0.0) != (accumulated < 0.0) && accumulated != 0.0) {
            accumulated = 0.0;
        }
        accumulated += delta;
        // The epsilon keeps ten 0.1 deltas from summing to 0.99999...
        const double whole = std::trunc(accumulated + std::copysign(1e-9, accumulated));
        accumulated -= whole;
        return static_cast<int>(whole);
    }

    void reset() { accumulated = 0.0; }

private:
    double accumulated = 0.0;
};
