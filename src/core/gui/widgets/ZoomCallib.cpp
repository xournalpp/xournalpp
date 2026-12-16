/*
 * Xournal++
 *
 * Control to callibrate the zoom to fit the display DPI
 *
 * @author Xournal Team
 * http://xournal.sf.net
 *
 * @license GPL
 */
#include "ZoomCallib.h"

#include <cairo.h>  // for cairo_set_source_rgb, cairo_fill, cairo_move_to

G_DEFINE_TYPE(ZoomCallib, zoomcallib, GTK_TYPE_DRAWING_AREA);

static void zoomcallib_draw(GtkDrawingArea* area, cairo_t* cr, int width, int height, gpointer user_data);

void zoomcallib_set_val(ZoomCallib* callib, gint val) {
    g_return_if_fail(IS_ZOOM_CALLIB(callib));
    callib->val = val;

    if (gtk_widget_is_drawable(GTK_WIDGET(callib))) {
        gtk_widget_queue_draw(GTK_WIDGET(callib));
    }
}

auto zoomcallib_new() -> GtkWidget* { return GTK_WIDGET(g_object_new(zoomcallib_get_type(), nullptr)); }

static void zoomcallib_class_init(ZoomCallibClass* /*klass*/) {}

static void zoomcallib_init(ZoomCallib* zc) {
    zc->val = 72;
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(zc), 200);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(zc), 75);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(zc), zoomcallib_draw, nullptr, nullptr);
}

static void zoomcallib_draw(GtkDrawingArea* area, cairo_t* cr, int areaWidth, int areaHeight,
                            gpointer /*user_data*/) {
    GtkWidget* widget = GTK_WIDGET(area);
    if (!IS_ZOOM_CALLIB(widget)) {
        g_message("zoomcallib_draw without a ZoomCallib");
        return;
    }

    cairo_text_extents_t extents;

    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_paint(cr);

    gdouble hafCm = (ZOOM_CALLIB(widget)->val / 2.54) / 2;

    int h = areaHeight;
    int tickHeight = 50;
    if (h < tickHeight) {
        tickHeight = areaHeight - 10;
    }

    cairo_select_font_face(cr, "Serif", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 13);

    auto cx = [x_base = 2, hafCm](int i) { return x_base + i * hafCm; };
    for (int i = 0; cx(i) < areaWidth; ++i) {
        gdouble x = cx(i);

        int y = 0;
        if (i % 2 == 0) {
            cairo_set_source_rgb(cr, 0, 0, 0);
            y = tickHeight - 3;
        } else {
            cairo_set_source_rgb(cr, 0.5, 0.5, 0.5);
            y = tickHeight - 17;
        }

        cairo_rectangle(cr, x, 2 + h - y, 1, y);

        cairo_fill(cr);

        if (i % 2 == 0 && i != 0 && x < areaWidth - 20) {
            cairo_set_source_rgb(cr, 0, 0, 0);

            char* txt = g_strdup_printf("%i", i / 2);
            cairo_text_extents(cr, txt, &extents);

            cairo_move_to(cr, x - extents.width / 2, h - y - 3);

            cairo_show_text(cr, txt);
            g_free(txt);
        }
    }
}
