#include "CreatePreviewImage.h"

#include "model/PageType.h"  // for PageType
#include "util/Color.h"      // for Color
#include "util/GtkUtil.h"    // for cairoSurfaceToGdkTexture
#include "util/raii/CairoWrappers.h"
#include "view/background/BackgroundView.h"  // for BackgroundView

namespace xoj::helper {
auto createPreviewImage(const PageType& pt) -> GtkWidget* {
    const double zoom = 0.5;

    xoj::util::CairoSurfaceSPtr surface(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, PREVIEW_WIDTH, PREVIEW_HEIGHT),
                                        xoj::util::adopt);
    xoj::util::CairoSPtr crSPtr(cairo_create(surface.get()), xoj::util::adopt);
    auto cr = crSPtr.get();

    cairo_scale(cr, zoom, zoom);

    xoj::view::BackgroundView::drawRuled(cr, PREVIEW_WIDTH / zoom, PREVIEW_HEIGHT / zoom, Colors::white, pt,
                                         1. / zoom);

    cairo_identity_matrix(cr);

    cairo_set_line_width(cr, 2);
    cairo_set_source_rgb(cr, 0.8, 0.8, 0.8);
    cairo_move_to(cr, 0, 0);
    cairo_line_to(cr, PREVIEW_WIDTH, 0);
    cairo_line_to(cr, PREVIEW_WIDTH, PREVIEW_HEIGHT);
    cairo_line_to(cr, 0, PREVIEW_HEIGHT);
    cairo_line_to(cr, 0, 0);
    cairo_stroke(cr);

    auto texture = xoj::util::gtk::cairoSurfaceToGdkTexture(surface.get());
    return gtk_image_new_from_paintable(texture ? GDK_PAINTABLE(texture.get()) : nullptr);
}
};  // namespace xoj::helper
