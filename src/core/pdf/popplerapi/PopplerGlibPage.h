/*
 * Xournal++
 *
 * PDF Page GLib Implementation
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <memory>
#include <mutex>
#include <string>  // for string
#include <vector>  // for vector

#include <cairo.h>    // for cairo_t, cairo_region_t
#include <poppler.h>  // for PopplerPage

#include "model/LinkDestination.h"
#include "pdf/base/XojPdfPage.h"  // for XojPdfRectangle (ptr only), XojPdfP...


class PopplerGlibPage: public XojPdfPage {
public:
    PopplerGlibPage(PopplerPage* page, PopplerDocument* doc, std::shared_ptr<std::mutex> mutex,
                    bool lockAlreadyHeld = false);
    PopplerGlibPage(const PopplerGlibPage& other);
    ~PopplerGlibPage() override;
    PopplerGlibPage& operator=(const PopplerGlibPage& other);

public:
    double getWidth() const override;
    double getHeight() const override;

    void render(cairo_t* cr) const override;
    void renderForPrinting(cairo_t* cr) const override;

    std::vector<XojPdfRectangle> findText(const std::string& text) override;

    bool hasTextAt(double x, double y) override;

    std::string selectText(const XojPdfRectangle& rect, XojPdfPageSelectionStyle style) override;

    cairo_region_t* selectTextRegion(const XojPdfRectangle& rect, XojPdfPageSelectionStyle style) override;

    TextSelection selectTextLines(const XojPdfRectangle& rect, XojPdfPageSelectionStyle style) override;

    auto getLinks() -> std::vector<Link> override;

    int getPageId() const override;

    std::string getPageLabel() const override;

private:
    double getWidthUnlocked() const;
    double getHeightUnlocked() const;
    cairo_region_t* selectTextRegionUnlocked(const XojPdfRectangle& rect, XojPdfPageSelectionStyle style);

    struct TextLayout {
        std::once_flag initialized;
        std::vector<PopplerRectangle> rectangles;
    };
    struct CachedLink {
        XojPdfRectangle bounds;
        std::shared_ptr<const LinkDestination> destination;
        std::string title;
    };
    struct LinksCache {
        std::once_flag initialized;
        std::vector<CachedLink> links;
    };
    std::shared_ptr<TextLayout> textLayout = std::make_shared<TextLayout>();
    std::shared_ptr<LinksCache> linksCache = std::make_shared<LinksCache>();
    PopplerPage* page;
    PopplerDocument* document;
    std::shared_ptr<std::mutex>
            mutex;  ///< Poppler doesn't support parallel operations. Lock this mutex for Poppler calls
};
