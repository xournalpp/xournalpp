#include "BackgroundView.h"

#include <utility>  // for forward

#include <glib.h>  // for g_warning

#include "model/PageType.h"                          // for PageType, PageTy...
#include "model/XojPage.h"                           // for XojPage
#include "view/background/OneColorBackgroundView.h"  // for OneColorBackgrou...

#include "DottedBackgroundView.h"                   // for DottedBackground...
#include "GraphBackgroundView.h"                    // for GraphBackgroundView
#include "ImageBackgroundView.h"                    // for ImageBackgroundView
#include "IsoDottedBackgroundView.h"                // for IsoDottedBackgro...
#include "IsoGraphBackgroundView.h"                 // for IsoGraphBackgrou...
#include "LinedBackgroundView.h"                    // for LinedBackgroundView
#include "PdfBackgroundView.h"                      // for PdfBackgroundView
#include "PlainBackgroundView.h"                    // for PlainBackgroundView
#include "RuledBackgroundView.h"                    // for RuledBackgroundView
#include "StavesBackgroundView.h"                   // for StavesBackground...
#include "TransparentCheckerboardBackgroundView.h"  // for TransparentCheck...

using namespace xoj::view;

namespace {
template <typename ViewT, typename... Args>
void drawRuledBackground(cairo_t* cr, double lineWidthFactor, Args&&... args) {
    ViewT view(std::forward<Args>(args)...);
    if (lineWidthFactor != 1.0) {
        // In page template previews, the line width is multiplied to make the lines actually visible.
        view.multiplyLineWidth(lineWidthFactor);
    }
    view.draw(cr);
}
}  // namespace

bool BackgroundView::isSupportedRuledFormat(const PageType& pt) {
    switch (pt.format) {
        case PageTypeFormat::Plain:
        case PageTypeFormat::Ruled:
        case PageTypeFormat::Lined:
        case PageTypeFormat::Graph:
        case PageTypeFormat::Staves:
        case PageTypeFormat::Dotted:
        case PageTypeFormat::IsoGraph:
        case PageTypeFormat::IsoDotted:
            return true;
        default:
            return false;
    }
}

bool BackgroundView::drawRuled(cairo_t* cr, double width, double height, Color backgroundColor, const PageType& pt,
                               double lineWidthFactor) {
    switch (pt.format) {
        case PageTypeFormat::Plain:
            PlainBackgroundView(width, height, backgroundColor).draw(cr);
            return true;
        case PageTypeFormat::Ruled:
            drawRuledBackground<RuledBackgroundView>(cr, lineWidthFactor, width, height, backgroundColor, pt.config);
            return true;
        case PageTypeFormat::Lined:
            drawRuledBackground<LinedBackgroundView>(cr, lineWidthFactor, width, height, backgroundColor, pt.config);
            return true;
        case PageTypeFormat::Graph:
            drawRuledBackground<GraphBackgroundView>(cr, lineWidthFactor, width, height, backgroundColor, pt.config);
            return true;
        case PageTypeFormat::Staves:
            drawRuledBackground<StavesBackgroundView>(cr, lineWidthFactor, width, height, backgroundColor, pt.config);
            return true;
        case PageTypeFormat::Dotted:
            drawRuledBackground<DottedBackgroundView>(cr, lineWidthFactor, width, height, backgroundColor, pt.config);
            return true;
        case PageTypeFormat::IsoGraph:
            drawRuledBackground<IsoGraphBackgroundView>(cr, lineWidthFactor, width, height, backgroundColor, pt.config);
            return true;
        case PageTypeFormat::IsoDotted:
            drawRuledBackground<IsoDottedBackgroundView>(cr, lineWidthFactor, width, height, backgroundColor,
                                                         pt.config);
            return true;
        default:
            g_warning("BackgroundView::drawRuled unknown type: %d", static_cast<int>(pt.format));
            return false;
    }
}

void BackgroundView::drawForPage(cairo_t* cr, ConstPageRef page, BackgroundFlags bgFlags, PdfCache* pdfCache) {
    const double width = page->getWidth();
    const double height = page->getHeight();
    if (!bgFlags.forceVisible && !page->isLayerVisible(0)) {
        TransparentCheckerboardBackgroundView(width, height).draw(cr);
        return;
    }

    const auto pt = page->getBackgroundType();
    if (pt.isSpecial()) {
        switch (pt.format) {
            case PageTypeFormat::Image:
                if (bgFlags.showImage) {
                    ImageBackgroundView(width, height, page->getBackgroundImage()).draw(cr);
                    return;
                }
                break;
            case PageTypeFormat::Pdf:
                if (bgFlags.showPDF) {
                    PdfBackgroundView(width, height, page->getPdfPageNr(), pdfCache).draw(cr);
                    return;
                }
                break;
            default:
                g_warning("BackgroundView::drawForPage unknown type: %d\n", static_cast<int>(pt.format));
                return;
        }
    } else if (bgFlags.showRuling) {
        drawRuled(cr, width, height, page->getBackgroundColor(), pt);
        return;
    }

    if (bgFlags.forceBackgroundColor) {
        PlainBackgroundView(width, height, page->getBackgroundColor()).draw(cr);
    }
}
