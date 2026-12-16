/*
 * Xournal++
 *
 * Settings Dialog
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <cairo.h>    // for cairo_surface_t, cairo_t
#include <gtk/gtk.h>  // for GtkSnapshot, GdkTexture

#include "util/raii/CairoWrappers.h"
#include "util/raii/GObjectSPtr.h"

class Shadow {
private:
    Shadow();
    ~Shadow() = default;

    static Shadow& getInstance();

    void drawShadowImpl(cairo_t* cr, int x, int y, int width, int height);

    static void paintEdge(cairo_t* cr, cairo_surface_t* image, int x, int y, int width, int height);

    void drawShadowTop(cairo_t* cr, int x, int y, int width);
    void drawShadowLeft(cairo_t* cr, int x, int y, int height);
    void drawShadowRight(cairo_t* cr, int x, int y, int height);
    void drawShadowBottom(cairo_t* cr, int x, int y, int width);

public:
    /**
     * This is the public interface of this class
     */
    static void drawShadow(cairo_t* cr, int x, int y, int width, int height);
    static void drawShadowNodes(GtkSnapshot* snapshot, double x, double y, int width, int height);
    static int getShadowBottomRightSize();
    static int getShadowTopLeftSize();

private:
    void ensureTextures();
    void drawShadowNodesImpl(GtkSnapshot* snapshot, double x, double y, int width, int height);

    xoj::util::CairoSurfaceSPtr edgeTopLeft;
    xoj::util::CairoSurfaceSPtr edgeTopRight;
    xoj::util::CairoSurfaceSPtr edgeBottomLeft;
    xoj::util::CairoSurfaceSPtr edgeBottomRight;

    xoj::util::CairoSurfaceSPtr top;
    xoj::util::CairoSurfaceSPtr right;
    xoj::util::CairoSurfaceSPtr bottom;
    xoj::util::CairoSurfaceSPtr left;

    xoj::util::GObjectSPtr<GdkTexture> texEdgeTopLeft;
    xoj::util::GObjectSPtr<GdkTexture> texEdgeTopRight;
    xoj::util::GObjectSPtr<GdkTexture> texEdgeBottomLeft;
    xoj::util::GObjectSPtr<GdkTexture> texEdgeBottomRight;
    xoj::util::GObjectSPtr<GdkTexture> texTop;
    xoj::util::GObjectSPtr<GdkTexture> texRight;
    xoj::util::GObjectSPtr<GdkTexture> texBottom;
    xoj::util::GObjectSPtr<GdkTexture> texLeft;
};
