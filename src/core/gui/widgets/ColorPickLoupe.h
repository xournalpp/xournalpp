/*
 * Xournal++
 *
 * Magnifier that follows the pointer while the eyedropper is armed: a zoomed-in grid of the pixels around the
 * pointer, the pixel that will be picked outlined, and its hex value underneath.
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <string>

#include <cairo.h>
#include <gtk/gtk.h>

#include "util/Color.h"
#include "util/Point.h"
#include "util/raii/CairoWrappers.h"

class ColorPickLoupe final {
public:
    /// Number of source pixels across the loupe (odd, so that one pixel is exactly in the middle)
    static constexpr int GRID = 11;

    /// The loupe is added as an overlay of `overlay` (not interactive: it never takes pointer events)
    explicit ColorPickLoupe(GtkOverlay* overlay);
    ~ColorPickLoupe();
    ColorPickLoupe(const ColorPickLoupe&) = delete;
    ColorPickLoupe& operator=(const ColorPickLoupe&) = delete;

    /// Show the loupe next to `pointer` (in the overlay's coordinates), displaying the GRIDxGRID `pixels`
    void show(const xoj::util::Point<double>& pointer, xoj::util::CairoSurfaceSPtr pixels);
    void hide();

private:
    static void draw(GtkDrawingArea*, cairo_t* cr, int width, int height, gpointer self);
    static gboolean onGetChildPosition(GtkOverlay* overlay, GtkWidget* widget, GdkRectangle* allocation,
                                       gpointer self);

    GtkOverlay* overlay = nullptr;
    GtkWidget* area = nullptr;
    gulong childPosSignalId = 0;
    int posX = 0;
    int posY = 0;
    xoj::util::CairoSurfaceSPtr pixels;
};
