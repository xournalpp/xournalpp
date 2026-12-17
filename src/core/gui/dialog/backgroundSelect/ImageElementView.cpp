#include "ImageElementView.h"

#include <gdk-pixbuf/gdk-pixbuf.h>  // for gdk_pixbuf_...
#include <gdk/gdk.h>                // for gdk_cairo_s...

#include "util/StringUtils.h"  // for char_cast
#include "util/i18n.h"         // for _, FS

#include "filesystem.h"

class BackgroundSelectDialogBase;

ImageElementView::ImageElementView(size_t id, BackgroundSelectDialogBase* dlg): BaseElementView(id, dlg) {}

ImageElementView::~ImageElementView() = default;

void ImageElementView::paintContents(cairo_t* cr) {
    GdkPixbuf* p = this->backgroundImage.getPixbuf();
    gdk_cairo_set_source_pixbuf(cr, p, 0, 0);
    cairo_paint(cr);
}

auto ImageElementView::getContentWidth() -> double { return gdk_pixbuf_get_width(backgroundImage.getPixbuf()); }

auto ImageElementView::getContentHeight() -> double { return gdk_pixbuf_get_height(backgroundImage.getPixbuf()); }

auto ImageElementView::getTitle() -> std::string {
    fs::path name = backgroundImage.getFilepath().filename();
    if (name.empty()) {
        return FS(_F("Image {1}") % (getId() + 1));
    }
    return std::string(char_cast(name.u8string()));
}

auto ImageElementView::getSubtitle() -> std::string {
    return FS(_F("{1} × {2} px") % gdk_pixbuf_get_width(backgroundImage.getPixbuf()) %
              gdk_pixbuf_get_height(backgroundImage.getPixbuf()));
}
