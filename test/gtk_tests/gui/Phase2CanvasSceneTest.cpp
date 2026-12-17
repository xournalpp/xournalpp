#include <algorithm>
#include <cmath>
#include <cstdint>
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
#include "control/settings/RecolorParameters.h"
#include "control/settings/Settings.h"
#include "control/zoom/ZoomControl.h"
#include "gui/GladeSearchpath.h"
#include "gui/Layout.h"
#include "gui/MainWindow.h"
#include "gui/PageView.h"
#include "gui/XournalView.h"
#include "gui/inputdevices/PositionInputData.h"
#include "gui/scroll/ScrollHandling.h"
#include "gui/widgets/XournalWidget.h"
#include "model/Document.h"
#include "model/XojPage.h"
#include "util/Color.h"
#include "util/raii/CairoWrappers.h"

#include "filesystem.h"

namespace {

struct RenderedImage {
    xoj::util::CairoSurfaceSPtr surf;
    int width = 0;
    int height = 0;

    uint32_t pixel(int x, int y) const {
        const auto* row = reinterpret_cast<const uint32_t*>(cairo_image_surface_get_data(surf.get()) +
                                                            y * cairo_image_surface_get_stride(surf.get()));
        return row[x];
    }

    ColorU8 rgb(int x, int y) const {
        const uint32_t px = pixel(x, y);
        return ColorU8{static_cast<uint8_t>((px >> 16) & 0xffU), static_cast<uint8_t>((px >> 8) & 0xffU),
                       static_cast<uint8_t>(px & 0xffU)};
    }
};

class Phase2CanvasSceneTest: public ::testing::Test {
protected:
    void SetUp() override {
        if (!gtk_init_check()) {
            GTEST_SKIP() << "Requires a GTK display";
        }
        adw_init();
        paths.addSearchDirectory(fs::path(PROJECT_BINARY_DIR) / "ui");
        paths.addSearchDirectory(fs::path(PROJECT_SOURCE_DIR) / "ui");
        static int appCounter = 0;
        const std::string appId = "com.github.xournalpp.Phase2CanvasSceneTest.t" + std::to_string(++appCounter);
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
        settings->setShowPageShadow(true);
        window = std::make_unique<MainWindow>(&paths, control.get(), app);
        control->initWindow(window.get(), true);
        window->populate(&paths);
        control->openFileWithoutSavingTheCurrentDocument({}, false, -1, [](bool) {});
        ASSERT_TRUE(control->getCurrentPage());
        window->show(nullptr);
        pump(150);
        control->getScheduler()->start();
    }

    void TearDown() override {
        if (control) {
            control->clearSelection();
            control->getScheduler()->stop();
            pump(0);
        }
        if (window) {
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

    RenderedImage renderCanvas(int scale = 0) const {
        GtkWidget* w = canvas();
        if (scale <= 0) {
            scale = std::max(1, gtk_widget_get_scale_factor(w));
        }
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
        return {xoj::util::CairoSurfaceSPtr(s, xoj::util::adopt), width * scale, height * scale};
    }

    GladeSearchpath paths;
    GtkApplication* app = nullptr;
    std::unique_ptr<Control> control;
    std::unique_ptr<MainWindow> window;
};

TEST_F(Phase2CanvasSceneTest, SteadyScrollProducesZeroRasterPixelsAndZeroTileUpdates) {
    control->insertNewPage(1);
    control->getZoomControl()->setZoom(1.0);
    pump(200);

    auto* xv = window->getXournal();
    for (size_t i = 0; i < 2; ++i) {
        if (auto* pv = xv->getViewFor(i)) {
            pv->rerenderPage();
        }
    }
    pump(400);

    // First snapshot populates per-page GPU texture tiles.
    (void)renderCanvas();
    const auto initialStats = gtk_xournal_get_last_snapshot_stats(canvas());
    EXPECT_GT(initialStats.pages, 0U);
    EXPECT_GT(initialStats.staticPageTileNodes, 0U);

    // Subsequent snapshot with no changes must be completely zero-copy / zero-raster.
    (void)renderCanvas();
    const auto idleStats = gtk_xournal_get_last_snapshot_stats(canvas());
    EXPECT_EQ(idleStats.rasterPixels, 0);
    EXPECT_EQ(idleStats.texturesUpdated, 0U);
    EXPECT_EQ(idleStats.overlayTilesCached, 0U);

    // Steady scrolling must reuse cached page GPU textures with 0 CPU raster pixels.
    auto* layout = xv->getLayout();
    for (double dy: {24.0, 48.0, 96.0}) {
        layout->scrollRelative(0.0, dy);
        pump(20);
        (void)renderCanvas();
        const auto scrollStats = gtk_xournal_get_last_snapshot_stats(canvas());
        EXPECT_GT(scrollStats.staticPageTileNodes, 0U);
        EXPECT_EQ(scrollStats.rasterPixels, 0);
        EXPECT_EQ(scrollStats.texturesUpdated, 0U);
        EXPECT_EQ(scrollStats.overlayTilesCached, 0U);
    }
}

TEST_F(Phase2CanvasSceneTest, ZoomPreviewScalesCachedGpuTexturesWithoutFullRasterization) {
    control->getZoomControl()->setZoom(1.0);
    pump(200);
    auto* xv = window->getXournal();
    auto* pv = xv->getViewFor(0);
    ASSERT_NE(pv, nullptr);
    pv->rerenderPage();
    pump(400);
    ASSERT_TRUE(pv->hasBuffer());

    // Populate GPU textures at zoom = 1.0.
    (void)renderCanvas();
    const auto baseStats = gtk_xournal_get_last_snapshot_stats(canvas());
    EXPECT_GT(baseStats.staticPageTileNodes, 0U);

    // Immediately zoom and snapshot before the asynchronous RenderJob finishes: must scale GPU textures directly.
    control->getZoomControl()->setZoom(1.35);
    (void)renderCanvas();
    const auto previewStats = gtk_xournal_get_last_snapshot_stats(canvas());
    EXPECT_GT(previewStats.staticPageTileNodes, 0U);
    EXPECT_EQ(previewStats.rasterPixels, 0);
    EXPECT_EQ(previewStats.texturesUpdated, 0U);

    // Once RenderJob completes at 1.35, textures sync cleanly and subsequent scroll frames return to 0 rasterPixels.
    pump(450);
    (void)renderCanvas();
    xv->getLayout()->scrollRelative(0.0, 30.0);
    (void)renderCanvas();
    const auto settledStats = gtk_xournal_get_last_snapshot_stats(canvas());
    EXPECT_EQ(settledStats.rasterPixels, 0);
    EXPECT_EQ(settledStats.texturesUpdated, 0U);
}

TEST_F(Phase2CanvasSceneTest, RecolorMainViewUsesGpuColorMatrixWithoutDisablingCache) {
    control->getZoomControl()->setZoom(1.0);
    pump(200);
    auto* xv = window->getXournal();
    auto* pv = xv->getViewFor(0);
    ASSERT_NE(pv, nullptr);
    pv->rerenderPage();
    pump(400);
    ASSERT_TRUE(pv->hasBuffer());

    // Warm up page GPU textures without recolor.
    const RenderedImage preImg = renderCanvas(1);
    const auto preStats = gtk_xournal_get_last_snapshot_stats(canvas());
    EXPECT_GT(preStats.staticPageTileNodes, 0U);
    EXPECT_FALSE(preStats.recolorGpuActive);

    auto* scroll = xv->getScrollHandling();
    const int sx = static_cast<int>(std::round(gtk_adjustment_get_value(scroll->getHorizontal())));
    const int sy = static_cast<int>(std::round(gtk_adjustment_get_value(scroll->getVertical())));
    const auto pos = pv->getPixelPosition();
    const int px = pos.x - sx + pv->getDisplayWidth() / 2;
    const int py = pos.y - sy + pv->getDisplayHeight() / 2;
    const ColorU8 prePage = preImg.rgb(px, py);
    const ColorU8 preBg = preImg.rgb(1, 1);

    // Enable dark-inverted recoloring on main view.
    RecolorParameters params;
    params.recolorizeMainView = true;
    params.recolor = Recolor(ColorU8{0x1e, 0x1e, 0x2e}, ColorU8{0xe6, 0xe6, 0xee});
    control->getSettings()->setRecolorParameters(RecolorParameters(params));

    const RenderedImage img = renderCanvas(1);
    const auto recolorStats = gtk_xournal_get_last_snapshot_stats(canvas());
    EXPECT_TRUE(recolorStats.recolorGpuActive);
    EXPECT_GT(recolorStats.staticPageTileNodes, 0U);
    EXPECT_EQ(recolorStats.rasterPixels, 0);
    EXPECT_EQ(recolorStats.texturesUpdated, 0U);

    // Verify rendered pixel colors match the dark-inverted Recolor transform.
    ASSERT_GE(px, 0);
    ASSERT_GE(py, 0);
    ASSERT_LT(px, img.width);
    ASSERT_LT(py, img.height);

    const ColorU8 expectedPage = params.recolor.convertColor(prePage);
    const ColorU8 actualPage = img.rgb(px, py);
    EXPECT_LE(std::abs(static_cast<int>(actualPage.red) - static_cast<int>(expectedPage.red)), 2)
            << "actual=" << int(actualPage.red) << "," << int(actualPage.green) << "," << int(actualPage.blue)
            << " expected=" << int(expectedPage.red) << "," << int(expectedPage.green) << "," << int(expectedPage.blue)
            << " prePage=" << int(prePage.red) << "," << int(prePage.green) << "," << int(prePage.blue);
    EXPECT_LE(std::abs(static_cast<int>(actualPage.green) - static_cast<int>(expectedPage.green)), 2);
    EXPECT_LE(std::abs(static_cast<int>(actualPage.blue) - static_cast<int>(expectedPage.blue)), 2);

    const ColorU8 expectedBg = params.recolor.convertColor(preBg);
    const ColorU8 actualBg = img.rgb(1, 1);
    EXPECT_LE(std::abs(static_cast<int>(actualBg.red) - static_cast<int>(expectedBg.red)), 2);
    EXPECT_LE(std::abs(static_cast<int>(actualBg.green) - static_cast<int>(expectedBg.green)), 2);
    EXPECT_LE(std::abs(static_cast<int>(actualBg.blue) - static_cast<int>(expectedBg.blue)), 2);
}

TEST_F(Phase2CanvasSceneTest, PageBorderSelectionAndDeselectionRepaintViaAreaDamage) {
    control->insertNewPage(1);
    control->getSettings()->setBorderColor(Color{0xff0000U});
    control->getSettings()->setShowPageShadow(false);
    control->getZoomControl()->setZoom(0.35);
    pump(200);

    auto* xv = window->getXournal();
    auto* pv0 = xv->getViewFor(0);
    auto* pv1 = xv->getViewFor(1);
    ASSERT_NE(pv0, nullptr);
    ASSERT_NE(pv1, nullptr);
    pv0->rerenderPage();
    pv1->rerenderPage();
    pump(450);

    auto* scroll = xv->getScrollHandling();
    gtk_adjustment_set_value(scroll->getHorizontal(), 0.0);
    gtk_adjustment_set_value(scroll->getVertical(), 0.0);
    pump(50);

    control->firePageSelected(0);
    pump(50);
    const RenderedImage imgSel0 = renderCanvas(1);
    const auto p0 = pv0->getPixelPosition();
    const auto p1 = pv1->getPixelPosition();
    ASSERT_LT(p1.y + 10, imgSel0.height);

    const ColorU8 border0 = imgSel0.rgb(p0.x - 1, p0.y + 10);
    const ColorU8 border1Before = imgSel0.rgb(p1.x - 1, p1.y + 10);
    EXPECT_GT(border0.red, 220);
    EXPECT_LT(border0.green, 30);
    EXPECT_EQ(border1Before, ColorU8{control->getSettings()->getBackgroundColor()});

    // Switch selection to page 1: must repaint both borders via area damage without re-rasterizing pages.
    control->firePageSelected(1);
    pump(50);
    const RenderedImage imgSel1 = renderCanvas(1);
    const auto selStats = gtk_xournal_get_last_snapshot_stats(canvas());
    EXPECT_EQ(selStats.rasterPixels, 0);
    EXPECT_EQ(selStats.texturesUpdated, 0U);

    const ColorU8 border0After = imgSel1.rgb(p0.x - 1, p0.y + 10);
    const ColorU8 border1After = imgSel1.rgb(p1.x - 1, p1.y + 10);
    EXPECT_EQ(border0After, ColorU8{control->getSettings()->getBackgroundColor()});
    EXPECT_GT(border1After.red, 220);
    EXPECT_LT(border1After.green, 30);
}

TEST_F(Phase2CanvasSceneTest, ActiveOverlayUsesLayoutSpaceTilesAndClipsMultiTileDamage) {
    control->getZoomControl()->setZoom(1.0);
    pump(200);
    auto* xv = window->getXournal();
    auto* pv = xv->getViewFor(0);
    ASSERT_NE(pv, nullptr);
    pv->rerenderPage();
    pump(400);

    // Start a TextEditor overlay on page 0.
    control->selectTool(TOOL_TEXT);
    auto* pointer = gdk_seat_get_pointer(gdk_display_get_default_seat(gtk_widget_get_display(canvas())));
    PositionInputData pos{};
    pos.deviceId = DeviceId(pointer);
    pos.x = 120.0;
    pos.y = 120.0;
    pos.timestamp = 1000;
    pv->onButtonPressEvent(pos);
    pv->onButtonReleaseEvent(pos);
    ASSERT_TRUE(pv->hasOverlayViews());

    (void)renderCanvas(1);
    const auto firstOvStats = gtk_xournal_get_last_snapshot_stats(canvas());
    EXPECT_GT(firstOvStats.overlayTilesCached, 0U);
    EXPECT_GT(firstOvStats.overlayTilesRasterized, 0U);

    // Scroll slightly without damaging the overlay: existing layout-space tiles must be reused.
    xv->getLayout()->scrollRelative(0.0, 12.0);
    (void)renderCanvas(1);
    const auto scrollOvStats = gtk_xournal_get_last_snapshot_stats(canvas());
    EXPECT_GT(scrollOvStats.overlayTilesCached, 0U);
    EXPECT_LT(scrollOvStats.overlayTilesRasterized, scrollOvStats.overlayTilesCached);

    // Damage an 8x8 area straddling a 128px layout tile boundary (staleTiles > 1) and verify bounded update.
    gtk_xournal_repaint_area(canvas(), 252, 252, 260, 260);
    (void)renderCanvas(1);
    const auto dmgOvStats = gtk_xournal_get_last_snapshot_stats(canvas());
    EXPECT_GE(dmgOvStats.overlayTilesRasterized, 2U);
    EXPECT_LT(dmgOvStats.overlayTilesRasterized, dmgOvStats.overlayTilesCached);

    pv->endText();
    pump(50);
    (void)renderCanvas(1);
    const auto afterEndStats = gtk_xournal_get_last_snapshot_stats(canvas());
    EXPECT_EQ(afterEndStats.overlayTilesCached, 0U);
}

}  // namespace
