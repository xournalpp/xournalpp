#include "ColorPickLoupe.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>

namespace {
constexpr int CELL = 11;                                 // on-screen size of one source pixel
constexpr int DIAMETER = ColorPickLoupe::GRID * CELL;    // 121
constexpr int LABEL_HEIGHT = 24;
constexpr int PADDING = 4;
constexpr int WIDTH = DIAMETER + 2 * PADDING;
constexpr int HEIGHT = DIAMETER + LABEL_HEIGHT + 3 * PADDING;
constexpr double OFFSET = 22.0;                          // gap between the pointer and the loupe
}  // namespace

ColorPickLoupe::ColorPickLoupe(GtkOverlay* overlay): overlay(overlay), area(gtk_drawing_area_new()) {
    g_object_add_weak_pointer(G_OBJECT(this->overlay), reinterpret_cast<gpointer*>(&this->overlay));
    g_object_add_weak_pointer(G_OBJECT(this->area), reinterpret_cast<gpointer*>(&this->area));
    gtk_widget_set_halign(area, GTK_ALIGN_START);
    gtk_widget_set_valign(area, GTK_ALIGN_START);
    gtk_widget_set_can_target(area, false);
    gtk_widget_set_can_focus(area, false);
    gtk_widget_set_visible(area, false);
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(area), WIDTH);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(area), HEIGHT);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), &ColorPickLoupe::draw, this, nullptr);
    this->childPosSignalId =
            g_signal_connect(overlay, "get-child-position", G_CALLBACK(&ColorPickLoupe::onGetChildPosition), this);
    gtk_overlay_add_overlay(overlay, area);
}

ColorPickLoupe::~ColorPickLoupe() {
    if (this->overlay) {
        if (this->childPosSignalId != 0) {
            g_signal_handler_disconnect(this->overlay, this->childPosSignalId);
            this->childPosSignalId = 0;
        }
        if (this->area && gtk_widget_get_parent(this->area) == GTK_WIDGET(this->overlay)) {
            gtk_overlay_remove_overlay(this->overlay, this->area);
        }
        g_object_remove_weak_pointer(G_OBJECT(this->overlay), reinterpret_cast<gpointer*>(&this->overlay));
        this->overlay = nullptr;
    }
    if (this->area) {
        g_object_remove_weak_pointer(G_OBJECT(this->area), reinterpret_cast<gpointer*>(&this->area));
        this->area = nullptr;
    }
}

gboolean ColorPickLoupe::onGetChildPosition(GtkOverlay*, GtkWidget* widget, GdkRectangle* allocation, gpointer data) {
    auto* self = static_cast<ColorPickLoupe*>(data);
    if (widget != self->area) {
        return FALSE;
    }
    allocation->x = self->posX;
    allocation->y = self->posY;
    allocation->width = WIDTH;
    allocation->height = HEIGHT;
    return TRUE;
}

void ColorPickLoupe::show(const xoj::util::Point<double>& pointer, xoj::util::CairoSurfaceSPtr newPixels) {
    this->pixels = std::move(newPixels);

    // Bottom-right of the pointer; flip to the other side when it would leave the overlay
    const double maxX = gtk_widget_get_width(GTK_WIDGET(overlay)) - WIDTH;
    const double maxY = gtk_widget_get_height(GTK_WIDGET(overlay)) - HEIGHT;
    double x = pointer.x + OFFSET;
    double y = pointer.y + OFFSET;
    if (x > maxX) {
        x = pointer.x - OFFSET - WIDTH;
    }
    if (y > maxY) {
        y = pointer.y - OFFSET - HEIGHT;
    }
    const int nextX = static_cast<int>(std::max(0.0, x));
    const int nextY = static_cast<int>(std::max(0.0, y));
    const bool posChanged = (nextX != this->posX || nextY != this->posY);
    this->posX = nextX;
    this->posY = nextY;

    if (!gtk_widget_get_visible(area)) {
        gtk_widget_set_visible(area, true);
    } else if (posChanged) {
        gtk_widget_queue_allocate(GTK_WIDGET(overlay));
    }
    gtk_widget_queue_draw(area);
}

void ColorPickLoupe::hide() {
    pixels.reset();
    gtk_widget_set_visible(area, false);
}

static void roundedRect(cairo_t* cr, double x, double y, double w, double h, double r) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
}

void ColorPickLoupe::draw(GtkDrawingArea*, cairo_t* cr, int, int, gpointer data) {
    auto* self = static_cast<ColorPickLoupe*>(data);
    if (!self->pixels) {
        return;
    }
    cairo_surface_t* src = self->pixels.get();
    cairo_surface_flush(src);
    const auto* px = reinterpret_cast<const uint32_t*>(cairo_image_surface_get_data(src));
    const int stride = cairo_image_surface_get_stride(src) / 4;
    const uint32_t center = px[(GRID / 2) * stride + GRID / 2];

    const double cx = PADDING + DIAMETER / 2.0;
    const double cy = PADDING + DIAMETER / 2.0;

    // Magnified pixels inside a circle
    cairo_save(cr);
    cairo_arc(cr, cx, cy, DIAMETER / 2.0, 0, 2 * G_PI);
    cairo_clip(cr);
    cairo_translate(cr, PADDING, PADDING);
    cairo_scale(cr, CELL, CELL);
    cairo_set_source_surface(cr, src, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
    cairo_paint(cr);
    cairo_restore(cr);

    // Pixel grid
    cairo_save(cr);
    cairo_arc(cr, cx, cy, DIAMETER / 2.0, 0, 2 * G_PI);
    cairo_clip(cr);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.18);
    cairo_set_line_width(cr, 1.0);
    for (int i = 1; i < GRID; i++) {
        cairo_move_to(cr, PADDING + i * CELL + 0.5, PADDING);
        cairo_line_to(cr, PADDING + i * CELL + 0.5, PADDING + DIAMETER);
        cairo_move_to(cr, PADDING, PADDING + i * CELL + 0.5);
        cairo_line_to(cr, PADDING + DIAMETER, PADDING + i * CELL + 0.5);
    }
    cairo_stroke(cr);
    cairo_restore(cr);

    // The pixel that will be picked
    const double mid = PADDING + (GRID / 2) * CELL;
    cairo_set_line_width(cr, 3.0);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_rectangle(cr, mid + 0.5, mid + 0.5, CELL - 1, CELL - 1);
    cairo_stroke(cr);
    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_rectangle(cr, mid + 0.5, mid + 0.5, CELL - 1, CELL - 1);
    cairo_stroke(cr);

    // Ring
    cairo_set_line_width(cr, 3.0);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_arc(cr, cx, cy, DIAMETER / 2.0, 0, 2 * G_PI);
    cairo_stroke(cr);
    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.6);
    cairo_arc(cr, cx, cy, DIAMETER / 2.0 + 1.5, 0, 2 * G_PI);
    cairo_stroke(cr);

    // Label: swatch + hex
    const double ly = PADDING + DIAMETER + PADDING;
    roundedRect(cr, PADDING, ly, DIAMETER, LABEL_HEIGHT, 6);
    cairo_set_source_rgba(cr, 0.1, 0.1, 0.1, 0.88);
    cairo_fill(cr);
    const double r = double((center >> 16) & 0xFF) / 255.0;
    const double g = double((center >> 8) & 0xFF) / 255.0;
    const double b = double(center & 0xFF) / 255.0;
    roundedRect(cr, PADDING + 5, ly + 5, 14, LABEL_HEIGHT - 10, 3);
    cairo_set_source_rgb(cr, r, g, b);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.8);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    char text[16];
    std::snprintf(text, sizeof text, "#%02X%02X%02X", (center >> 16) & 0xFF, (center >> 8) & 0xFF, center & 0xFF);
    cairo_select_font_face(cr, "monospace", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 13);
    cairo_text_extents_t ext;
    cairo_text_extents(cr, text, &ext);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_move_to(cr, PADDING + 26, ly + (LABEL_HEIGHT + ext.height) / 2.0);
    cairo_show_text(cr, text);
}
