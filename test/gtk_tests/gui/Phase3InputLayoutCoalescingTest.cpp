#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include <adwaita.h>
#include <cairo.h>
#include <config-test.h>
#include <gtest/gtest.h>
#include <gtk/gtk.h>

#include "control/Control.h"
#include "control/ScrollHandler.h"
#include "control/ToolEnums.h"
#include "control/ToolHandler.h"
#include "control/jobs/XournalScheduler.h"
#include "control/settings/Settings.h"
#include "control/settings/SettingsEnums.h"
#include "control/tools/EditSelection.h"
#include "control/zoom/ZoomControl.h"
#include "control/zoom/ZoomListener.h"
#include "gui/GladeSearchpath.h"
#include "gui/Layout.h"
#include "gui/MainWindow.h"
#include "gui/PageView.h"
#include "gui/XournalView.h"
#include "gui/inputdevices/DeviceId.h"
#include "gui/inputdevices/InputContext.h"
#include "gui/inputdevices/InputEvents.h"
#include "gui/scroll/ScrollHandling.h"
#include "gui/widgets/XournalWidget.h"
#include "model/Document.h"
#include "model/Layer.h"
#include "model/Point.h"
#include "model/Stroke.h"
#include "model/XojPage.h"

#include "filesystem.h"

namespace {

class CountingZoomListener: public ZoomListener {
public:
    void zoomChanged() override { ++calls; }
    int calls = 0;
};

class Phase3InputLayoutCoalescingTest: public ::testing::Test {
protected:
    void SetUp() override {
        if (!gtk_init_check()) {
            GTEST_SKIP() << "Requires a GTK display";
        }
        adw_init();
        paths.addSearchDirectory(fs::path(PROJECT_BINARY_DIR) / "ui");
        paths.addSearchDirectory(fs::path(PROJECT_SOURCE_DIR) / "ui");
        static int appCounter = 0;
        const std::string appId = "com.github.xournalpp.Phase3Test.t" + std::to_string(++appCounter);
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
        window = std::make_unique<MainWindow>(&paths, control.get(), app);
        control->initWindow(window.get(), true);
        window->populate(&paths);
        control->openFileWithoutSavingTheCurrentDocument({}, false, -1, [](bool) {});
        ASSERT_TRUE(control->getCurrentPage());
        window->show(nullptr);
        pump(150);
        control->getZoomControl()->setZoom(1.0);
        control->getScheduler()->start();
        pump(100);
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

    void renderSnapshot() const {
        GtkWidget* w = canvas();
        const int scale = std::max(1, gtk_widget_get_scale_factor(w));
        GtkSnapshot* snapshot = gtk_snapshot_new();
        gtk_snapshot_scale(snapshot, static_cast<float>(scale), static_cast<float>(scale));
        GTK_WIDGET_GET_CLASS(w)->snapshot(w, snapshot);
        GskRenderNode* node = gtk_snapshot_free_to_node(snapshot);
        gsk_render_node_unref(node);
    }

    GladeSearchpath paths;
    GtkApplication* app = nullptr;
    std::unique_ptr<Control> control;
    std::unique_ptr<MainWindow> window;
};

TEST_F(Phase3InputLayoutCoalescingTest, NestedDelayUpdateGuardCollapsesUpdatesAndPreservesZeroRasterScroll) {
    control->insertNewPage(1);
    control->insertNewPage(2);
    control->getZoomControl()->setZoomFitMode(false);
    control->getZoomControl()->setZoom(1.0);
    control->getScrollHandler()->scrollToPage(0);
    pump(200);

    auto* xv = window->getXournal();
    auto* layout = xv->getLayout();
    for (size_t i = 0; i < 3; ++i) {
        if (auto* pv = xv->getViewFor(i)) {
            pv->rerenderPage();
        }
    }
    pump(350);

    // Populate GPU textures and settle scroll on page 0.
    renderSnapshot();
    renderSnapshot();
    ASSERT_EQ(gtk_xournal_get_last_snapshot_stats(canvas()).rasterPixels, 0);

    EXPECT_EQ(layout->getDelayDepth(), 0U);
    const uint64_t gen0 = xv->getPreloadGeneration();
    {
        Layout::DelayUpdateGuard outer(*layout);
        EXPECT_EQ(layout->getDelayDepth(), 1U);
        {
            Layout::DelayUpdateGuard inner(*layout);
            EXPECT_EQ(layout->getDelayDepth(), 2U);
            layout->recomputeCenteringPadding(1100, 800);
            layout->scrollAbs(10.0, 20.0);
            EXPECT_EQ(xv->getPreloadGeneration(), gen0);
        }
        EXPECT_EQ(layout->getDelayDepth(), 1U);
        layout->scrollAbs(15.0, 40.0);
        // Must still be deferred while outer guard is held.
        EXPECT_EQ(xv->getPreloadGeneration(), gen0);
    }
    EXPECT_EQ(layout->getDelayDepth(), 0U);
    EXPECT_EQ(xv->getPreloadGeneration(), gen0 + 1);

    // Phase 2 invariant: scroll-only DelayUpdateGuard exit must NOT trigger full-page rasterization.
    renderSnapshot();
    const auto scrollStats = gtk_xournal_get_last_snapshot_stats(canvas());
    EXPECT_GT(scrollStats.staticPageTileNodes, 0U);
    EXPECT_EQ(scrollStats.rasterPixels, 0);
    EXPECT_EQ(scrollStats.texturesUpdated, 0U);

    // size_allocate must also collapse page_size + recomputeCenteringPadding into one visibility update.
    const uint64_t genBeforeAlloc = xv->getPreloadGeneration();
    GTK_WIDGET_GET_CLASS(canvas())->size_allocate(canvas(), 960, 720, -1);
    EXPECT_EQ(layout->getDelayDepth(), 0U);
    EXPECT_EQ(xv->getPreloadGeneration(), genBeforeAlloc + 1);
}

TEST_F(Phase3InputLayoutCoalescingTest, MultiStepScrollZoomFiresSingleZoomChangedWithExactPowZoom) {
    auto* zoom = control->getZoomControl();
    const double baseZoom = zoom->getZoom100Value();
    zoom->setZoom(baseZoom);
    pump(50);

    CountingZoomListener listener;
    zoom->addZoomListener(&listener);

    const double step = control->getSettings()->getZoomStepScroll() / 100.0;

    // 3 steps in must fire ONE zoomChanged() and match zoom * pow(1 + step, 3).
    zoom->zoomScroll(ZOOM_IN, {200.0, 200.0}, 3);
    EXPECT_EQ(listener.calls, 1);
    EXPECT_DOUBLE_EQ(zoom->getZoom(), baseZoom * std::pow(1.0 + step, 3));

    // 3 steps out must fire ONE zoomChanged() and match pow(1 + step, -3).
    const double midZoom = zoom->getZoom();
    zoom->zoomScroll(ZOOM_OUT, {200.0, 200.0}, 3);
    EXPECT_EQ(listener.calls, 2);
    EXPECT_DOUBLE_EQ(zoom->getZoom(), midZoom * std::pow(1.0 + step, -3));

    // Single-step exactness check.
    const double z1 = zoom->getZoom();
    zoom->zoomScroll(ZOOM_IN, {200.0, 200.0}, 1);
    EXPECT_EQ(listener.calls, 3);
    EXPECT_DOUBLE_EQ(zoom->getZoom(), z1 * (1.0 + step));

    zoom->zoomScroll(ZOOM_OUT, {200.0, 200.0}, 1);
    EXPECT_EQ(listener.calls, 4);
    EXPECT_DOUBLE_EQ(zoom->getZoom(), (z1 * (1.0 + step)) / (1.0 + step));

    zoom->removeZoomListener(&listener);
}

TEST_F(Phase3InputLayoutCoalescingTest, RapidPreloadScheduleBurstReusesArmedTimer) {
    control->insertNewPage(1);
    control->insertNewPage(2);
    control->getScrollHandler()->scrollToPage(0);
    pump(250);

    auto* xv = window->getXournal();
    auto* layout = xv->getLayout();

    // Ensure any initial preload timer is settled first.
    ASSERT_EQ(xv->getPreloadTimerId(), 0U);

    layout->scrollRelative(0.0, 20.0);
    const unsigned int firstTimerId = xv->getPreloadTimerId();
    const gint64 firstDeadline = xv->getPreloadDeadlineUs();
    ASSERT_NE(firstTimerId, 0U);
    ASSERT_GT(firstDeadline, 0);

    g_usleep(20000);
    layout->scrollRelative(0.0, 20.0);
    const unsigned int secondTimerId = xv->getPreloadTimerId();
    const gint64 secondDeadline = xv->getPreloadDeadlineUs();

    EXPECT_EQ(secondTimerId, firstTimerId);
    EXPECT_GT(secondDeadline, firstDeadline);

    // Wait past the extended deadline; timer must fire and consume itself.
    pump(260);
    EXPECT_EQ(xv->getPreloadTimerId(), 0U);
}

TEST_F(Phase3InputLayoutCoalescingTest, StatusLineCachesUnchangedAndKeepsStableMeasuredWidth) {
    auto* statusPage = GTK_BUTTON(window->get("statusPage"));
    auto* statusZoom = GTK_BUTTON(window->get("statusZoom"));
    ASSERT_NE(statusPage, nullptr);
    ASSERT_NE(statusZoom, nullptr);

    int pageLabelNotifies = 0;
    int zoomLabelNotifies = 0;
    const gulong pageNotifyId = g_signal_connect(
            statusPage, "notify::label",
            G_CALLBACK(+[](GObject*, GParamSpec*, gpointer d) { ++*static_cast<int*>(d); }), &pageLabelNotifies);
    const gulong zoomNotifyId = g_signal_connect(
            statusZoom, "notify::label",
            G_CALLBACK(+[](GObject*, GParamSpec*, gpointer d) { ++*static_cast<int*>(d); }), &zoomLabelNotifies);

    auto* zoom = control->getZoomControl();
    const double z100 = zoom->getZoom100Value();

    // Zoom "99%" -> "100%": same measured width; sub-percent changes within "100%" skip gtk_button_set_label().
    zoom->setZoom(z100 * 0.99);
    pump(30);
    EXPECT_STREQ(gtk_button_get_label(statusZoom), "99%");
    int zMin99 = 0, zNat99 = 0;
    gtk_widget_measure(GTK_WIDGET(statusZoom), GTK_ORIENTATION_HORIZONTAL, -1, &zMin99, &zNat99, nullptr, nullptr);
    const int zAlloc99 = gtk_widget_get_width(GTK_WIDGET(statusZoom));

    zoom->setZoom(z100 * 1.00);
    pump(30);
    EXPECT_STREQ(gtk_button_get_label(statusZoom), "100%");
    int zMin100 = 0, zNat100 = 0;
    gtk_widget_measure(GTK_WIDGET(statusZoom), GTK_ORIENTATION_HORIZONTAL, -1, &zMin100, &zNat100, nullptr, nullptr);
    const int zAlloc100 = gtk_widget_get_width(GTK_WIDGET(statusZoom));

    EXPECT_EQ(zMin99, zMin100);
    EXPECT_EQ(zNat99, zNat100);
    EXPECT_EQ(zAlloc99, zAlloc100);

    const int notifiesAt100 = zoomLabelNotifies;
    zoom->setZoom(z100 * 1.004);
    EXPECT_EQ(zoomLabelNotifies, notifiesAt100);

    // Page "Page 9 of 100" -> "Page 10 of 100": same measured width, and repeated selection skips set_label().
    for (int i = 1; i < 100; ++i) {
        control->insertNewPage(static_cast<size_t>(i), true);
    }
    pump(50);

    control->firePageSelected(8);
    pump(30);
    EXPECT_STREQ(gtk_button_get_label(statusPage), "Page 9 of 100");
    int pMin9 = 0, pNat9 = 0;
    gtk_widget_measure(GTK_WIDGET(statusPage), GTK_ORIENTATION_HORIZONTAL, -1, &pMin9, &pNat9, nullptr, nullptr);
    const int pAlloc9 = gtk_widget_get_width(GTK_WIDGET(statusPage));

    const int notifiesAtPage9 = pageLabelNotifies;
    control->firePageSelected(8);
    EXPECT_EQ(pageLabelNotifies, notifiesAtPage9);

    control->firePageSelected(9);
    pump(30);
    EXPECT_STREQ(gtk_button_get_label(statusPage), "Page 10 of 100");
    int pMin10 = 0, pNat10 = 0;
    gtk_widget_measure(GTK_WIDGET(statusPage), GTK_ORIENTATION_HORIZONTAL, -1, &pMin10, &pNat10, nullptr, nullptr);
    const int pAlloc10 = gtk_widget_get_width(GTK_WIDGET(statusPage));

    EXPECT_EQ(pMin9, pMin10);
    EXPECT_EQ(pNat9, pNat10);
    EXPECT_EQ(pAlloc9, pAlloc10);

    g_signal_handler_disconnect(statusPage, pageNotifyId);
    g_signal_handler_disconnect(statusZoom, zoomNotifyId);
}

TEST_F(Phase3InputLayoutCoalescingTest, InputContextDeviceCacheInvalidatesAndFiltersMotionBacklog) {
    auto* view = window->getXournal();
    auto* pageView = view->getViewFor(0);
    ASSERT_NE(pageView, nullptr);
    auto* input = GTK_XOURNAL(canvas())->input;
    ASSERT_NE(input, nullptr);

    auto* display = gtk_widget_get_display(canvas());
    auto* seat = gdk_display_get_default_seat(display);
    ASSERT_NE(seat, nullptr);
    auto* pointer = gdk_seat_get_pointer(seat);
    ASSERT_NE(pointer, nullptr);

    // Device cache populates once and invalidates on settings changes and onSettingsChanged().
    control->getSettings()->setDeviceClassForDevice(pointer, InputDeviceTypeOption::Mouse);
    input->invalidateDeviceCache();
    EXPECT_EQ(input->getDeviceCacheSize(), 0U);

    InputEvent ev = input->makeInputEventForTest(nullptr, MOTION_EVENT, 120.0, 120.0, pointer, nullptr, 0);
    EXPECT_EQ(ev.deviceClass, INPUT_DEVICE_MOUSE);
    EXPECT_EQ(input->getDeviceCacheSize(), 1U);

    // Changing device mapping in Settings takes effect immediately without stale cache hits.
    control->getSettings()->setDeviceClassForDevice(pointer, InputDeviceTypeOption::Disabled);
    ev = input->makeInputEventForTest(nullptr, MOTION_EVENT, 120.0, 120.0, pointer, nullptr, 0);
    EXPECT_EQ(ev.deviceClass, INPUT_DEVICE_IGNORE);

    control->getSettings()->setDeviceClassForDevice(pointer, InputDeviceTypeOption::Mouse);
    view->onSettingsChanged();
    EXPECT_EQ(input->getDeviceCacheSize(), 0U);

    ev = input->makeInputEventForTest(nullptr, MOTION_EVENT, 120.0, 120.0, pointer, nullptr, 0);
    EXPECT_EQ(ev.deviceClass, INPUT_DEVICE_MOUSE);
    EXPECT_EQ(input->getDeviceCacheSize(), 1U);

    const auto pagePos = pageView->getPixelPosition();
    auto makeMouseEvent = [&](InputEventType type, double px, double py, bool backlog = false) {
        InputEvent e = input->makeInputEventForTest(nullptr, type, px + pagePos.x, py + pagePos.y, pointer, nullptr, 1);
        e.relative = {px + pagePos.x, py + pagePos.y};
        e.isBacklog = backlog;
        e.timestamp = 2000;
        return e;
    };

    // Hovering must NOT replay backlog.
    control->selectTool(TOOL_PEN);
    EXPECT_FALSE(input->isMotionBacklogEnabledForEvent(makeMouseEvent(MOTION_EVENT, 100.0, 100.0)));

    // Active freehand pen stroke MUST enable backlog replay and record every backlog sample.
    ASSERT_TRUE(input->dispatchMouseEventForTest(makeMouseEvent(BUTTON_PRESS_EVENT, 100.0, 100.0)));
    EXPECT_TRUE(input->isMotionBacklogEnabledForEvent(makeMouseEvent(MOTION_EVENT, 120.0, 120.0)));

    // Eyedropper mode suppresses backlog even while pressed.
    view->beginColorPick();
    EXPECT_FALSE(input->isMotionBacklogEnabledForEvent(makeMouseEvent(MOTION_EVENT, 120.0, 120.0)));
    view->cancelColorPick();
    EXPECT_TRUE(input->isMotionBacklogEnabledForEvent(makeMouseEvent(MOTION_EVENT, 120.0, 120.0)));

    // Deliver backlog + final motion samples into the active stroke.
    InputEvent b1 = makeMouseEvent(MOTION_EVENT, 110.0, 110.0, true);
    b1.timestamp = 2005;
    InputEvent b2 = makeMouseEvent(MOTION_EVENT, 125.0, 125.0, true);
    b2.timestamp = 2010;
    InputEvent finalMove = makeMouseEvent(MOTION_EVENT, 140.0, 140.0, false);
    finalMove.timestamp = 2015;
    input->dispatchMouseEventForTest(b1);
    input->dispatchMouseEventForTest(b2);
    input->dispatchMouseEventForTest(finalMove);
    input->dispatchMouseEventForTest(makeMouseEvent(BUTTON_RELEASE_EVENT, 140.0, 140.0));

    auto page = pageView->getPage();
    ASSERT_EQ(page->getSelectedLayer()->getElementsView().size(), 1U);
    const auto* stroke = dynamic_cast<const Stroke*>(page->getSelectedLayer()->getElementsView().front());
    ASSERT_NE(stroke, nullptr);
    EXPECT_GE(stroke->getPointCount(), 4U);

    // Single-shape drag must NOT replay backlog.
    control->selectTool(TOOL_DRAW_RECT);
    input->dispatchMouseEventForTest(makeMouseEvent(BUTTON_PRESS_EVENT, 200.0, 200.0));
    EXPECT_FALSE(input->isMotionBacklogEnabledForEvent(makeMouseEvent(MOTION_EVENT, 220.0, 220.0)));
    input->dispatchMouseEventForTest(makeMouseEvent(BUTTON_RELEASE_EVENT, 220.0, 220.0));

    // Hand tool pan must NOT replay backlog.
    control->selectTool(TOOL_HAND);
    input->dispatchMouseEventForTest(makeMouseEvent(BUTTON_PRESS_EVENT, 200.0, 200.0));
    EXPECT_FALSE(input->isMotionBacklogEnabledForEvent(makeMouseEvent(MOTION_EVENT, 220.0, 220.0)));
    input->dispatchMouseEventForTest(makeMouseEvent(BUTTON_RELEASE_EVENT, 220.0, 220.0));

    // Eraser and laser pointer strokes MUST replay backlog.
    control->selectTool(TOOL_ERASER);
    input->dispatchMouseEventForTest(makeMouseEvent(BUTTON_PRESS_EVENT, 120.0, 120.0));
    EXPECT_TRUE(input->isMotionBacklogEnabledForEvent(makeMouseEvent(MOTION_EVENT, 130.0, 130.0)));
    input->dispatchMouseEventForTest(makeMouseEvent(BUTTON_RELEASE_EVENT, 130.0, 130.0));

    control->selectTool(TOOL_LASER_POINTER_PEN);
    input->dispatchMouseEventForTest(makeMouseEvent(BUTTON_PRESS_EVENT, 120.0, 120.0));
    EXPECT_TRUE(input->isMotionBacklogEnabledForEvent(makeMouseEvent(MOTION_EVENT, 130.0, 130.0)));
    input->dispatchMouseEventForTest(makeMouseEvent(BUTTON_RELEASE_EVENT, 130.0, 130.0));

    // Active EditSelection move must NOT replay backlog.
    control->selectTool(TOOL_PEN);
    auto selStroke = std::make_unique<Stroke>();
    selStroke->setWidth(2.0);
    selStroke->addPoint(Point(50.0, 50.0));
    selStroke->addPoint(Point(90.0, 90.0));
    auto selection = SelectionFactory::createFromFloatingElement(control.get(), page, page->getSelectedLayer(),
                                                                 pageView, std::move(selStroke));
    view->setSelection(selection.release());
    input->dispatchMouseEventForTest(makeMouseEvent(BUTTON_PRESS_EVENT, 70.0, 70.0));
    EXPECT_FALSE(input->isMotionBacklogEnabledForEvent(makeMouseEvent(MOTION_EVENT, 80.0, 80.0)));
    input->dispatchMouseEventForTest(makeMouseEvent(BUTTON_RELEASE_EVENT, 80.0, 80.0));
    control->clearSelection();
}

}  // namespace
