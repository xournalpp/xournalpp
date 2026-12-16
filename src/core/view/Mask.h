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

#include <cstddef>

#include <cairo.h>
#include <gdk/gdk.h>

#include "util/Range.h"
#include "util/raii/CairoWrappers.h"

namespace xoj::view {

/**
 * @brief Mask class: a cairo surface and its context to draw on, with the later purpose of blitting or using as a
 * buffer.
 */
class Mask {
public:
    Mask() = default;
    /**
     * @brief Create a mask tailored for the specified target
     * @param target A cairo surface similar to that on which the mask will be used
     * @param extent The extent of the mask, in local coordinates (i.e. in the coordinates of the cairo context(s) on
     * which the mask will be used).
     * @param zoom The local zoom ratio (zoom ratio of the cairo context(s) on which the mask will be used).
     * @param contentType The intended content of the mask
     */
    Mask(cairo_surface_t* target, const Range& extent, double zoom, cairo_content_t contentType = CAIRO_CONTENT_ALPHA);

    /**
     * @brief Create a mask tailored for the specified target
     * @param DPIScaling The DPI scaling of the targeted use monitor
     * @param extent The extent of the mask, in local coordinates (i.e. in the coordinates of the cairo context(s) on
     * which the mask will be used).
     * @param zoom The local zoom ratio (zoom ratio of the cairo context(s) on which the mask will be used).
     * @param contentType The intended content of the mask
     */
    Mask(int DPIScaling, const Range& extent, double zoom, cairo_content_t contentType = CAIRO_CONTENT_ALPHA);

    /**
     * @brief Create a mask tailored for @p target, using @p fallbackDpiScale when @p target is a recording surface.
     */
    static Mask createForTarget(cairo_surface_t* target, int fallbackDpiScale, const Range& extent, double zoom,
                                cairo_content_t contentType = CAIRO_CONTENT_ALPHA);

    /**
     * @brief Returns the effective DPI scale of @p target, falling back to @p fallbackDpiScale on recording surfaces.
     */
    static double targetDpiScale(cairo_surface_t* target, int fallbackDpiScale);

    cairo_t* get();
    bool isInitialized() const;
    /**
     * @brief Use the surface as a mask
     */
    void blitTo(cairo_t* targetCr) const;
    /**
     * @brief Paint the content of the surface to the target cairo context
     */
    void paintTo(cairo_t* targetCr, cairo_filter_t filter = CAIRO_FILTER_GOOD) const;
    /**
     * @brief Paint the content of the surface to the target cairo context
     */
    void paintToWithAlpha(cairo_t* targetCr, uint8_t alpha) const;
    /**
     * @brief Erase all the surface's content
     */
    void wipe();

    /**
     * @brief Erase part the surface's content
     * @param rg The part to erase, in Page coordinates
     */
    void wipeRange(const Range& rg);

    /**
     * @brief Delete the mask
     */
    void reset();

    inline double getZoom() const { return zoom; }
    inline double getDpiScale() const { return dpiScale; }
    inline const Range& getExtent() const { return extent; }
    [[nodiscard]] size_t getEstimatedMemoryBytes() const { return estimatedMemoryBytes; }

private:
    template <typename DPIInfoType>
    void constructorImpl(DPIInfoType dpiInfo, const Range& extent, double zoom, cairo_content_t contentType);

    xoj::util::CairoSPtr cr;
    Range extent;
    int xOffset = 0;
    int yOffset = 0;
    double zoom = 1.0;
    double dpiScale = 1.0;
    size_t estimatedMemoryBytes = 0;
};
};  // namespace xoj::view
