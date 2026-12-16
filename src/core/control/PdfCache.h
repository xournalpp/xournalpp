/*
 * Xournal++
 *
 * Caches PDF backgrounds for faster repaint
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <cstddef>  // for size_t
#include <list>     // for list
#include <memory>   // for shared_ptr
#include <mutex>    // for mutex
#include <optional>
#include <unordered_map>
#include <unordered_set>

#include <cairo.h>  // for cairo_t, cairo_surface_t

#include "pdf/base/XojPdfDocument.h"  // for XojPdfDocument
#include "pdf/base/XojPdfPage.h"      // for XojPdfPageSPtr

namespace xoj::view {
class Mask;
};

class PdfCacheEntry;
class Settings;

class PdfCache {
public:
    PdfCache(const XojPdfDocument& doc, Settings* settings);
    virtual ~PdfCache();

private:
    PdfCache(const PdfCache& cache);
    void operator=(const PdfCache& cache);

public:
    /**
     * @brief Render the page with number pdfPageNo of the pdf document to the cairo context
     * @param cr the cairo context
     * @param pdfPageNo The page number (in the pdf document)
     * @param zoom Pixels per page unit, including the target device scale
     * @param pageWidth/pageHeight Xournal++ page dimensions
     */
    void render(cairo_t* cr, size_t pdfPageNo, double zoom, double pageWidth, double pageHeight);

public:
    /**
     * @brief Set the maximum tolerable zoom difference, as a percentage.
     *
     * @param threshold is the minimum percent-difference between the zoom value at
     *  which the cached version of the page was rendered and the current zoom,
     *  for which the page will be re-cached while zooming.
     */
    void setRefreshThreshold(double percentDifference);

    void setMaxSize(size_t newSize);
    void setMaxBytes(size_t newMaxBytes);
    void setMinimumRenderZoom(double minimumZoom);

    void updateSettings(Settings* settings);

    /**
     * @brief Remove cached renderings for PDF pages that are not retained.
     */
    void evictAllExcept(const std::unordered_set<size_t>& retainedPdfPages);

    size_t getCurrentBytes() const;
    size_t getEntryCount() const;
    std::optional<double> getCachedZoom(size_t pdfPageNo) const;

    /**
     * @brief Renders an error background, for when the pdf page cannot be rendered
     */
    static void renderMissingPdfPage(cairo_t* cr, double pageWidth, double pageHeight);

private:
    void setRefreshThresholdLocked(double percentDifference);
    void setMaxSizeLocked(size_t newSize);
    void setMaxBytesLocked(size_t newMaxBytes);
    void eraseEntryLocked(std::list<std::shared_ptr<const PdfCacheEntry>>::iterator it);

    /**
     * @brief Look up a cache entry for the page with number pdfPageNo and promote it to MRU.
     */
    std::shared_ptr<const PdfCacheEntry> lookupLocked(size_t pdfPageNo);
    /**
     * @brief Push a cache entry
     */
    std::shared_ptr<const PdfCacheEntry> cacheLocked(size_t pdfPageNo, XojPdfPageSPtr popplerPage,
                                                     xoj::view::Mask&& buffer);

private:
    XojPdfDocument pdfDocument;

    mutable std::mutex cacheMutex;

    std::list<std::shared_ptr<const PdfCacheEntry>> data;
    std::unordered_map<size_t, std::list<std::shared_ptr<const PdfCacheEntry>>::iterator> pageIndex;
    size_t maxSize = 0;
    size_t currentBytes = 0;
    size_t maxBytes = 128U * 1024U * 1024U;

    double zoomRefreshThreshold = 0.0;
    double minimumRenderZoom = 1.0;
};
