/*
 * Xournal++
 *
 * Rendering-quality regression test for the GTK4 canvas (GtkXournal snapshot).
 *
 * Draws pen (with pressure) and highlighter strokes through the real input path of a XojPageView, renders the
 * GtkXournal widget's snapshot with a GSK renderer at the widget's real scale factor (both while the stroke is being
 * drawn, i.e. the overlay/mask path, and after it was committed, i.e. the page-buffer path) and compares the result
 * with a reference rendering made the way the GTK3 version drew pages: cairo directly onto an image surface with the
 * device scale set.
 *
 * Needs a display (it creates the main window); it is skipped otherwise. Run it with GDK_BACKEND=x11 GDK_SCALE=2
 * (e.g. under a nested compositor) to exercise HiDPI. If XOJ_RENDER_EVIDENCE_DIR is set, PNGs are written there.
 *
 * @license GNU GPLv2 or later
 */

#include <cmath>
#include <cstdlib>
#include <memory>
#include <string>

#include <adwaita.h>
#include <cairo.h>
#include <config-test.h>
#include <gtest/gtest.h>
#include <gtk/gtk.h>

#include "control/Control.h"
#include "control/ToolEnums.h"
#include "control/jobs/XournalScheduler.h"
#include "control/settings/Settings.h"
#include "control/zoom/ZoomControl.h"
#include "gui/GladeSearchpath.h"
#include "gui/MainWindow.h"
#include "gui/PageView.h"
#include "gui/XournalView.h"
#include "gui/inputdevices/PositionInputData.h"
#include "gui/scroll/ScrollHandling.h"
#include "model/Document.h"
#include "model/Point.h"
#include "model/XojPage.h"
#include "view/DocumentView.h"

#include "filesystem.h"

namespace {

struct Image {
    cairo_surface_t* surf = nullptr;
    Image() = default;
    explicit Image(cairo_surface_t* s): surf(s) {}
    Image(const Image&) = delete;
    Image(Image&& o) noexcept: surf(std::exchange(o.surf, nullptr)) {}
    Image& operator=(Image&& o) noexcept {
        std::swap(surf, o.surf);
        return *this;
    }
    ~Image() {
        if (surf) {
            cairo_surface_destroy(surf);
        }
    }
    int w() const { return cairo_image_surface_get_width(surf); }
    int h() const { return cairo_image_surface_get_height(surf); }
    const uint32_t* row(int y) const {
        return reinterpret_cast<const uint32_t*>(cairo_image_surface_get_data(surf) +
                                                 y * cairo_image_surface_get_stride(surf));
    }
    void save(const std::string& name) const {
        if (const char* dir = std::getenv("XOJ_RENDER_EVIDENCE_DIR")) {
            cairo_surface_write_to_png(surf, (std::string(dir) + "/" + name + ".png").c_str());
        }
    }
};

/// Crop (in device pixels) of an image
Image crop(const Image& src, int x, int y, int w, int h) {
    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    cairo_t* cr = cairo_create(s);
    cairo_set_source_surface(cr, src.surf, -x, -y);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_flush(s);
    return Image(s);
}

/// Nearest-neighbour upscale of a 1x image to emulate "rendered at low resolution, then scaled up by the compositor"
Image upscaleNearest(const Image& src, int factor) {
    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, src.w() * factor, src.h() * factor);
    cairo_t* cr = cairo_create(s);
    cairo_scale(cr, factor, factor);
    cairo_set_source_surface(cr, src.surf, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_flush(s);
    return Image(s);
}

struct Diff {
    double mean = 0;   ///< mean absolute channel difference over the pixels that are not white in either image
    int max = 0;       ///< max absolute channel difference
    size_t inked = 0;  ///< number of pixels that are not white in either image
};

Diff diff(const Image& a, const Image& b) {
    Diff d;
    const int w = std::min(a.w(), b.w());
    const int h = std::min(a.h(), b.h());
    double sum = 0;
    for (int y = 0; y < h; y++) {
        const uint32_t* ra = a.row(y);
        const uint32_t* rb = b.row(y);
        for (int x = 0; x < w; x++) {
            if (ra[x] == 0xffffffffU && rb[x] == 0xffffffffU) {
                continue;
            }
            d.inked++;
            for (int c = 0; c < 32; c += 8) {
                const int v = std::abs(static_cast<int>((ra[x] >> c) & 0xff) - static_cast<int>((rb[x] >> c) & 0xff));
                sum += v;
                d.max = std::max(d.max, v);
            }
        }
    }
    d.mean = d.inked ? sum / (4.0 * static_cast<double>(d.inked)) : 0.0;
    return d;
}

class CanvasHiDpiRenderingTest: public ::testing::TestWithParam<double> {
protected:
    void SetUp() override {
        if (!gtk_init_check()) {
            GTEST_SKIP() << "Requires a GTK display";
        }
        adw_init();
        paths.addSearchDirectory(fs::path(PROJECT_BINARY_DIR) / "ui");
        paths.addSearchDirectory(fs::path(PROJECT_SOURCE_DIR) / "ui");
        static int appCounter = 0;
        const std::string appId = "com.github.xournalpp.CanvasHiDpiRenderingTest.t" + std::to_string(++appCounter);
        app = gtk_application_new(appId.c_str(), G_APPLICATION_NON_UNIQUE);
        GError* regErr = nullptr;
        ASSERT_TRUE(g_application_register(G_APPLICATION(app), nullptr, &regErr))
                << (regErr ? regErr->message : "unknown error");
        control = std::make_unique<Control>(G_APPLICATION(app), &paths);
        auto* settings = control->getSettings();
        settings->setAutosaveEnabled(false);
        settings->setDrawDirModsEnabled(false);
        settings->setSnapGrid(false);
        settings->setSnapRotation(false);
        settings->setStrokeFilterEnabled(false);
        settings->setPressureSensitivity(true);
        window = std::make_unique<MainWindow>(&paths, control.get(), app);
        control->initWindow(window.get(), true);
        window->populate(&paths);
        control->openFileWithoutSavingTheCurrentDocument({}, false, -1, [](bool) {});
        page = control->getCurrentPage();
        ASSERT_TRUE(page);
        window->show(nullptr);
        pump(200);
        control->getScheduler()->start();
    }

    void TearDown() override {
        if (control) {
            control->clearSelection();
            control->getScheduler()->stop();
            pump(0);
        }
        if (window) {
            // Let the canvas lose focus while XournalView/InputContext are still alive: the focus "leave" handler
            // installed by InputContext is otherwise emitted on a dangling pointer while the window is destroyed.
            gtk_window_set_focus(GTK_WINDOW(window->getWindow()), nullptr);
            gtk_widget_set_visible(window->getWindow(), false);
            pump(50);
        }
        window.reset();
        pump(0);
        control.reset();
        if (app) {
            g_object_unref(app);
            app = nullptr;
        }
        pump(0);
    }

    /// Iterate the main loop for (at least) the given time, giving render jobs time to complete
    static void pump(int ms) {
        const gint64 end = g_get_monotonic_time() + ms * 1000;
        do {
            while (g_main_context_iteration(nullptr, false)) {}
            if (ms) {
                g_usleep(5000);
            }
        } while (g_get_monotonic_time() < end);
    }

    GtkWidget* canvas() const { return window->getXournal()->getWidget(); }

    /// Render the canvas widget exactly as GTK would on screen: snapshot -> render node -> GSK renderer at scale s
    Image renderCanvas(int scale) const {
        GtkWidget* w = canvas();
        const int width = gtk_widget_get_width(w);
        const int height = gtk_widget_get_height(w);
        GtkSnapshot* snapshot = gtk_snapshot_new();
        gtk_snapshot_scale(snapshot, static_cast<float>(scale), static_cast<float>(scale));
        GTK_WIDGET_GET_CLASS(w)->snapshot(w, snapshot);
        GskRenderNode* node = gtk_snapshot_free_to_node(snapshot);

        GskRenderer* renderer = gsk_cairo_renderer_new();
        EXPECT_TRUE(gsk_renderer_realize_for_display(renderer, gtk_widget_get_display(w), nullptr));
        graphene_rect_t viewport =
                GRAPHENE_RECT_INIT(0.f, 0.f, static_cast<float>(width * scale), static_cast<float>(height * scale));
        GdkTexture* texture = gsk_renderer_render_texture(renderer, node, &viewport);
        cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width * scale, height * scale);
        gdk_texture_download(texture, cairo_image_surface_get_data(s),
                             static_cast<gsize>(cairo_image_surface_get_stride(s)));
        cairo_surface_mark_dirty(s);
        g_object_unref(texture);
        gsk_render_node_unref(node);
        gsk_renderer_unrealize(renderer);
        g_object_unref(renderer);
        return Image(s);
    }

    /// GTK3-equivalent reference: render the page with cairo directly onto an image surface with device scale s
    Image renderReference(int scale, double zoom, int pw, int ph) const {
        cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pw * scale, ph * scale);
        cairo_surface_set_device_scale(s, scale, scale);
        cairo_t* cr = cairo_create(s);
        cairo_scale(cr, zoom, zoom);
        DocumentView view;
        {
            std::shared_lock<Document> lock(*control->getDocument());
            view.drawPage(page, cr, false);
        }
        cairo_destroy(cr);
        cairo_surface_flush(s);
        cairo_surface_set_device_scale(s, 1, 1);
        return Image(s);
    }

    /// Feed a stroke through the page view input path; renders the canvas regularly while drawing (the way frames
    /// are produced while the user draws) and returns the last frame rendered before the stroke is released.
    template <class Fn>
    Image drawStroke(XojPageView* pv, double zoom, int scale, int nPts, Fn&& pointAt) {
        auto* pointer = gdk_seat_get_pointer(gdk_display_get_default_seat(gtk_widget_get_display(canvas())));
        PositionInputData pos{};
        pos.deviceId = DeviceId(pointer);
        pos.state = GdkModifierType(0);
        pos.timestamp = 1000;
        auto set = [&](int i) {
            auto [x, y, p] = pointAt(i);
            pos.x = x * zoom;
            pos.y = y * zoom;
            pos.pressure = p;
            pos.timestamp += 8;
        };
        set(0);
        pv->onButtonPressEvent(pos);
        Image lastFrame;
        for (int i = 1; i < nPts; i++) {
            set(i);
            pv->onMotionNotifyEvent(pos);
            if (i % 6 == 0 || i == nPts - 1) {
                lastFrame = renderCanvas(scale);  // flushes the overlay's point buffer onto its mask, like a frame
            }
        }
        pv->onButtonReleaseEvent(pos);
        return lastFrame;
    }

    GladeSearchpath paths;
    GtkApplication* app = nullptr;
    std::unique_ptr<Control> control;
    std::unique_ptr<MainWindow> window;
    PageRef page;
};

TEST_P(CanvasHiDpiRenderingTest, strokesAreRenderedAtDeviceResolutionWhileDrawingAndAfterCommit) {
    const double zoom = GetParam();
    control->getZoomControl()->setZoom(zoom);
    pump(300);
    auto* xv = window->getXournal();
    auto* pv = xv->getViewFor(0);
    ASSERT_NE(pv, nullptr);
    pv->rerenderPage();
    pump(400);
    // Regression check: the page shown right after start-up/zoom must be flagged visible (Layout::updateVisibility)
    EXPECT_TRUE(pv->isVisible());

    const int scale = gtk_widget_get_scale_factor(canvas());
    const std::string tag =
            "z" + std::to_string(static_cast<int>(std::lround(zoom * 100))) + "_s" + std::to_string(scale);
    RecordProperty("scale", scale);

    auto* scroll = xv->getScrollHandling();
    // Match the whole-pixel origin of the reference crop after zoom centers the new viewport.
    for (auto* adjustment: {scroll->getHorizontal(), scroll->getVertical()}) {
        gtk_adjustment_set_value(adjustment, std::round(gtk_adjustment_get_value(adjustment)));
    }
    pump(150);
    const auto layoutPos = pv->getPixelPosition();
    const int px = layoutPos.x - static_cast<int>(gtk_adjustment_get_value(scroll->getHorizontal()));
    const int py = layoutPos.y - static_cast<int>(gtk_adjustment_get_value(scroll->getVertical()));
    // Only compare the part of the page visible in the canvas, 2px away from the page border (shadow/selection frame)
    const int pw = std::min(pv->getDisplayWidth(), gtk_widget_get_width(canvas()) - px) - 4;
    const int ph = std::min(pv->getDisplayHeight(), gtk_widget_get_height(canvas()) - py) - 4;
    ASSERT_GT(pw, 100);
    ASSERT_GT(ph, 100);

    auto pageCrop = [&](const Image& canvasImg) {
        return crop(canvasImg, (px + 2) * scale, (py + 2) * scale, pw * scale, ph * scale);
    };
    auto refCrop = [&](int s) {
        Image full = renderReference(s, zoom, pv->getDisplayWidth(), pv->getDisplayHeight());
        return crop(full, 2 * s, 2 * s, pw * s, ph * s);
    };

    const double visW = (pw - 20) / zoom;
    const double visH = (ph - 20) / zoom;

    struct Case {
        const char* name;
        ToolType tool;
    };
    for (Case c: {Case{"pen", TOOL_PEN}, Case{"highlighter", TOOL_HIGHLIGHTER}}) {
        SCOPED_TRACE(c.name);
        control->selectTool(c.tool);
        // Wait for the asynchronous page rendering (RenderJob) to catch up with the zoom/previous strokes, so that the
        // frames below only measure the drawing paths and not a pending re-render.
        for (int i = 0; i < 100 && diff(pageCrop(renderCanvas(scale)), refCrop(scale)).max > 2; i++) {
            pump(30);
        }
        // The page is on screen, so it must be flagged visible, otherwise in-progress strokes are not drawn at all
        ASSERT_TRUE(pv->isVisible());
        ASSERT_TRUE(pv->getVisiblePart().isValid());
        const bool pen = c.tool == TOOL_PEN;
        const double cy = pen ? visH * 0.3 : visH * 0.65;
        Image drawing = drawStroke(pv, zoom, scale, 160, [&](int i) {
            const double t = i / 159.0;
            const double x = 10 + t * (visW - 20);
            const double y = cy + visH * 0.18 * std::sin(t * 9.0) + t * 7.0;
            const double p = pen ? 0.25 + 0.75 * std::fabs(std::sin(t * 5.0)) : Point::NO_PRESSURE;
            return std::tuple{x, y, p};
        });
        pump(400);
        // Exercise the same bounded repaint path after the page buffer has been updated.
        pv->repaintPage();
        Image committed = renderCanvas(scale);

        Image ref = refCrop(scale);
        Image drawingCrop = pageCrop(drawing);
        Image committedCrop = pageCrop(committed);
        ref.save(tag + "_" + c.name + "_reference");
        drawingCrop.save(tag + "_" + c.name + "_while_drawing");
        committedCrop.save(tag + "_" + c.name + "_committed");

        // After commit: the page buffer must be exactly the GTK3-style rendering
        Diff dc = diff(committedCrop, ref);
        EXPECT_GT(dc.inked, 100U);
        EXPECT_LE(dc.max, 2) << "committed stroke differs from reference: mean=" << dc.mean;

        // While drawing: the overlay/mask path; the stroke is drawn segment by segment, so allow tiny AA differences
        // in the segment joints, but nothing like a resolution loss.
        Diff dd = diff(drawingCrop, ref);
        EXPECT_LT(dd.mean, 6.0) << "in-progress stroke differs from reference (max " << dd.max << ")";

        if (scale > 1) {
            // Sanity check that the comparison above is able to detect a low-resolution rendering
            Image lowRes = upscaleNearest(refCrop(1), scale);
            lowRes.save(tag + "_" + c.name + "_lowres_upscaled");
            Diff dl = diff(lowRes, ref);
            EXPECT_GT(dl.mean, 2.0 * std::max(dd.mean, dc.mean) + 1.0)
                    << "low-res mean " << dl.mean << " vs drawing " << dd.mean << " committed " << dc.mean;
            std::cout << tag << " " << c.name << ": committed mean " << dc.mean << " max " << dc.max
                      << " | while-drawing mean " << dd.mean << " max " << dd.max << " | 1x-upscaled mean " << dl.mean
                      << std::endl;
        } else {
            std::cout << tag << " " << c.name << ": committed mean " << dc.mean << " max " << dc.max
                      << " | while-drawing mean " << dd.mean << " max " << dd.max << std::endl;
        }
    }
}

INSTANTIATE_TEST_SUITE_P(Zooms, CanvasHiDpiRenderingTest, ::testing::Values(1.0, 1.37, 0.6));

}  // namespace
