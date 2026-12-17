#include "SelectOpacityDialog.h"

#include <string>

#include <adwaita.h>
#include <cairo.h>        // for cairo_set_operator, cairo_rectangle, cairo_...
#include <glib-object.h>  // for G_CALLBACK, g_signal_connect
#include <glib.h>         // for gdouble

#include "gui/Builder.h"
#include "util/GtkUtil.h"
#include "util/Stacktrace.h"
#include "util/i18n.h"
#include "util/raii/CairoWrappers.h"
#include "util/raii/GObjectSPtr.h"
#include "util/safe_casts.h"  // for round_cast

class GladeSearchpath;

constexpr auto UI_FILE = "selectOpacity.ui";
constexpr auto UI_DIALOG_NAME = "selectOpacityDialog";

static int percentToByte(double percent) { return round_cast<int>(percent * 2.55); }
static double byteToPercent(int byte) { return byte / 2.55; }

static inline void buildLabel(Builder& builder, OpacityFeature opacityFeature) {
    // Window title: "Opacity", subtitle: the tool the setting belongs to; the group is named after what it affects.
    std::string toolOptionsDesc;
    std::string opacityFeatureDesc;

    switch (opacityFeature) {
        case OPACITY_FILL_HIGHLIGHTER:
            toolOptionsDesc = _("Highlighter Options");
            opacityFeatureDesc = _("Fill color");
            break;
        case OPACITY_FILL_PEN:
            toolOptionsDesc = _("Pen Options");
            opacityFeatureDesc = _("Fill color");
            break;
        case OPACITY_SELECT_PDF_TEXT_MARKER:
            toolOptionsDesc = _("PDF Text Options");
            opacityFeatureDesc = _("PDF Text Marker");
            break;
        default:
            g_warning("No opacityFeature description set for '%s'", opacityFeatureToString(opacityFeature).data());
            Stacktrace::printStacktrace();
            break;
    }
    adw_window_title_set_subtitle(ADW_WINDOW_TITLE(builder.get("windowTitle")), toolOptionsDesc.c_str());
    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(builder.get("groupOpacity")), opacityFeatureDesc.c_str());
}

xoj::popup::SelectOpacityDialog::SelectOpacityDialog(GladeSearchpath* gladeSearchPath, int alpha,
                                                     OpacityFeature feature,
                                                     std::function<void(int, OpacityFeature)> callback):
        opacityFeature(feature), callback(callback) {
    Builder builder(gladeSearchPath, UI_FILE);
    this->window.reset(GTK_WINDOW(builder.get(UI_DIALOG_NAME)));

    buildLabel(builder, opacityFeature);
    previewImage = GTK_PICTURE(builder.get("imgPreview"));
    alphaRange = GTK_RANGE(builder.get("scaleAlpha"));
    valueLabel = GTK_LABEL(builder.get("lbAlphaValue"));

    gtk_range_set_value(alphaRange, byteToPercent(alpha));

    setPreviewImage(alpha);

    // The slider is the one thing to do here: focus it right away (arrow keys, Home/End, Enter applies)
    gtk_window_set_focus(this->window.get(), GTK_WIDGET(alphaRange));

    g_signal_connect(alphaRange, "value-changed", G_CALLBACK(+[](GtkRange* range, gpointer self) {
                         static_cast<SelectOpacityDialog*>(self)->setPreviewImage(
                                 percentToByte(round_cast<int>(gtk_range_get_value(range))));
                     }),
                     this);

    g_signal_connect(builder.get("btOk"), "clicked", G_CALLBACK(+[](GtkButton*, SelectOpacityDialog* self) {
                         self->callback(percentToByte(gtk_range_get_value(self->alphaRange)), self->opacityFeature);
                         gtk_window_close(self->window.get());
                     }),
                     this);
}

xoj::popup::SelectOpacityDialog::~SelectOpacityDialog() = default;

const int PREVIEW_WIDTH = 220;
const int PREVIEW_HEIGTH = 110;
const int PREVIEW_BORDER = 24;
const int PREVIEW_CHECKER = 10;

void xoj::popup::SelectOpacityDialog::setPreviewImage(int alpha) {
    xoj::util::CairoSurfaceSPtr surface(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, PREVIEW_WIDTH, PREVIEW_HEIGTH),
                                        xoj::util::adopt);
    xoj::util::CairoSPtr cairo(cairo_create(surface.get()), xoj::util::adopt);
    cairo_t* cr = cairo.get();

    // Checkerboard under the preview shape, so that transparency is visible
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_paint(cr);
    cairo_set_source_rgb(cr, 0.88, 0.88, 0.88);
    for (int y = 0; y * PREVIEW_CHECKER < PREVIEW_HEIGTH; ++y) {
        for (int x = (y % 2); x * PREVIEW_CHECKER < PREVIEW_WIDTH; x += 2) {
            cairo_rectangle(cr, x * PREVIEW_CHECKER, y * PREVIEW_CHECKER, PREVIEW_CHECKER, PREVIEW_CHECKER);
        }
    }
    cairo_fill(cr);

    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    cairo_set_source_rgba(cr, 0, 0x80 / 255.0, 0, alpha / 255.0);
    cairo_rectangle(cr, PREVIEW_BORDER, PREVIEW_BORDER, PREVIEW_WIDTH - PREVIEW_BORDER * 2,
                    PREVIEW_HEIGTH - PREVIEW_BORDER * 2);
    cairo_fill(cr);

    if (opacityFeature == OPACITY_FILL_PEN) {
        cairo_set_line_width(cr, 6);
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        cairo_set_source_rgb(cr, 0, 0x80 / 255.0, 0);
        cairo_rectangle(cr, PREVIEW_BORDER, PREVIEW_BORDER, PREVIEW_WIDTH - PREVIEW_BORDER * 2,
                        PREVIEW_HEIGTH - PREVIEW_BORDER * 2);
        cairo_stroke(cr);
    }

    auto texture = xoj::util::gtk::cairoSurfaceToGdkTexture(surface.get());
    gtk_picture_set_paintable(previewImage, GDK_PAINTABLE(texture.get()));

    gtk_label_set_text(valueLabel, (std::to_string(round_cast<int>(byteToPercent(alpha))) + "%").c_str());
}
