#include "BackgroundView.h"

#include <glib.h>  // for g_warning

#include "model/BackgroundOrientation.h"             // for BackgroundOrientation
#include "model/PageType.h"                          // for PageType, PageTy...
#include "model/XojPage.h"                           // for XojPage
#include "util/raii/CairoWrappers.h"                 // for CairoSaveGuard
#include "view/BackgroundOrientationHelper.h"        // for cairoRotatePage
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
class RotatedBackgroundView: public BackgroundView {
public:
    RotatedBackgroundView(double w, double h, BackgroundOrientation bgOrient, std::unique_ptr<BackgroundView> bgView):
            BackgroundView(w, h), bgOrient(bgOrient), bgView(std::move(bgView)) {}


    void draw(cairo_t* cr) const override {
        xoj::util::CairoSaveGuard saveGuard(cr);
        xoj::view::cairoRotatePage(cr, bgOrient, pageWidth, pageHeight);
        bgView->draw(cr);
    }

private:
    BackgroundOrientation bgOrient;
    std::unique_ptr<BackgroundView> bgView;
};
}  // namespace

auto BackgroundView::createRuled(double width, double height, Color backgroundColor, const PageType& pt,
                                 double lineWidthFactor) -> std::unique_ptr<BackgroundView> {
    std::unique_ptr<OneColorBackgroundView> res;
    switch (pt.format) {
        case PageTypeFormat::Plain:
            return std::make_unique<PlainBackgroundView>(width, height, backgroundColor);
        case PageTypeFormat::Ruled:
            res = std::make_unique<RuledBackgroundView>(width, height, backgroundColor, pt.config);
            break;
        case PageTypeFormat::Lined:
            res = std::make_unique<LinedBackgroundView>(width, height, backgroundColor, pt.config);
            break;
        case PageTypeFormat::Graph:
            res = std::make_unique<GraphBackgroundView>(width, height, backgroundColor, pt.config);
            break;
        case PageTypeFormat::Staves:
            res = std::make_unique<StavesBackgroundView>(width, height, backgroundColor, pt.config);
            break;
        case PageTypeFormat::Dotted:
            res = std::make_unique<DottedBackgroundView>(width, height, backgroundColor, pt.config);
            break;
        case PageTypeFormat::IsoGraph:
            res = std::make_unique<IsoGraphBackgroundView>(width, height, backgroundColor, pt.config);
            break;
        case PageTypeFormat::IsoDotted:
            res = std::make_unique<IsoDottedBackgroundView>(width, height, backgroundColor, pt.config);
            break;
        default:
            g_warning("BackgroundView::createForPage unknowntype: %d", static_cast<int>(pt.format));
            return nullptr;
    }
    // In page template previews, the line width is multiplied to make the lines actually visible.
    res->multiplyLineWidth(lineWidthFactor);
    return res;
}

auto BackgroundView::createUnrotatedForPage(ConstPageRef page, double width, double height, BackgroundFlags bgFlags,
                                            PdfCache* pdfCache) -> std::unique_ptr<BackgroundView> {
    if (!bgFlags.forceVisible && !page->isLayerVisible(0)) {
        return std::make_unique<TransparentCheckerboardBackgroundView>(width, height);
    }

    const auto pt = page->getBackgroundType();
    if (pt.isSpecial()) {
        switch (pt.format) {
            case PageTypeFormat::Image:
                if (bgFlags.showImage) {
                    return std::make_unique<ImageBackgroundView>(width, height, page->getBackgroundImage());
                }
                break;
            case PageTypeFormat::Pdf:
                if (bgFlags.showPDF) {
                    return std::make_unique<PdfBackgroundView>(width, height, page->getPdfPageNr(), pdfCache);
                }
                break;
            default:
                g_warning("BackgroundView::createForPage unknown type: %d\n", static_cast<int>(pt.format));
                return nullptr;
        }
    } else {
        if (bgFlags.showRuling) {
            return createRuled(width, height, page->getBackgroundColor(), pt);
        }
    }

    if (bgFlags.forceBackgroundColor) {
        return std::make_unique<PlainBackgroundView>(width, height, page->getBackgroundColor());
    } else {
        return std::make_unique<BackgroundView>(width, height);  // Dummy no-op view
    }
}

auto BackgroundView::createForPage(ConstPageRef page, BackgroundFlags bgFlags, PdfCache* pdfCache)
        -> std::unique_ptr<BackgroundView> {
    const BackgroundOrientation bgOrient = page->getBackgroundOrientation();
    const bool swapSides = (bgOrient == BackgroundOrientation::LEFT || bgOrient == BackgroundOrientation::RIGHT);
    const double width = (swapSides ? page->getHeight() : page->getWidth());
    const double height = (swapSides ? page->getWidth() : page->getHeight());

    auto view = createUnrotatedForPage(page, width, height, bgFlags, pdfCache);
    if (!view || bgOrient == BackgroundOrientation::UP) {
        return view;
    }
    return std::make_unique<RotatedBackgroundView>(page->getWidth(), page->getHeight(), bgOrient, std::move(view));
}
