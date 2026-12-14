#include "BackgroundOrientationHelper.h"

void xoj::view::cairoRotatePage(cairo_t* cr, ConstPageRef page) {
    const double width = page->getWidth();
    const double height = page->getHeight();
    const BackgroundOrientation bgOrient = page->getBackgroundOrientation();
    cairoRotatePage(cr, bgOrient, width, height);
}

void xoj::view::cairoRotatePage(cairo_t* cr, BackgroundOrientation bgOrient, double pageWidth, double pageHeight) {
    if (bgOrient != BackgroundOrientation::UP) {
        cairo_save(cr);
        cairo_translate(cr, pageWidth / 2, pageHeight / 2);
        cairo_rotate(cr, static_cast<int>(bgOrient) * M_PI_2);
        if (bgOrient == BackgroundOrientation::DOWN) {
            cairo_translate(cr, -pageWidth / 2, -pageHeight / 2);
        } else {
            cairo_translate(cr, -pageHeight / 2, -pageWidth / 2);
        }
    }
}
