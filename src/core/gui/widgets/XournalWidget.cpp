#include "XournalWidget.h"

#include <algorithm>      // for max, min
#include <cmath>          // for NAN, floor, ceil, llround, hypot, atan2, atan
#include <cstdio>         // for fprintf, stderr
#include <cstdlib>        // for getenv
#include <cstring>        // for memcpy
#include <deque>          // for deque
#include <optional>       // for optional
#include <string_view>    // for string_view
#include <unordered_map>  // for unordered_map
#include <unordered_set>  // for unordered_set
#include <utility>        // for exchange, move
#include <vector>         // for vector

#include <cairo.h>     // for cairo_restore, cairo_save
#include <gdk/gdk.h>   // for GdkRectangle, gdk_rectangle_intersect
#include <graphene.h>  // for graphene_rect_t, GRAPHENE_RECT_INIT

#include "control/Control.h"                // for Control
#include "control/ToolEnums.h"              // for TOOL_PLAY_OBJECT
#include "control/ToolHandler.h"            // for ToolHandler
#include "control/settings/Settings.h"      // for Settings
#include "control/tools/EditSelection.h"    // for EditSelection
#include "gui/Layout.h"                     // for Layout
#include "gui/LegacyRedrawable.h"           // for Redrawable
#include "gui/MediaAnimationController.h"   // for MediaAnimationController
#include "gui/PageView.h"                   // for XojPageView
#include "gui/Shadow.h"                     // for Shadow
#include "gui/XournalView.h"                // for XournalView
#include "gui/inputdevices/InputContext.h"  // for InputContext
#include "gui/scroll/ScrollHandling.h"      // for ScrollHandling
#include "gui/widgets/CanvasProfiler.h"     // for CanvasProfiler
#include "util/Color.h"                     // for cairo_set_source_rgbi
#include "util/Rectangle.h"                 // for Rectangle
#include "util/raii/CairoWrappers.h"        // for CairoSPtr, CairoSurfaceSPtr, CairoRegionSPtr
#include "util/raii/GObjectSPtr.h"          // for GObjectSPtr
#include "view/View.h"                      // for OPACITY_NO_AUDIO

#include "config-debug.h"  // for DEBUG_DRAW_WIDGET

/*
 * Declares:
 *      static void gtk_xournal_class_init(GtkXournalClass*);
 *      static void gtk_xournal_init(GtkXournal*);
 * Defines
 *      gtk_xournal_parent_class (pointer to GtkWidgetClass instance)
 *      GType gtk_xournal_get_type();
 */
G_DEFINE_TYPE_WITH_CODE(GtkXournal, gtk_xournal, GTK_TYPE_WIDGET, G_IMPLEMENT_INTERFACE(GTK_TYPE_SCROLLABLE, NULL))

static void gtk_xournal_measure(GtkWidget* widget, GtkOrientation orientation, int for_size, int* minimum, int* natural,
                                int* minimum_baseline, int* natural_baseline);
static void gtk_xournal_size_allocate(GtkWidget* widget, int width, int height, int baseline);
static void gtk_xournal_snapshot(GtkWidget* widget, GtkSnapshot* snapshot);
static void gtk_xournal_dispose(GObject* object);
static void gtk_xournal_unmap(GtkWidget* widget);
static void gtk_xournal_css_changed(GtkWidget* widget, GtkCssStyleChange* change);
static void gtk_xournal_system_setting_changed(GtkWidget* widget, GtkSystemSetting setting);

static void gtk_xournal_set_property(GObject* object, guint prop_id, const GValue* value, GParamSpec* pspec);
static void gtk_xournal_get_property(GObject* object, guint prop_id, GValue* value, GParamSpec* pspec);

// Layout-space tiles cache the composited canvas for pages with active overlays (such as the
// highlighter's multiply operator and the text cursor's difference operator). Static pages use
// per-page GPU texture tiles in page-local coordinates and never invalidate on scroll.
struct GtkXournalTileCache {
    static constexpr int tileSize = 128;

    struct TileKey {
        int tx = 0;
        int ty = 0;
        bool operator==(const TileKey&) const = default;
    };

    struct TileKeyHash {
        size_t operator()(const TileKey& k) const noexcept {
            const uint64_t a = static_cast<uint32_t>(k.tx);
            const uint64_t b = static_cast<uint32_t>(k.ty);
            return std::hash<uint64_t>{}((a << 32) | b);
        }
    };

    struct ActiveOverlayPage {
        const XojPageView* view = nullptr;
        xoj::util::Point<int> pos{};
        uint64_t bufferGeneration = 0;
    };

    double surfaceScale = 0.0;
    double zoom = 0.0;
    int dpiScale = 0;
    bool fullRepaint = false;

    // Everything but the canvas content (pages, strokes...) that the canvas painting depends on. The tiles are
    // thrown away when it changes, as nothing reports those changes through the damage API.
    struct PaintInputs {
        bool showPageShadow = false;
        uint32_t borderColor = 0;
        uint32_t backgroundColor = 0;
        bool operator==(const PaintInputs& o) const = default;
    } paintInputs;

    /// Damage accumulated in Layout pixel-coordinates
    xoj::util::CairoRegionSPtr damage{cairo_region_create(), xoj::util::adopt};
    using TileRef = xoj::util::GObjectSPtr<GdkTexture>;
    std::unordered_map<TileKey, TileRef, TileKeyHash> overlayTiles;
    std::vector<ActiveOverlayPage> activeOverlayPages;

    /// Reusable scratch surface for staleTiles > 1 flat replay
    xoj::util::CairoSurfaceSPtr scratchFlat;
    int scratchW = 0;
    int scratchH = 0;

    std::vector<XojPageView::PageTextureTile> pageTilesScratch;
    std::vector<xoj::gui::MediaAnimationController::OverlayDrawItem> mediaOverlaysScratch;
    CanvasSnapshotStats lastStats;

    void invalidateOverlayTiles() {
        overlayTiles.clear();
        activeOverlayPages.clear();
        scratchFlat.reset();
        scratchW = 0;
        scratchH = 0;
    }

    /// Forget the cached tiles: the next frame rebuilds them
    void invalidate() {
        invalidateOverlayTiles();
        fullRepaint = true;
    }
};

CanvasProfiler* gtk_xournal_get_profiler(GtkWidget* widget) { return GTK_XOURNAL(widget)->perf.get(); }

CanvasSnapshotStats gtk_xournal_get_last_snapshot_stats(GtkWidget* widget) {
    g_return_val_if_fail(widget != nullptr, CanvasSnapshotStats{});
    g_return_val_if_fail(GTK_IS_XOURNAL(widget), CanvasSnapshotStats{});
    auto* cache = GTK_XOURNAL(widget)->tileCache;
    return cache ? cache->lastStats : CanvasSnapshotStats{};
}

auto gtk_xournal_new(XournalView* view, InputContext* inputContext, GtkAdjustment* vadj, GtkAdjustment* hadj)
        -> GtkWidget* {
    GtkXournal* xoj = GTK_XOURNAL(g_object_new(gtk_xournal_get_type(), nullptr));
    xoj->view = view;
    xoj->scrollHandling = inputContext->getScrollHandling();
    xoj->layout = new Layout(view, inputContext->getScrollHandling());
    xoj->selection = nullptr;
    xoj->input = inputContext;

    // Scrollable interface
    xoj->vadjustment = GTK_ADJUSTMENT(g_object_ref(vadj));
    xoj->hadjustment = GTK_ADJUSTMENT(g_object_ref(hadj));
    xoj->vscroll_policy = GTK_SCROLL_NATURAL;
    xoj->hscroll_policy = GTK_SCROLL_NATURAL;
    xoj->tileCache = new GtkXournalTileCache();
    if (CanvasProfiler::enabled()) {
        xoj->perf = std::make_unique<CanvasProfiler>();
        g_signal_connect(xoj, "map", G_CALLBACK(+[](GtkWidget* w, gpointer) {
                             if (auto* perf = GTK_XOURNAL(w)->perf.get()) {
                                 perf->attach(w);
                             }
                         }),
                         nullptr);
        g_signal_connect(xoj, "unmap", G_CALLBACK(+[](GtkWidget* w, gpointer) {
                             if (auto* perf = GTK_XOURNAL(w)->perf.get()) {
                                 perf->detach();
                             }
                         }),
                         nullptr);
    }

    g_signal_connect(xoj, "notify::scale-factor", G_CALLBACK(+[](GtkWidget* w, GParamSpec*, gpointer) {
                         auto* self = GTK_XOURNAL(w);
                         if (!self->view || !gtk_widget_get_root(w)) {
                             return;
                         }
                         for (const auto& pv: self->view->getViewPages()) {
                             if (pv->isVisible()) {
                                 pv->rerenderPage();
                             } else {
                                 pv->deleteViewBuffer();
                             }
                         }
                         gtk_xournal_repaint(w);
                     }),
                     nullptr);

    return GTK_WIDGET(xoj);
}

enum { PROP_0, PROP_HADJUSTMENT, PROP_VADJUSTMENT, PROP_HSCROLL_POLICY, PROP_VSCROLL_POLICY };

static void gtk_xournal_class_init(GtkXournalClass* cptr) {
    auto* widget_class = reinterpret_cast<GtkWidgetClass*>(cptr);

    widget_class->measure = gtk_xournal_measure;
    widget_class->size_allocate = gtk_xournal_size_allocate;
    widget_class->snapshot = gtk_xournal_snapshot;
    widget_class->unmap = gtk_xournal_unmap;
    widget_class->css_changed = gtk_xournal_css_changed;
    widget_class->system_setting_changed = gtk_xournal_system_setting_changed;

    G_OBJECT_CLASS(cptr)->dispose = gtk_xournal_dispose;

    // Scrollable interface
    G_OBJECT_CLASS(cptr)->set_property = gtk_xournal_set_property;
    G_OBJECT_CLASS(cptr)->get_property = gtk_xournal_get_property;
    g_object_class_override_property(G_OBJECT_CLASS(cptr), PROP_HADJUSTMENT, "hadjustment");
    g_object_class_override_property(G_OBJECT_CLASS(cptr), PROP_VADJUSTMENT, "vadjustment");
    g_object_class_override_property(G_OBJECT_CLASS(cptr), PROP_HSCROLL_POLICY, "hscroll-policy");
    g_object_class_override_property(G_OBJECT_CLASS(cptr), PROP_VSCROLL_POLICY, "vscroll-policy");
}

auto gtk_xournal_get_visible_area(GtkWidget* widget, const XojPageView* p)
        -> std::optional<xoj::util::Rectangle<double>> {
    if (!p || !p->isVisible()) {
        return std::nullopt;
    }

    g_return_val_if_fail(widget != nullptr, std::nullopt);
    g_return_val_if_fail(GTK_IS_XOURNAL(widget), std::nullopt);

    GtkXournal* xournal = GTK_XOURNAL(widget);

    // The widget can outlive its XournalView (and be disposed) while the window is being torn down
    GtkAdjustment* vadj = xournal->vadjustment;
    GtkAdjustment* hadj = xournal->hadjustment;
    if (!xournal->view || !vadj || !hadj) {
        return std::nullopt;
    }

    GdkRectangle r2;
    r2.x = static_cast<int>(gtk_adjustment_get_value(hadj));
    r2.y = static_cast<int>(gtk_adjustment_get_value(vadj));
    r2.width = static_cast<int>(gtk_adjustment_get_page_size(hadj));
    r2.height = static_cast<int>(gtk_adjustment_get_page_size(vadj));

    GdkRectangle r1;
    auto pos = p->getPixelPosition();
    r1.x = pos.x;
    r1.y = pos.y;
    r1.width = p->getDisplayWidth();
    r1.height = p->getDisplayHeight();

    GdkRectangle r3 = {0, 0, 0, 0};
    gdk_rectangle_intersect(&r1, &r2, &r3);

    if (r3.width == 0 && r3.height == 0) {
        return std::nullopt;
    }

    r3.x -= r1.x;
    r3.y -= r1.y;

    double zoom = xournal->view->getZoom();

    if (r3.x < 0 || r3.y < 0) {
        g_warning("XournalWidget:gtk_xournal_get_visible_area: intersection rectangle coordinates are negative which "
                  "should never happen");
    }

    return xoj::util::Rectangle<double>(std::max(r3.x, 0) / zoom, std::max(r3.y, 0) / zoom, r3.width / zoom,
                                        r3.height / zoom);
}

auto gtk_xournal_get_layout(GtkWidget* widget) -> Layout* {
    g_return_val_if_fail(widget != nullptr, nullptr);
    g_return_val_if_fail(GTK_IS_XOURNAL(widget), nullptr);

    GtkXournal* xournal = GTK_XOURNAL(widget);
    return xournal->layout;
}

static void gtk_xournal_init(GtkXournal* xournal) {
    GtkWidget* widget = GTK_WIDGET(xournal);

    gtk_widget_set_can_focus(widget, true);
    gtk_widget_set_focusable(widget, true);
    gtk_widget_set_hexpand(widget, true);
    gtk_widget_set_vexpand(widget, true);
}

static void gtk_xournal_measure(GtkWidget* widget, GtkOrientation orientation, int /*for_size*/, int* minimum,
                                int* natural, int* minimum_baseline, int* natural_baseline) {
    g_return_if_fail(GTK_IS_XOURNAL(widget));
    GtkXournal* xournal = GTK_XOURNAL(widget);

    // No layout (or no view to compute it) once the widget has been detached from its XournalView
    const int size = !xournal->layout || !xournal->view ? 0 :
                     (orientation == GTK_ORIENTATION_HORIZONTAL)  ? xournal->layout->getMinimalPixelWidth() :
                                                                    xournal->layout->getMinimalPixelHeight();
    if (minimum) {
        *minimum = size;
    }
    if (natural) {
        *natural = size;
    }
    if (minimum_baseline) {
        *minimum_baseline = -1;
    }
    if (natural_baseline) {
        *natural_baseline = -1;
    }
}

/**
 * This method is called while scrolling or after the XournalWidget size has changed
 */
static void gtk_xournal_size_allocate(GtkWidget* widget, int width, int height, int baseline) {
    g_return_if_fail(widget != nullptr);
    g_return_if_fail(GTK_IS_XOURNAL(widget));

    GTK_WIDGET_CLASS(gtk_xournal_parent_class)->size_allocate(widget, width, height, baseline);

    for (GtkWidget* child = gtk_widget_get_first_child(widget); child != nullptr;
         child = gtk_widget_get_next_sibling(child)) {
        if (GTK_IS_POPOVER(child)) {
            gtk_popover_present(GTK_POPOVER(child));
        }
    }

    GtkXournal* xournal = GTK_XOURNAL(widget);

    if (auto* layout = gtk_xournal_get_layout(widget); layout && xournal->view) {
        Layout::DelayUpdateGuard guard(*layout);
        if (xournal->hadjustment) {
            gtk_adjustment_set_page_size(xournal->hadjustment, width);
        }
        if (xournal->vadjustment) {
            gtk_adjustment_set_page_size(xournal->vadjustment, height);
        }
        layout->recomputeCenteringPadding(width, height);
        if (layout->isPresentationMode()) {
            // Keep the presented page in the exact center when the window is resized
            xournal->view->scrollTo(xournal->view->getCurrentPage());
        }
    } else {
        if (xournal->hadjustment) {
            gtk_adjustment_set_page_size(xournal->hadjustment, width);
        }
        if (xournal->vadjustment) {
            gtk_adjustment_set_page_size(xournal->vadjustment, height);
        }
    }
}

static void gtk_xournal_draw_shadow(GtkXournal* xournal, cairo_t* cr, int left, int top, int width, int height,
                                    bool selected) {
    Settings* settings = xournal->view->getControl()->getSettings();
    bool showShadow = settings->isShowPageShadow();
    if (selected) {
        if (showShadow) {
            Shadow::drawShadow(cr, left - 2, top - 2, width + 4, height + 4);
        }

        // Draw border
        Util::cairo_set_source_rgbi(cr, settings->getBorderColor());
        cairo_set_line_width(cr, 2.0);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_SQUARE);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_MITER);

        cairo_rectangle(cr, left - 1, top - 1, width + 2, height + 2);
        cairo_stroke(cr);
    } else if (showShadow) {
        Shadow::drawShadow(cr, left, top, width, height);
    }
}

static void gtk_xournal_draw_page_chrome_nodes(GtkSnapshot* snapshot, const Settings* settings, double left, double top,
                                               int width, int height, bool selected) {
    const bool showShadow = settings->isShowPageShadow();
    if (selected) {
        if (showShadow) {
            Shadow::drawShadowNodes(snapshot, left - 2.0, top - 2.0, width + 4, height + 4);
        }
        GskRoundedRect outline;
        const auto borderRect = GRAPHENE_RECT_INIT(static_cast<float>(left - 2.0), static_cast<float>(top - 2.0),
                                                   static_cast<float>(width + 4), static_cast<float>(height + 4));
        gsk_rounded_rect_init_from_rect(&outline, &borderRect, 0.f);
        const float widths[4] = {2.f, 2.f, 2.f, 2.f};
        const GdkRGBA rgba = Util::rgb_to_GdkRGBA(settings->getBorderColor());
        const GdkRGBA colors[4] = {rgba, rgba, rgba, rgba};
        gtk_snapshot_append_border(snapshot, &outline, widths, colors);
    } else if (showShadow) {
        Shadow::drawShadowNodes(snapshot, left, top, width, height);
    }
}

void gtk_xournal_repaint(GtkWidget* widget) {
    g_return_if_fail(widget != nullptr);
    g_return_if_fail(GTK_IS_XOURNAL(widget));

    // The tile cache is gone once the widget is disposed: nothing left to repaint
    if (auto* cache = GTK_XOURNAL(widget)->tileCache) {
        cache->fullRepaint = true;
        gtk_widget_queue_draw(widget);
    }
}

void gtk_xournal_repaint_area(GtkWidget* widget, int x1, int y1, int x2, int y2) {
    g_return_if_fail(widget != nullptr);
    g_return_if_fail(GTK_IS_XOURNAL(widget));

    Range rg(x1, y1, x2, y2);
    if (!rg.isValid()) {
        return;
    }

    GtkXournal* xournal = GTK_XOURNAL(widget);
    if (!xournal->hadjustment || !xournal->vadjustment || !xournal->tileCache) {
        return;
    }
    const double x = gtk_adjustment_get_value(xournal->hadjustment);
    const double y = gtk_adjustment_get_value(xournal->vadjustment);
    const Range visible(x, y, x + gtk_widget_get_width(widget), y + gtk_widget_get_height(widget));

    // Include the antialiased fringe, even if the page's scroll offset is fractional.
    rg.addPadding(2);
    rg = visible.intersect(rg);
    if (rg.empty()) {
        return;
    }

    // Store damage in layout pixel-coordinates so scrolling never invalidates cached overlay tiles.
    const int left = floor_cast<int>(rg.minX);
    const int top = floor_cast<int>(rg.minY);
    const cairo_rectangle_int_t rect{left, top, std::max(1, ceil_cast<int>(rg.maxX) - left),
                                     std::max(1, ceil_cast<int>(rg.maxY) - top)};
    cairo_region_union_rectangle(xournal->tileCache->damage.get(), &rect);
    gtk_widget_queue_draw(widget);
}

static int floorDiv(int a, int b) {
    const int q = a / b;
    const int r = a % b;
    return (r != 0 && ((r < 0) != (b < 0))) ? q - 1 : q;
}

static bool gtk_xournal_paint_overlay_region(GtkXournal* xournal, cairo_t* cr,
                                             const std::vector<std::pair<size_t, xoj::util::Point<int>>>& pages,
                                             const Range& recRange) {
    Settings* settings = xournal->view->getControl()->getSettings();
    Util::cairo_set_source_rgbi(cr, settings->getBackgroundColor());
    cairo_paint(cr);

    Range pageClip = recRange;
    pageClip.addPadding(16);

    const auto& views = xournal->view->getViewPages();
    const double zoom = xournal->view->getZoom();
    bool renderedPage = false;
    for (auto [index, pos]: pages) {
        const auto& pv = views[index];
        const int pw = pv->getDisplayWidth();
        const int ph = pv->getDisplayHeight();
        const Range pageExt = pv->hasOverlayViews() ? pv->getOverlayBoundsInLayout(pos, zoom) :
                                                      Range(pos.x, pos.y, pos.x + pw, pos.y + ph);
        if (pageExt.intersect(pageClip).empty()) {
            continue;
        }

        gtk_xournal_draw_shadow(xournal, cr, pos.x, pos.y, pw, ph, pv->isSelected());

        cairo_save(cr);
        cairo_translate(cr, pos.x, pos.y);
        pv->paintPage(cr, nullptr);
        renderedPage = renderedPage || pv->hasBuffer();
        cairo_restore(cr);
    }
    return renderedPage;
}

static GdkTexture* wrapImageSurfaceAsTexture(cairo_surface_t* image, int w, int h) {
    cairo_surface_flush(image);
    const auto stride = static_cast<gsize>(cairo_image_surface_get_stride(image));
    // Keep the raster alive for GDK. Its pixels are immutable from this point on.
    auto* bytes = g_bytes_new_with_free_func(
            cairo_image_surface_get_data(image), stride * static_cast<gsize>(h),
            [](gpointer data) { cairo_surface_destroy(static_cast<cairo_surface_t*>(data)); }, image);
    auto* texture = gdk_memory_texture_new(w, h, GDK_MEMORY_DEFAULT, bytes, stride);
    g_bytes_unref(bytes);
    return texture;
}

static GdkTexture* rasterizeSingleOverlayTile(cairo_surface_t* recording, int px0, int py0, int pw, int ph,
                                              double surfaceScale) {
    auto* image = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pw, ph);
    auto* cr = cairo_create(image);
    cairo_translate(cr, -static_cast<double>(px0), -static_cast<double>(py0));
    cairo_scale(cr, surfaceScale, surfaceScale);
    cairo_set_source_surface(cr, recording, 0, 0);
    cairo_paint(cr);
    cairo_destroy(cr);
    return wrapImageSurfaceAsTexture(image, pw, ph);
}

static void snapshotTransform2dAffine(GtkSnapshot* snapshot, const xoj::util::Matrix& m) {
    constexpr double kRadToDeg = 180.0 / M_PI;
    const graphene_point_t shift = GRAPHENE_POINT_INIT(static_cast<float>(m.shift.x), static_cast<float>(m.shift.y));
    gtk_snapshot_translate(snapshot, &shift);

    const double sx = std::hypot(m.xx, m.yx);
    if (sx <= 1e-12) {
        gtk_snapshot_scale(snapshot, static_cast<float>(m.xx), static_cast<float>(m.yy));
        return;
    }

    if (m.yx != 0.0 || m.xx < 0.0) {
        gtk_snapshot_rotate(snapshot, static_cast<float>(std::atan2(m.yx, m.xx) * kRadToDeg));
    }

    const double c = m.xx / sx;
    const double s = m.yx / sx;
    const double shearX = c * m.xy + s * m.yy;
    const double sy = -s * m.xy + c * m.yy;
    if (std::abs(sy) > 1e-12 && std::abs(shearX) > 1e-12) {
        GskTransform* skewTf =
                gsk_transform_skew(nullptr, static_cast<float>(std::atan(shearX / sy) * kRadToDeg), 0.f);
        gtk_snapshot_transform(snapshot, skewTf);
        gsk_transform_unref(skewTf);
    }
    if (sx != 1.0 || sy != 1.0) {
        gtk_snapshot_scale(snapshot, static_cast<float>(sx), static_cast<float>(sy));
    }
}

static void gtk_xournal_snapshot(GtkWidget* widget, GtkSnapshot* snapshot) {
    auto* xournal = GTK_XOURNAL(widget);
    const int width = gtk_widget_get_width(widget);
    const int height = gtk_widget_get_height(widget);
    if (width <= 0 || height <= 0 || !xournal->hadjustment || !xournal->vadjustment || !xournal->view ||
        !xournal->layout || !xournal->tileCache) {
        return;
    }

    const int scale = std::max(1, gtk_widget_get_scale_factor(widget));
    double surfaceScale = static_cast<double>(scale);
#if GTK_CHECK_VERSION(4, 12, 0)
    if (auto* native = gtk_widget_get_native(widget)) {
        if (auto* surface = gtk_native_get_surface(native)) {
            if (const double s = gdk_surface_get_scale(surface); s > 0.0) {
                surfaceScale = s;
            }
        }
    }
#endif

    auto* perf = xournal->perf.get();
    if (perf) {
        perf->beginSnapshot(widget, width, height, scale);
    }

    const double scrollX = gtk_adjustment_get_value(xournal->hadjustment);
    const double scrollY = gtk_adjustment_get_value(xournal->vadjustment);
    const double zoom = xournal->view->getZoom();
    const int dpiScale = xournal->view->getDpiScaleFactor();

    auto& cache = *xournal->tileCache;
    auto damage = std::exchange(cache.damage, xoj::util::CairoRegionSPtr{cairo_region_create(), xoj::util::adopt});
    bool fullRepaint = std::exchange(cache.fullRepaint, false);
    const auto* settings = xournal->view->getControl()->getSettings();
    const auto& recolor = settings->getRecolorParameters();

    const GtkXournalTileCache::PaintInputs paintInputs{settings->isShowPageShadow(),
                                                       static_cast<uint32_t>(settings->getBorderColor()),
                                                       static_cast<uint32_t>(settings->getBackgroundColor())};
    if (fullRepaint || !(paintInputs == cache.paintInputs) || cache.surfaceScale != surfaceScale ||
        cache.zoom != zoom || cache.dpiScale != dpiScale) {
        cache.paintInputs = paintInputs;
        cache.surfaceScale = surfaceScale;
        cache.zoom = zoom;
        cache.dpiScale = dpiScale;
        cache.invalidateOverlayTiles();
    }

    Range clip(scrollX, scrollY, scrollX + width, scrollY + height);
    clip.addPadding(16);

    const auto& views = xournal->view->getViewPages();
    std::vector<std::pair<size_t, xoj::util::Point<int>>> pages;
    xournal->layout->forEachEntriesIntersectingRange(
            clip, [&](size_t index, const Range&, xoj::util::Point<int> pos) { pages.emplace_back(index, pos); });

    std::vector<std::pair<size_t, xoj::util::Point<int>>> staticPages;
    std::vector<std::pair<size_t, xoj::util::Point<int>>> overlayPages;
    staticPages.reserve(pages.size());
    for (const auto& entry: pages) {
        if (views[entry.first]->hasOverlayViews()) {
            overlayPages.push_back(entry);
        } else {
            staticPages.push_back(entry);
        }
    }

    CanvasSnapshotStats stats;
    stats.pages = staticPages.size() + overlayPages.size();
    gint64 tileRasterPixels = 0;
    gint64 nonTileRasterPixels = 0;

    if (recolor.recolorizeMainView) {
        graphene_matrix_t colorMatrix;
        graphene_vec4_t colorOffset;
        recolor.recolor.toGrapheneColorMatrix(colorMatrix, colorOffset);
        gtk_snapshot_push_color_matrix(snapshot, &colorMatrix, &colorOffset);
        stats.recolorGpuActive = true;
    }

    const auto viewportBounds = GRAPHENE_RECT_INIT(0, 0, static_cast<float>(width), static_cast<float>(height));
    gtk_snapshot_push_clip(snapshot, &viewportBounds);

    const GdkRGBA bgColor = Util::rgb_to_GdkRGBA(settings->getBackgroundColor());
    gtk_snapshot_append_color(snapshot, &bgColor, &viewportBounds);

    bool renderedPage = false;

    // 1. Static pages without active overlays: pure GPU scene graph with per-page texture tile cache
    for (const auto& [index, pos]: staticPages) {
        const auto& pv = views[index];
        const int pw = pv->getDisplayWidth();
        const int ph = pv->getDisplayHeight();
        const double wx = pos.x - scrollX;
        const double wy = pos.y - scrollY;

        gtk_xournal_draw_page_chrome_nodes(snapshot, settings, wx, wy, pw, ph, pv->isSelected());

        XojPageView::TextureSyncInfo syncInfo;
        if (pv->syncAndCollectTextureTiles(zoom, dpiScale, cache.pageTilesScratch, syncInfo)) {
            if (syncInfo.scaledPreview) {
                pv->rerenderPageForTarget(zoom, dpiScale);
            }
            stats.texturesUpdated += syncInfo.tilesUpdated;
            tileRasterPixels += syncInfo.pixelsCopied;

            const bool exactOneToOne =
                    !syncInfo.scaledPreview && surfaceScale == static_cast<double>(syncInfo.bufferDpiScale);
            for (const auto& t: cache.pageTilesScratch) {
                const double tx = wx + t.x;
                const double ty = wy + t.y;
                if (tx + t.width <= 0.0 || ty + t.height <= 0.0 || tx >= width || ty >= height) {
                    continue;
                }
                const auto tileBounds =
                        GRAPHENE_RECT_INIT(static_cast<float>(tx), static_cast<float>(ty),
                                           static_cast<float>(t.width), static_cast<float>(t.height));
                if (exactOneToOne) {
                    gtk_snapshot_append_texture(snapshot, t.texture, &tileBounds);
                } else {
                    gtk_snapshot_append_scaled_texture(snapshot, t.texture, GSK_SCALING_FILTER_LINEAR, &tileBounds);
                }
                ++stats.staticPageTileNodes;
            }
            if (auto* mc = xournal->view->getMediaAnimationController()) {
                cache.mediaOverlaysScratch.clear();
                mc->collectPageOverlays(pv.get(), cache.mediaOverlaysScratch);
                if (!cache.mediaOverlaysScratch.empty()) {
                    const auto pageClip = GRAPHENE_RECT_INIT(static_cast<float>(wx), static_cast<float>(wy),
                                                             static_cast<float>(pw), static_cast<float>(ph));
                    gtk_snapshot_push_clip(snapshot, &pageClip);
                    const bool fadeOut =
                            xournal->view->getControl()->getToolHandler()->getToolType() == TOOL_PLAY_OBJECT;
                    if (fadeOut) {
                        gtk_snapshot_push_opacity(snapshot, xoj::view::OPACITY_NO_AUDIO);
                    }
                    for (const auto& ov: cache.mediaOverlaysScratch) {
                        if (!ov.texture) {
                            continue;
                        }
                        const int texW = gdk_texture_get_width(ov.texture.get());
                        const int texH = gdk_texture_get_height(ov.texture.get());
                        if (texW <= 0 || texH <= 0) {
                            continue;
                        }
                        gtk_snapshot_save(snapshot);
                        const graphene_point_t origin =
                                GRAPHENE_POINT_INIT(static_cast<float>(wx), static_cast<float>(wy));
                        gtk_snapshot_translate(snapshot, &origin);
                        gtk_snapshot_scale(snapshot, static_cast<float>(zoom), static_cast<float>(zoom));
                        snapshotTransform2dAffine(snapshot, ov.transform);

                        const auto texBounds =
                                GRAPHENE_RECT_INIT(0.f, 0.f, static_cast<float>(texW), static_cast<float>(texH));
                        gtk_snapshot_append_scaled_texture(snapshot, ov.texture.get(), GSK_SCALING_FILTER_LINEAR,
                                                           &texBounds);
                        gtk_snapshot_restore(snapshot);
                        ++stats.animatedMediaOverlayNodes;
                    }
                    if (fadeOut) {
                        gtk_snapshot_pop(snapshot);
                    }
                    gtk_snapshot_pop(snapshot);  // pageClip
                }
            }
            renderedPage = true;
        } else {
            pv->emitLoadingPlaceholderNodes(snapshot, wx, wy, pw, ph, zoom, scale, width, height, nonTileRasterPixels);
        }

        pv->emitHoverNodes(snapshot, wx, wy, zoom, surfaceScale, nonTileRasterPixels);
    }

    // 2. Visible pages with active overlays: layout-space tile cache supporting fractional scales
    if (overlayPages.empty()) {
        cache.invalidateOverlayTiles();
    } else {
        // Detect newly-activated overlays, moved page positions, or underlying page buffer updates
        std::vector<GtkXournalTileCache::ActiveOverlayPage> nextActive;
        nextActive.reserve(overlayPages.size());
        for (const auto& [index, pos]: overlayPages) {
            const auto* pv = views[index].get();
            const uint64_t gen = pv->getBufferGeneration();
            nextActive.push_back({pv, pos, gen});

            auto prevIt = std::find_if(cache.activeOverlayPages.begin(), cache.activeOverlayPages.end(),
                                       [pv](const auto& entry) { return entry.view == pv; });
            if (prevIt == cache.activeOverlayPages.end() || prevIt->pos != pos || prevIt->bufferGeneration != gen) {
                const Range ovRg = pv->getOverlayBoundsInLayout(pos, zoom);
                const cairo_rectangle_int_t ovRect{
                        floor_cast<int>(ovRg.minX), floor_cast<int>(ovRg.minY),
                        std::max(1, ceil_cast<int>(ovRg.maxX) - floor_cast<int>(ovRg.minX)),
                        std::max(1, ceil_cast<int>(ovRg.maxY) - floor_cast<int>(ovRg.minY))};
                cairo_region_union_rectangle(damage.get(), &ovRect);
            }
        }
        cache.activeOverlayPages = std::move(nextActive);

        constexpr int tileSize = GtkXournalTileCache::tileSize;
        const Range viewportRg(scrollX, scrollY, scrollX + width, scrollY + height);
        std::vector<GtkXournalTileCache::TileKey> neededKeys;
        std::unordered_set<GtkXournalTileCache::TileKey, GtkXournalTileCache::TileKeyHash> neededSet;

        for (const auto& [index, pos]: overlayPages) {
            const Range ovRg = views[index]->getOverlayBoundsInLayout(pos, zoom).intersect(viewportRg);
            if (ovRg.empty()) {
                continue;
            }
            const int tx0 = floorDiv(floor_cast<int>(ovRg.minX), tileSize);
            const int ty0 = floorDiv(floor_cast<int>(ovRg.minY), tileSize);
            const int tx1 = floorDiv(std::max(floor_cast<int>(ovRg.minX), ceil_cast<int>(ovRg.maxX) - 1), tileSize);
            const int ty1 = floorDiv(std::max(floor_cast<int>(ovRg.minY), ceil_cast<int>(ovRg.maxY) - 1), tileSize);
            for (int ty = ty0; ty <= ty1; ++ty) {
                for (int tx = tx0; tx <= tx1; ++tx) {
                    const GtkXournalTileCache::TileKey key{tx, ty};
                    if (neededSet.insert(key).second) {
                        neededKeys.push_back(key);
                    }
                }
            }
        }

        // Prune tiles outside active overlay pages / viewport
        for (auto it = cache.overlayTiles.begin(); it != cache.overlayTiles.end();) {
            if (!neededSet.contains(it->first)) {
                it = cache.overlayTiles.erase(it);
            } else {
                ++it;
            }
        }

        struct StaleTile {
            GtkXournalTileCache::TileKey key;
            int px0 = 0;
            int py0 = 0;
            int pw = 0;
            int ph = 0;
            bool missing = false;
        };
        std::vector<StaleTile> staleList;

        for (const auto& key: neededKeys) {
            const int x0 = key.tx * tileSize;
            const int y0 = key.ty * tileSize;
            const int x1 = x0 + tileSize;
            const int y1 = y0 + tileSize;
            const int px0 = static_cast<int>(std::llround(x0 * surfaceScale));
            const int py0 = static_cast<int>(std::llround(y0 * surfaceScale));
            const int px1 = static_cast<int>(std::llround(x1 * surfaceScale));
            const int py1 = static_cast<int>(std::llround(y1 * surfaceScale));

            auto it = cache.overlayTiles.find(key);
            const bool missing = (it == cache.overlayTiles.end() || !it->second);
            const cairo_rectangle_int_t tileLayoutRect{x0, y0, tileSize, tileSize};
            const bool damaged =
                    !missing && (cairo_region_contains_rectangle(damage.get(), &tileLayoutRect) != CAIRO_REGION_OVERLAP_OUT);
            if (missing || damaged) {
                staleList.push_back({key, px0, py0, std::max(1, px1 - px0), std::max(1, py1 - py0), missing});
            }
        }

        if (!staleList.empty()) {
            // Compute exact physical pixel bounds for the replay surface.
            // When all stale tiles already exist in cache, clip strictly to cairo_region_get_extents(damage).
            int dmgPx0 = 0;
            int dmgPy0 = 0;
            int dmgPx1 = 0;
            int dmgPy1 = 0;
            const bool hasDamageExtents = !cairo_region_is_empty(damage.get());
            if (hasDamageExtents) {
                cairo_rectangle_int_t dmgExt{};
                cairo_region_get_extents(damage.get(), &dmgExt);
                dmgPx0 = floor_cast<int>(dmgExt.x * surfaceScale);
                dmgPy0 = floor_cast<int>(dmgExt.y * surfaceScale);
                dmgPx1 = ceil_cast<int>((dmgExt.x + dmgExt.width) * surfaceScale);
                dmgPy1 = ceil_cast<int>((dmgExt.y + dmgExt.height) * surfaceScale);
            }

            Range recRange;
            int flatPx0 = 0;
            int flatPy0 = 0;
            int flatPx1 = 0;
            int flatPy1 = 0;
            bool flatBoundsInit = false;

            for (const auto& item: staleList) {
                int ux0 = item.px0;
                int uy0 = item.py0;
                int ux1 = item.px0 + item.pw;
                int uy1 = item.py0 + item.ph;
                if (staleList.size() > 1 && !item.missing && hasDamageExtents) {
                    ux0 = std::max(ux0, dmgPx0);
                    uy0 = std::max(uy0, dmgPy0);
                    ux1 = std::min(ux1, dmgPx1);
                    uy1 = std::min(uy1, dmgPy1);
                }
                if (ux1 > ux0 && uy1 > uy0) {
                    if (!flatBoundsInit) {
                        flatPx0 = ux0;
                        flatPy0 = uy0;
                        flatPx1 = ux1;
                        flatPy1 = uy1;
                        flatBoundsInit = true;
                    } else {
                        flatPx0 = std::min(flatPx0, ux0);
                        flatPy0 = std::min(flatPy0, uy0);
                        flatPx1 = std::max(flatPx1, ux1);
                        flatPy1 = std::max(flatPy1, uy1);
                    }
                }
            }

            if (flatBoundsInit) {
                recRange = Range(flatPx0 / surfaceScale - 2.0, flatPy0 / surfaceScale - 2.0,
                                 flatPx1 / surfaceScale + 2.0, flatPy1 / surfaceScale + 2.0);
                const cairo_rectangle_t recExtents{recRange.minX, recRange.minY, recRange.getWidth(),
                                                   recRange.getHeight()};
                xoj::util::CairoSurfaceSPtr recording{
                        cairo_recording_surface_create(CAIRO_CONTENT_COLOR_ALPHA, &recExtents), xoj::util::adopt};
                {
                    xoj::util::CairoSPtr cr(cairo_create(recording.get()), xoj::util::adopt);
                    renderedPage = gtk_xournal_paint_overlay_region(xournal, cr.get(), pages, recRange) || renderedPage;
                }

                if (staleList.size() == 1) {
                    const auto& item = staleList.front();
                    cache.overlayTiles[item.key].reset(
                            rasterizeSingleOverlayTile(recording.get(), item.px0, item.py0, item.pw, item.ph,
                                                       surfaceScale),
                            xoj::util::adopt);
                    ++stats.overlayTilesRasterized;
                    ++stats.texturesUpdated;
                    tileRasterPixels += static_cast<gint64>(item.pw) * item.ph;
                } else {
                    const int flatW = flatPx1 - flatPx0;
                    const int flatH = flatPy1 - flatPy0;
                    if (!cache.scratchFlat || cache.scratchW < flatW || cache.scratchH < flatH) {
                        cache.scratchW = flatW;
                        cache.scratchH = flatH;
                        cache.scratchFlat.reset(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, flatW, flatH),
                                                xoj::util::adopt);
                    }
                    {
                        xoj::util::CairoSPtr fcr(cairo_create(cache.scratchFlat.get()), xoj::util::adopt);
                        cairo_rectangle(fcr.get(), 0, 0, flatW, flatH);
                        cairo_clip(fcr.get());
                        cairo_set_operator(fcr.get(), CAIRO_OPERATOR_SOURCE);
                        cairo_translate(fcr.get(), -static_cast<double>(flatPx0), -static_cast<double>(flatPy0));
                        cairo_scale(fcr.get(), surfaceScale, surfaceScale);
                        cairo_set_source_surface(fcr.get(), recording.get(), 0, 0);
                        cairo_paint(fcr.get());
                    }
                    cairo_surface_flush(cache.scratchFlat.get());
                    const int flatStride = cairo_image_surface_get_stride(cache.scratchFlat.get());
                    const uint8_t* flatData = cairo_image_surface_get_data(cache.scratchFlat.get());

                    for (const auto& item: staleList) {
                        const size_t dstStride = static_cast<size_t>(item.pw) * 4U;
                        const size_t totalBytes = dstStride * static_cast<size_t>(item.ph);
                        auto* copy = static_cast<uint8_t*>(g_malloc(totalBytes));

                        auto& slot = cache.overlayTiles[item.key];
                        if (!item.missing && slot) {
                            gdk_texture_download(slot.get(), copy, dstStride);
                        }

                        const int ix0 = std::max(item.px0, flatPx0);
                        const int iy0 = std::max(item.py0, flatPy0);
                        const int ix1 = std::min(item.px0 + item.pw, flatPx1);
                        const int iy1 = std::min(item.py0 + item.ph, flatPy1);
                        if (ix1 > ix0 && iy1 > iy0) {
                            const size_t copyRowBytes = static_cast<size_t>(ix1 - ix0) * 4U;
                            for (int y = iy0; y < iy1; ++y) {
                                std::memcpy(copy + static_cast<size_t>(y - item.py0) * dstStride +
                                                    static_cast<size_t>(ix0 - item.px0) * 4U,
                                            flatData + static_cast<size_t>(y - flatPy0) * flatStride +
                                                    static_cast<size_t>(ix0 - flatPx0) * 4U,
                                            copyRowBytes);
                            }
                        }

                        auto* bytes = g_bytes_new_take(copy, totalBytes);
                        slot.reset(gdk_memory_texture_new(item.pw, item.ph, GDK_MEMORY_DEFAULT, bytes, dstStride),
                                   xoj::util::adopt);
                        g_bytes_unref(bytes);

                        ++stats.overlayTilesRasterized;
                        ++stats.texturesUpdated;
                        tileRasterPixels += static_cast<gint64>(item.pw) * item.ph;
                    }
                }
            }
        }

        for (const auto& key: neededKeys) {
            auto it = cache.overlayTiles.find(key);
            if (it == cache.overlayTiles.end() || !it->second) {
                continue;
            }
            const int x0 = key.tx * tileSize;
            const int y0 = key.ty * tileSize;
            const int px0 = static_cast<int>(std::llround(x0 * surfaceScale));
            const int py0 = static_cast<int>(std::llround(y0 * surfaceScale));
            const int px1 = static_cast<int>(std::llround((x0 + tileSize) * surfaceScale));
            const int py1 = static_cast<int>(std::llround((y0 + tileSize) * surfaceScale));
            const auto tileBounds =
                    GRAPHENE_RECT_INIT(static_cast<float>(px0 / surfaceScale - scrollX),
                                       static_cast<float>(py0 / surfaceScale - scrollY),
                                       static_cast<float>((px1 - px0) / surfaceScale),
                                       static_cast<float>((py1 - py0) / surfaceScale));
            gtk_snapshot_append_texture(snapshot, it->second.get(), &tileBounds);
        }
        stats.overlayTilesCached = cache.overlayTiles.size();
    }

    // 3. EditSelection rendered in its own tightly bounded node on top of page textures & overlay tiles
    if (xournal->selection) {
        Range selRg = xournal->selection->getPaintBoundsInView();
        selRg.addPadding(4.0);
        const Range viewportRg(scrollX, scrollY, scrollX + width, scrollY + height);
        if (const Range visSel = selRg.intersect(viewportRg); !visSel.empty()) {
            const double sx = std::floor(visSel.minX - scrollX);
            const double sy = std::floor(visSel.minY - scrollY);
            const double sw = std::ceil(visSel.maxX - scrollX) - sx;
            const double sh = std::ceil(visSel.maxY - scrollY) - sy;
            const auto selBounds = GRAPHENE_RECT_INIT(static_cast<float>(sx), static_cast<float>(sy),
                                                      static_cast<float>(sw), static_cast<float>(sh));
            auto* cr = gtk_snapshot_append_cairo(snapshot, &selBounds);
            const auto selPos = xournal->selection->getView()->getPixelPosition();
            cairo_translate(cr, selPos.x - scrollX, selPos.y - scrollY);
            xournal->selection->paint(cr, zoom);
            cairo_destroy(cr);
            nonTileRasterPixels +=
                    static_cast<gint64>(std::llround(sw * surfaceScale)) * std::llround(sh * surfaceScale);
        }
    }

    gtk_snapshot_pop(snapshot);  // viewport clip

    if (recolor.recolorizeMainView) {
        gtk_snapshot_pop(snapshot);  // color matrix
    }

    if (renderedPage) {
        xournal->view->getControl()->reportFirstPageRendered();
    }

    stats.rasterPixels = tileRasterPixels + nonTileRasterPixels;
    cache.lastStats = stats;

    GTK_WIDGET_CLASS(gtk_xournal_parent_class)->snapshot(widget, snapshot);

    if (perf) {
        perf->setPages(stats.pages);
        perf->addTiles(stats.texturesUpdated, tileRasterPixels);
        perf->addRasterPixels(nonTileRasterPixels);
        perf->endSnapshot();
    }
}

// Anything that may change how the canvas looks without going through the damage API invalidates the tiles.
static void gtk_xournal_invalidate_tiles(GtkWidget* widget) {
    if (auto* cache = GTK_XOURNAL(widget)->tileCache) {
        cache->invalidate();
    }
}

static void gtk_xournal_unmap(GtkWidget* widget) {
    // Do not keep GPU textures around while the canvas is hidden
    auto* xournal = GTK_XOURNAL(widget);
    gtk_xournal_invalidate_tiles(widget);
    if (xournal->view) {
        for (const auto& pv: xournal->view->getViewPages()) {
            pv->clearTextureCache();
        }
    }
    GTK_WIDGET_CLASS(gtk_xournal_parent_class)->unmap(widget);
}

static void gtk_xournal_css_changed(GtkWidget* widget, GtkCssStyleChange* change) {
    gtk_xournal_invalidate_tiles(widget);
    GTK_WIDGET_CLASS(gtk_xournal_parent_class)->css_changed(widget, change);
}

static void gtk_xournal_system_setting_changed(GtkWidget* widget, GtkSystemSetting setting) {
    gtk_xournal_invalidate_tiles(widget);
    GTK_WIDGET_CLASS(gtk_xournal_parent_class)->system_setting_changed(widget, setting);
}

static void gtk_xournal_dispose(GObject* object) {
    g_return_if_fail(object != nullptr);
    g_return_if_fail(GTK_IS_XOURNAL(object));
    GtkXournal* xournal = GTK_XOURNAL(object);

    while (GtkWidget* child = gtk_widget_get_first_child(GTK_WIDGET(xournal))) {
        gtk_widget_unparent(child);
    }

    if (xournal->vadjustment) {
        g_object_unref(xournal->vadjustment);
        xournal->vadjustment = nullptr;
    }
    if (xournal->hadjustment) {
        g_object_unref(xournal->hadjustment);
        xournal->hadjustment = nullptr;
    }

    delete xournal->selection;
    xournal->selection = nullptr;

    delete xournal->layout;
    xournal->layout = nullptr;

    delete xournal->input;
    xournal->input = nullptr;

    delete xournal->tileCache;
    xournal->tileCache = nullptr;

    xournal->perf.reset();

    xournal->view = nullptr;

    G_OBJECT_CLASS(gtk_xournal_parent_class)->dispose(object);
}

static void gtk_xournal_set_property(GObject* object, guint prop_id, const GValue* value, GParamSpec* pspec) {
    GtkXournal* xournal = GTK_XOURNAL(object);

    switch (prop_id) {
        case PROP_HADJUSTMENT:
            g_set_object(&xournal->hadjustment, GTK_ADJUSTMENT(g_value_get_object(value)));
            break;
        case PROP_VADJUSTMENT:
            g_set_object(&xournal->vadjustment, GTK_ADJUSTMENT(g_value_get_object(value)));
            break;
        case PROP_HSCROLL_POLICY:
            if (xournal->hscroll_policy != g_value_get_enum(value)) {
                xournal->hscroll_policy = static_cast<GtkScrollablePolicy>(g_value_get_enum(value));
                gtk_widget_queue_resize(GTK_WIDGET(xournal));
                g_object_notify_by_pspec(object, pspec);
            }
            break;
        case PROP_VSCROLL_POLICY:
            if (xournal->vscroll_policy != g_value_get_enum(value)) {
                xournal->vscroll_policy = static_cast<GtkScrollablePolicy>(g_value_get_enum(value));
                gtk_widget_queue_resize(GTK_WIDGET(xournal));
                g_object_notify_by_pspec(object, pspec);
            }
            break;
        default:
            G_OBJECT_WARN_INVALID_PROPERTY_ID(object, prop_id, pspec);
            break;
    }
}
static void gtk_xournal_get_property(GObject* object, guint prop_id, GValue* value, GParamSpec* pspec) {
    GtkXournal* xournal = GTK_XOURNAL(object);

    switch (prop_id) {
        case PROP_HADJUSTMENT:
            g_value_set_object(value, xournal->hadjustment);
            break;
        case PROP_VADJUSTMENT:
            g_value_set_object(value, xournal->vadjustment);
            break;
        case PROP_HSCROLL_POLICY:
            g_value_set_enum(value, xournal->hscroll_policy);
            break;
        case PROP_VSCROLL_POLICY:
            g_value_set_enum(value, xournal->vscroll_policy);
            break;
        default:
            G_OBJECT_WARN_INVALID_PROPERTY_ID(object, prop_id, pspec);
            break;
    }
}
