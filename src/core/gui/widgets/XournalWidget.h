/*
 * Xournal++
 *
 * Xournal widget which is the "View" widget
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <memory>    // for unique_ptr
#include <optional>  // for optional

#include <glib-object.h>  // for G_TYPE_CHECK_INSTANCE_CAST, G_TYPE_C...
#include <glib.h>         // for G_BEGIN_DECLS, G_END_DECLS
#include <gtk/gtk.h>      // for GtkWidget, GtkWidgetClass

#include "util/Rectangle.h"  // for Rectangle
struct _GtkXournal;
struct _GtkXournalClass;

G_BEGIN_DECLS

#define GTK_XOURNAL(obj) G_TYPE_CHECK_INSTANCE_CAST(obj, gtk_xournal_get_type(), GtkXournal)
#define GTK_XOURNAL_CLASS(klass) G_TYPE_CHECK_CLASS_CAST(klass, gtk_xournal_get_type(), GtkXournalClass)
#define GTK_IS_XOURNAL(obj) G_TYPE_CHECK_INSTANCE_TYPE(obj, gtk_xournal_get_type())

class EditSelection;
class Layout;
class XojPageView;
class ScrollHandling;
class XournalView;
class InputContext;


struct GtkXournalTileCache;
class CanvasProfiler;

typedef struct _GtkXournal GtkXournal;
typedef struct _GtkXournalClass GtkXournalClass;

struct _GtkXournal {
    GtkWidget widget;

    /**
     * The view class
     */
    XournalView* view;

    /**
     * Scrollbars
     */
    ScrollHandling* scrollHandling;


    Layout* layout;


    /**
     * Selected content, if any
     */
    EditSelection* selection;

    /**
     * Input handling
     */
    InputContext* input = nullptr;

    GtkAdjustment* vadjustment;
    GtkAdjustment* hadjustment;
    GtkScrollablePolicy hscroll_policy;
    GtkScrollablePolicy vscroll_policy;

    GtkXournalTileCache* tileCache;

    /**
     * Optional performance instrumentation (allocated only when XOJ_PERF=1)
     */
    std::unique_ptr<CanvasProfiler> perf;
};

struct _GtkXournalClass {
    GtkWidgetClass parent_class;
};

GType gtk_xournal_get_type();

GtkWidget* gtk_xournal_new(XournalView* view, InputContext* inputContext, GtkAdjustment* vadj, GtkAdjustment* hadj);

Layout* gtk_xournal_get_layout(GtkWidget* widget);

void gtk_xournal_scroll_relative(GtkWidget* widget, double x, double y);

void gtk_xournal_repaint(GtkWidget* widget);

/// The given area is in Layout pixel-coordinates
void gtk_xournal_repaint_area(GtkWidget* widget, int x1, int y1, int x2, int y2);

G_END_DECLS

std::optional<xoj::util::Rectangle<double>> gtk_xournal_get_visible_area(GtkWidget* widget, const XojPageView* p);

/// Per-snapshot instrumentation summary (always updated on gtk_xournal_snapshot for profiling and testing).
struct CanvasSnapshotStats {
    size_t pages = 0;
    size_t texturesUpdated = 0;
    gint64 rasterPixels = 0;
    size_t staticPageTileNodes = 0;
    size_t overlayTilesCached = 0;
    size_t overlayTilesRasterized = 0;
    size_t animatedMediaOverlayNodes = 0;
    bool recolorGpuActive = false;
};

/// The XOJ_PERF=1 profiler of the canvas; null when the instrumentation is disabled (or the widget is disposed).
CanvasProfiler* gtk_xournal_get_profiler(GtkWidget* widget);

/// Snapshot statistics from the most recent gtk_xournal_snapshot() invocation.
CanvasSnapshotStats gtk_xournal_get_last_snapshot_stats(GtkWidget* widget);
