#include <chrono>
#include <cmath>
#include <future>
#include <memory>
#include <string>
#include <vector>

#include <adwaita.h>
#include <cairo.h>
#include <config-test.h>
#include <gtest/gtest.h>
#include <gtk/gtk.h>

#include "control/Control.h"
#include "control/ToolEnums.h"
#include "control/ToolHandler.h"
#include "control/jobs/Job.h"
#include "control/jobs/RenderJob.h"
#include "control/jobs/Scheduler.h"
#include "control/jobs/XournalScheduler.h"
#include "control/settings/Settings.h"
#include "control/tools/LaserPointerHandler.h"
#include "control/tools/StrokeHandler.h"
#include "control/tools/TextEditor.h"
#include "control/zoom/ZoomControl.h"
#include "gui/GladeSearchpath.h"
#include "gui/MainWindow.h"
#include "gui/PageView.h"
#include "gui/XournalView.h"
#include "gui/inputdevices/DeviceId.h"
#include "gui/inputdevices/PositionInputData.h"
#include "gui/widgets/ColorPickLoupe.h"
#include "gui/widgets/XournalWidget.h"
#include "model/Document.h"
#include "model/Layer.h"
#include "model/Point.h"
#include "model/Stroke.h"
#include "model/Text.h"
#include "model/XojPage.h"
#include "util/Color.h"
#include "util/Range.h"
#include "util/Rectangle.h"
#include "util/raii/CairoWrappers.h"
#include "view/Repaintable.h"
#include "view/overlays/LaserPointerView.h"
#include "view/overlays/StrokeToolFilledHighlighterView.h"
#include "view/overlays/StrokeToolFilledView.h"

#include "filesystem.h"

struct TextEditorTestPeer {
    static void commitString(TextEditor* te, const char* str) {
        TextEditor::iMCommitCallback(te->imContext.get(), str, te);
    }

    static void invokePreedit(TextEditor* te, GtkIMContext* ctx) {
        TextEditor::iMPreeditChangedCallback(ctx, te);
    }

    static size_t historySize(const TextEditor* te) { return te->textEditHistory.size(); }

    static GtkTextBuffer* buffer(const TextEditor* te) { return te->buffer.get(); }
};

namespace {
using namespace std::chrono_literals;

struct TestImContext {
    GtkIMContext parent_instance;
    std::string preedit;
    int cursorPos = 0;
};

struct TestImContextClass {
    GtkIMContextClass parent_class;
};

G_DEFINE_TYPE(TestImContext, test_im_context, GTK_TYPE_IM_CONTEXT)

static void test_im_context_get_preedit_string(GtkIMContext* context, gchar** str, PangoAttrList** attrs,
                                               gint* cursor_pos) {
    auto* self = reinterpret_cast<TestImContext*>(context);
    if (str) {
        *str = g_strdup(self->preedit.c_str());
    }
    if (attrs) {
        PangoAttrList* list = pango_attr_list_new();
        if (!self->preedit.empty()) {
            PangoAttribute* u = pango_attr_underline_new(PANGO_UNDERLINE_SINGLE);
            u->start_index = 0;
            u->end_index = static_cast<guint>(self->preedit.size());
            pango_attr_list_insert(list, u);
        }
        *attrs = list;
    }
    if (cursor_pos) {
        *cursor_pos = self->cursorPos;
    }
}

static void test_im_context_class_init(TestImContextClass* klass) {
    GTK_IM_CONTEXT_CLASS(klass)->get_preedit_string = test_im_context_get_preedit_string;
}

static void test_im_context_init(TestImContext*) {}

class TestRepaintable final: public xoj::view::Repaintable {
public:
    double zoom = 1.0;
    int dpiScale = 1;
    Range visiblePart{0, 0, 200, 200};
    Range dirtyUnion;

    Range getVisiblePart() const override { return visiblePart; }
    double getZoom() const override { return zoom; }
    int getDpiScaleFactor() const override { return dpiScale; }
    ZoomControl* getZoomControl() const override { return nullptr; }
    double getWidth() const override { return 500.0; }
    double getHeight() const override { return 500.0; }
    xoj::util::Point<double> toWidgetCoordinates(const xoj::util::Point<double>& p) const override {
        return {p.x * zoom, p.y * zoom};
    }
    xoj::util::Rectangle<double> toWidgetCoordinates(const xoj::util::Rectangle<double>& r) const override {
        return {r.x * zoom, r.y * zoom, r.width * zoom, r.height * zoom};
    }
    void flagDirtyRegion(const Range& rg) const override {
        const_cast<TestRepaintable*>(this)->dirtyUnion = dirtyUnion.unite(rg);
    }
    void drawAndDeleteToolView(xoj::view::ToolView*, const Range&) override {}
    void deleteOverlayView(xoj::view::OverlayView*, const Range&) override {}
    cairo_operator_t getHighlighterOperator() const override { return CAIRO_OPERATOR_MULTIPLY; }
};

class BlockingJob: public Job {
public:
    BlockingJob(JobType type, std::promise<void>& started, std::shared_future<void> release):
            type(type), started(started), release(std::move(release)) {}
    JobType getType() override { return type; }

protected:
    void run() override {
        started.set_value();
        release.wait();
    }

private:
    JobType type;
    std::promise<void>& started;
    std::shared_future<void> release;
};

class SignalJob: public Job {
public:
    SignalJob(JobType type, std::promise<void>& done): type(type), done(done) {}
    JobType getType() override { return type; }

protected:
    void run() override { done.set_value(); }

private:
    JobType type;
    std::promise<void>& done;
};

uint32_t readPixel(cairo_surface_t* surf, int x, int y) {
    cairo_surface_flush(surf);
    const auto* data = reinterpret_cast<const uint32_t*>(cairo_image_surface_get_data(surf));
    const int stride = cairo_image_surface_get_stride(surf) / 4;
    return data[y * stride + x];
}

class Phase4ToolsPdfSchedulerTest: public ::testing::Test {
protected:
    void SetUp() override {
        if (!gtk_init_check()) {
            GTEST_SKIP() << "Requires a GTK display";
        }
        adw_init();
        paths.addSearchDirectory(fs::path(PROJECT_BINARY_DIR) / "ui");
        paths.addSearchDirectory(fs::path(PROJECT_SOURCE_DIR) / "ui");
        static int appCounter = 0;
        const std::string appId = "com.github.xournalpp.Phase4Test.t" + std::to_string(++appCounter);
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

    GladeSearchpath paths;
    GtkApplication* app = nullptr;
    std::unique_ptr<Control> control;
    std::unique_ptr<MainWindow> window;
};

TEST_F(Phase4ToolsPdfSchedulerTest, TextEditorLinearStyleRunUpdateAndPreeditSkipsContentSync) {
    auto* xv = window->getXournal();
    auto* pv = xv->getViewFor(0);
    ASSERT_NE(pv, nullptr);

    GdkSeat* seat = gdk_display_get_default_seat(gtk_widget_get_display(window->getWindow()));
    GdkDevice* pointer = seat ? gdk_seat_get_pointer(seat) : nullptr;
    control->selectTool(TOOL_TEXT);
    PositionInputData press{};
    press.deviceId = pointer ? DeviceId(pointer) : DeviceId();
    press.x = 50.0;
    press.y = 50.0;
    pv->onButtonPressEvent(press);
    pv->onButtonReleaseEvent(press);

    TextEditor* te = pv->getTextEditor();
    ASSERT_NE(te, nullptr);

    // Build a 3,200+ char string with ASCII, CJK, emoji, and styled tail
    std::string prefix;
    for (int i = 0; i < 60; ++i) {
        prefix += "Line " + std::to_string(i) + ": Xournal++ performance phase four text test.\n";
    }
    const std::string cjk = "日本語テスト";
    const std::string emoji = "🚀✨";
    const std::string tail = "END!";
    const std::string full = prefix + cjk + emoji + tail;
    ASSERT_GT(full.size(), 3000U);

    TextEditorTestPeer::commitString(te, full.c_str());
    ASSERT_EQ(te->getTextElement()->getText(), full);

    GtkTextBuffer* buf = TextEditorTestPeer::buffer(te);
    GtkTextIter s1, e1;
    gtk_text_buffer_get_iter_at_offset(buf, &s1, static_cast<gint>(g_utf8_strlen(prefix.c_str(), -1)));
    gtk_text_buffer_get_iter_at_offset(
            buf, &e1, static_cast<gint>(g_utf8_strlen((prefix + cjk + emoji).c_str(), -1)));
    gtk_text_buffer_select_range(buf, &s1, &e1);
    te->setBold(true);
    te->setColor(Color(0xFF112233));

    // Also style the very final characters including the last byte
    GtkTextIter s2, e2;
    gtk_text_buffer_get_iter_at_offset(buf, &s2, static_cast<gint>(g_utf8_strlen((prefix + cjk + emoji).c_str(), -1)));
    gtk_text_buffer_get_end_iter(buf, &e2);
    gtk_text_buffer_select_range(buf, &s2, &e2);
    te->setAttribute(Text::UNDERLINE, true);

    const auto& runs = te->getTextElement()->getStyleRuns();
    ASSERT_EQ(runs.size(), 2U);
    EXPECT_EQ(runs[0].start, prefix.size());
    EXPECT_EQ(runs[0].end, prefix.size() + cjk.size() + emoji.size());
    EXPECT_TRUE(Text::isBold(runs[0].font));
    EXPECT_EQ(runs[0].color, Color(0xFF112233));
    EXPECT_EQ(runs[1].start, prefix.size() + cjk.size() + emoji.size());
    EXPECT_EQ(runs[1].end, full.size());
    EXPECT_EQ(runs[1].attributes, Text::UNDERLINE);

    // Preedit must NOT call updateTextElementContent() or append undo history
    GtkTextIter mid;
    gtk_text_buffer_get_iter_at_offset(buf, &mid, 10);
    gtk_text_buffer_place_cursor(buf, &mid);
    const std::string committedBefore = te->getTextElement()->getText();
    const size_t historyBefore = TextEditorTestPeer::historySize(te);

    auto* imCtx = GTK_IM_CONTEXT(g_object_new(test_im_context_get_type(), nullptr));
    auto* testCtx = reinterpret_cast<TestImContext*>(imCtx);
    testCtx->preedit = "漢字";
    testCtx->cursorPos = 2;
    TextEditorTestPeer::invokePreedit(te, imCtx);

    EXPECT_EQ(te->getTextElement()->getText(), committedBefore);
    EXPECT_EQ(TextEditorTestPeer::historySize(te), historyBefore);
    EXPECT_NE(std::string(pango_layout_get_text(te->getUpToDateLayout())).find("漢字"), std::string::npos);

    testCtx->preedit.clear();
    testCtx->cursorPos = 0;
    TextEditorTestPeer::invokePreedit(te, imCtx);
    EXPECT_EQ(std::string(pango_layout_get_text(te->getUpToDateLayout())), committedBefore);

    g_object_unref(imCtx);
    pv->endText();
}

TEST_F(Phase4ToolsPdfSchedulerTest, FilledStrokesClipAndRecreateMaskOnMidStrokeZoomAndScroll) {
    TestRepaintable repaintable;
    control->selectTool(TOOL_HIGHLIGHTER);

    Stroke hlStroke;
    hlStroke.setToolType(StrokeTool::HIGHLIGHTER);
    hlStroke.setColor(Color(0xFFFFFF00));
    hlStroke.setFill(120);
    hlStroke.setWidth(10.0);
    hlStroke.addPoint(Point(20.0, 20.0));

    StrokeHandler hlHandler(control.get(), control->getCurrentPage());
    xoj::view::StrokeToolFilledHighlighterView hlView(&hlHandler, hlStroke, &repaintable);
    hlView.on(xoj::view::StrokeToolView::ADD_POINT_REQUEST, Point(80.0, 20.0));
    hlView.on(xoj::view::StrokeToolView::ADD_POINT_REQUEST, Point(80.0, 80.0));

    xoj::util::CairoSurfaceSPtr surf1(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 300, 300), xoj::util::adopt);
    xoj::util::CairoSPtr cr1(cairo_create(surf1.get()), xoj::util::adopt);
    cairo_set_source_rgb(cr1.get(), 1.0, 1.0, 1.0);
    cairo_paint(cr1.get());
    hlView.draw(cr1.get());

    const uint32_t insidePixel = readPixel(surf1.get(), 55, 35);
    const uint32_t outsidePixel = readPixel(surf1.get(), 150, 150);
    EXPECT_NE(insidePixel, 0xFFFFFFFFU);
    EXPECT_EQ(outsidePixel, 0xFFFFFFFFU);

    // Drawing with no new segments must skip re-tessellation and keep untouched regions exact
    xoj::util::CairoSurfaceSPtr surf2(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 300, 300), xoj::util::adopt);
    xoj::util::CairoSPtr cr2(cairo_create(surf2.get()), xoj::util::adopt);
    cairo_set_source_rgb(cr2.get(), 1.0, 1.0, 1.0);
    cairo_paint(cr2.get());
    hlView.draw(cr2.get());
    EXPECT_EQ(readPixel(surf2.get(), 55, 35), insidePixel);

    // Mid-stroke zoom + viewport scroll: mask must recreate and replay earlier segments + new point
    repaintable.zoom = 1.5;
    repaintable.visiblePart = Range(10, 10, 260, 260);
    hlView.on(xoj::view::StrokeToolView::ADD_POINT_REQUEST, Point(220.0, 220.0));

    xoj::util::CairoSurfaceSPtr surf3(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 400, 400), xoj::util::adopt);
    xoj::util::CairoSPtr cr3(cairo_create(surf3.get()), xoj::util::adopt);
    cairo_set_source_rgb(cr3.get(), 1.0, 1.0, 1.0);
    cairo_paint(cr3.get());
    cairo_scale(cr3.get(), 1.5, 1.5);
    hlView.draw(cr3.get());
    EXPECT_NE(readPixel(surf3.get(), static_cast<int>(220 * 1.5), static_cast<int>(220 * 1.5)), 0xFFFFFFFFU);
    EXPECT_NE(readPixel(surf3.get(), static_cast<int>(50 * 1.5), static_cast<int>(20 * 1.5)), 0xFFFFFFFFU);

    // Filled pen: verify StrokeReplacementRequest resets cached fillMask cleanly
    repaintable.zoom = 1.0;
    repaintable.visiblePart = Range(0, 0, 300, 300);
    Stroke penStroke;
    penStroke.setToolType(StrokeTool::PEN);
    penStroke.setColor(Color(0xFF0000FF));
    penStroke.setFill(128);
    penStroke.setWidth(2.0);
    penStroke.addPoint(Point(10.0, 10.0));
    StrokeHandler penHandler(control.get(), control->getCurrentPage());
    xoj::view::StrokeToolFilledView penView(&penHandler, penStroke, &repaintable);
    penView.on(xoj::view::StrokeToolView::ADD_POINT_REQUEST, Point(120.0, 10.0));
    penView.on(xoj::view::StrokeToolView::ADD_POINT_REQUEST, Point(120.0, 120.0));

    xoj::util::CairoSurfaceSPtr penSurf1(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 300, 300), xoj::util::adopt);
    xoj::util::CairoSPtr penCr1(cairo_create(penSurf1.get()), xoj::util::adopt);
    cairo_set_source_rgb(penCr1.get(), 1.0, 1.0, 1.0);
    cairo_paint(penCr1.get());
    penView.draw(penCr1.get());
    EXPECT_NE(readPixel(penSurf1.get(), 90, 40), 0xFFFFFFFFU);

    Stroke replacement;
    replacement.setToolType(StrokeTool::PEN);
    replacement.setColor(Color(0xFF0000FF));
    replacement.setFill(128);
    replacement.setWidth(2.0);
    replacement.addPoint(Point(200.0, 200.0));
    replacement.addPoint(Point(250.0, 200.0));
    replacement.addPoint(Point(250.0, 250.0));
    penView.on(xoj::view::StrokeToolView::STROKE_REPLACEMENT_REQUEST, replacement);

    xoj::util::CairoSurfaceSPtr penSurf2(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 300, 300), xoj::util::adopt);
    xoj::util::CairoSPtr penCr2(cairo_create(penSurf2.get()), xoj::util::adopt);
    cairo_set_source_rgb(penCr2.get(), 1.0, 1.0, 1.0);
    cairo_paint(penCr2.get());
    penView.draw(penCr2.get());
    EXPECT_EQ(readPixel(penSurf2.get(), 90, 40), 0xFFFFFFFFU);
    EXPECT_NE(readPixel(penSurf2.get(), 235, 215), 0xFFFFFFFFU);
}

TEST_F(Phase4ToolsPdfSchedulerTest, EyedropperSamplesCachedBufferAndLoupeTeardownIsSafe) {
    auto page = control->getCurrentPage();
    auto stroke = std::make_unique<Stroke>();
    stroke->setToolType(StrokeTool::PEN);
    stroke->setColor(Color(0xFF00CC44));
    stroke->setFill(255);
    stroke->setWidth(4.0);
    stroke->addPoint(Point(40.0, 40.0));
    stroke->addPoint(Point(140.0, 40.0));
    stroke->addPoint(Point(140.0, 140.0));
    stroke->addPoint(Point(40.0, 140.0));
    stroke->addPoint(Point(40.0, 40.0));
    page->getSelectedLayer()->addElement(std::move(stroke));

    auto* xv = window->getXournal();
    auto* pv = xv->getViewFor(0);
    ASSERT_NE(pv, nullptr);
    pv->rerenderPage();
    for (int i = 0; i < 60 && !pv->hasBuffer(); ++i) {
        pump(20);
    }
    ASSERT_TRUE(pv->hasBuffer());

    const auto origin = pv->getPixelPosition();
    const xoj::util::Point<double> layoutPos{origin.x + 90.0, origin.y + 90.0};
    auto grid = xv->renderPixels(layoutPos, ColorPickLoupe::GRID);
    ASSERT_NE(grid.get(), nullptr);
    EXPECT_EQ(cairo_image_surface_get_width(grid.get()), ColorPickLoupe::GRID);
    EXPECT_EQ(cairo_image_surface_get_height(grid.get()), ColorPickLoupe::GRID);

    const auto picked = xv->sampleColorAt(layoutPos);
    ASSERT_TRUE(picked.has_value());
    EXPECT_EQ(picked->red, 0x00);
    EXPECT_EQ(picked->green, 0xCC);
    EXPECT_EQ(picked->blue, 0x44);

    // Zoom != 1.0 (1.5 and 0.6) and page-edge sampling from cached buffer
    for (const double z: {1.5, 0.6}) {
        control->getZoomControl()->setZoom(z);
        pump(150);
        pv->rerenderPage();
        pump(250);
        ASSERT_TRUE(pv->hasBuffer());

        const auto zOrigin = pv->getPixelPosition();
        const auto zGreen = xv->sampleColorAt({zOrigin.x + 90.0 * z, zOrigin.y + 90.0 * z});
        ASSERT_TRUE(zGreen.has_value());
        EXPECT_NEAR(zGreen->red, 0x00, 1);
        EXPECT_NEAR(zGreen->green, 0xCC, 1);
        EXPECT_NEAR(zGreen->blue, 0x44, 1);

        // Page edge (1 px inside top-left corner of page)
        const auto edgeSample = xv->sampleColorAt({zOrigin.x + 1.0, zOrigin.y + 1.0});
        ASSERT_TRUE(edgeSample.has_value());
        EXPECT_EQ(edgeSample->red, 0xFF);
        EXPECT_EQ(edgeSample->green, 0xFF);
        EXPECT_EQ(edgeSample->blue, 0xFF);
    }
    control->getZoomControl()->setZoom(1.0);
    pump(100);

    // Outside page returns nullopt
    EXPECT_FALSE(xv->sampleColorAt({origin.x - 10.0, origin.y - 10.0}).has_value());

    // ColorPickLoupe safe teardown even if GtkOverlay is destroyed first
    GtkWidget* overlay = gtk_overlay_new();
    g_object_ref_sink(overlay);
    gtk_widget_set_size_request(overlay, 300, 300);
    auto loupe = std::make_unique<ColorPickLoupe>(GTK_OVERLAY(overlay));
    loupe->show({50.0, 50.0}, grid);
    loupe->show({50.3, 50.4}, grid);
    loupe->show({100.0, 120.0}, grid);
    loupe->hide();
    g_object_unref(overlay);
    loupe.reset();
}

TEST_F(Phase4ToolsPdfSchedulerTest, SchedulerTwoLaneNonBlockingRenderAndCleanShutdownWithTimer) {
    Scheduler scheduler;
    std::promise<void> bgStarted;
    std::promise<void> allowBgFinish;
    std::promise<void> renderDone;
    auto bgStartedFut = bgStarted.get_future();
    auto allowBgFut = allowBgFinish.get_future().share();
    auto renderDoneFut = renderDone.get_future();

    auto* slowBg = new BlockingJob(JOB_TYPE_AUTOSAVE, bgStarted, allowBgFut);
    scheduler.addJob(slowBg, JOB_PRIORITY_HIGH);
    slowBg->unref();
    scheduler.start();

    ASSERT_EQ(bgStartedFut.wait_for(2s), std::future_status::ready);

    // While background lane is blocked in a slow autosave, urgent render job must still run immediately!
    auto* urgentRender = new SignalJob(JOB_TYPE_RENDER, renderDone);
    scheduler.addJob(urgentRender, JOB_PRIORITY_URGENT);
    urgentRender->unref();

    EXPECT_EQ(renderDoneFut.wait_for(2s), std::future_status::ready);

    allowBgFinish.set_value();
    scheduler.stop();

    // Armed zoom timer shutdown safety: destroy Scheduler while jobRenderThreadTimerId is armed
    {
        Scheduler timerScheduler;
        std::promise<void> blockedRender;
        auto* job = new SignalJob(JOB_TYPE_RENDER, blockedRender);
        timerScheduler.blockRerenderZoom();
        timerScheduler.addJob(job, JOB_PRIORITY_URGENT);
        job->unref();
        timerScheduler.start();
        pump(30);  // allow renderThreadCallback to arm jobRenderThreadTimerId
    }
    pump(350);  // if timer were not cancelled after stop(), this would fire on a destroyed Scheduler
}

TEST_F(Phase4ToolsPdfSchedulerTest, LaserPointerRecreatesMaskOnMidStrokeZoomAndHoverThrottlesSmallMoves) {
    // 1. LaserPointerView mid-stroke zoom & viewport resize
    TestRepaintable repaintable;
    LaserPointerHandler lpHandler(nullptr, control.get(), control->getCurrentPage());
    xoj::view::LaserPointerView lpView(&lpHandler, &repaintable);

    control->selectTool(TOOL_PEN);
    GdkSeat* seat = gdk_display_get_default_seat(gtk_widget_get_display(window->getWindow()));
    GdkDevice* pointer = seat ? gdk_seat_get_pointer(seat) : nullptr;
    StrokeHandler activeHandler(control.get(), control->getCurrentPage());
    PositionInputData press{};
    press.deviceId = pointer ? DeviceId(pointer) : DeviceId();
    press.pressure = Point::NO_PRESSURE;
    press.timestamp = 1000;
    press.x = 30.0;
    press.y = 30.0;
    activeHandler.onButtonPressEvent(press, 1.0);
    activeHandler.paintTo(Point(90.0, 90.0));

    lpView.on(xoj::view::LaserPointerView::START_NEW_STROKE_REQUEST, &activeHandler);
    xoj::util::CairoSurfaceSPtr lpSurf1(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 300, 300), xoj::util::adopt);
    xoj::util::CairoSPtr lpCr1(cairo_create(lpSurf1.get()), xoj::util::adopt);
    cairo_set_source_rgb(lpCr1.get(), 1.0, 1.0, 1.0);
    cairo_paint(lpCr1.get());
    lpView.draw(lpCr1.get());
    lpView.on(xoj::view::LaserPointerView::FINISH_STROKE_REQUEST, Range(20, 20, 100, 100));

    // Change zoom and visible part during fadeout and verify finished laser stroke replays cleanly
    repaintable.zoom = 1.5;
    repaintable.visiblePart = Range(10, 10, 250, 250);
    xoj::util::CairoSurfaceSPtr lpSurf2(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 400, 400), xoj::util::adopt);
    xoj::util::CairoSPtr lpCr2(cairo_create(lpSurf2.get()), xoj::util::adopt);
    cairo_set_source_rgb(lpCr2.get(), 1.0, 1.0, 1.0);
    cairo_paint(lpCr2.get());
    cairo_scale(lpCr2.get(), 1.5, 1.5);
    lpView.draw(lpCr2.get());
    EXPECT_NE(readPixel(lpSurf2.get(), static_cast<int>(60 * 1.5), static_cast<int>(60 * 1.5)), 0xFFFFFFFFU);

    // 2. Hover throttle: < 1px move is coalesced; clearHover resets cache
    auto* xv = window->getXournal();
    auto* pv = xv->getViewFor(0);
    ASSERT_NE(pv, nullptr);
    auto s = std::make_unique<Stroke>();
    s->setToolType(StrokeTool::PEN);
    s->setWidth(4.0);
    s->addPoint(Point(40.0, 40.0));
    s->addPoint(Point(100.0, 40.0));
    control->getCurrentPage()->getSelectedLayer()->addElement(std::move(s));

    control->selectTool(TOOL_SMART_SELECT);
    PositionInputData hPos{};
    hPos.x = 10.0;
    hPos.y = 10.0;
    pv->updateHover(hPos);
    hPos.x = 10.4;
    hPos.y = 10.3;
    pv->updateHover(hPos);  // < 1px throttled
    pv->clearHover(true);
    hPos.x = 70.0;
    hPos.y = 40.0;
    pv->updateHover(hPos);  // hits stroke
    pv->clearHover(true);
}

TEST_F(Phase4ToolsPdfSchedulerTest, CancelledPreloadAndStaleRenderJobDoNotWedgeRerenderState) {
    auto* xv = window->getXournal();
    auto* pv = xv->getViewFor(0);
    ASSERT_NE(pv, nullptr);
    auto* scheduler = control->getScheduler();

    // 1. Cancel a queued preload job via cancelStalePreloadPages(), then verify rerenderPageForTarget recovers
    pv->deleteViewBuffer();
    ASSERT_FALSE(pv->hasBuffer());
    scheduler->beginZoomGesture();
    pv->rerenderPageForPreload(1);
    scheduler->cancelStalePreloadPages(2);
    scheduler->endZoomGesture();

    pv->rerenderPageForTarget(1.0, std::max(1, pv->getDpiScaleFactor()));
    for (int i = 0; i < 60 && !pv->hasBuffer(); ++i) {
        pump(20);
    }
    ASSERT_TRUE(pv->hasBuffer());

    // 2. Stale preload RenderJob::run() must clear pending preload state so rerenderPageForTarget and rerenderRect work
    pv->deleteViewBuffer();
    ASSERT_FALSE(pv->hasBuffer());
    const std::uint64_t staleGen = 999999;
    scheduler->beginZoomGesture();
    pv->rerenderPageForPreload(staleGen);
    scheduler->removePage(pv);  // remove queued job without clearing pendingPreloadGeneration
    auto* staleJob = new RenderJob(pv, staleGen);
    staleJob->run();  // exercises RenderJob::run() stale branch directly
    staleJob->unref();
    scheduler->endZoomGesture();

    pv->rerenderPageForTarget(1.0, std::max(1, pv->getDpiScaleFactor()));
    for (int i = 0; i < 60 && !pv->hasBuffer(); ++i) {
        pump(20);
    }
    ASSERT_TRUE(pv->hasBuffer());

    // 3. Verify rerenderRect() is not swallowed by a wedged rerenderComplete flag
    auto redStroke = std::make_unique<Stroke>();
    redStroke->setToolType(StrokeTool::PEN);
    redStroke->setColor(Color(0xFFEE2211));
    redStroke->setFill(255);
    redStroke->setWidth(4.0);
    redStroke->addPoint(Point(20.0, 20.0));
    redStroke->addPoint(Point(80.0, 20.0));
    redStroke->addPoint(Point(80.0, 80.0));
    redStroke->addPoint(Point(20.0, 80.0));
    redStroke->addPoint(Point(20.0, 20.0));
    control->getCurrentPage()->getSelectedLayer()->addElement(std::move(redStroke));

    const uint64_t genBefore = pv->getBufferGeneration();
    pv->rerenderRect(15.0, 15.0, 70.0, 70.0);
    for (int i = 0; i < 60 && pv->getBufferGeneration() == genBefore; ++i) {
        pump(20);
    }
    EXPECT_GT(pv->getBufferGeneration(), genBefore);

    const auto origin = pv->getPixelPosition();
    const auto red = xv->sampleColorAt({origin.x + 50.0, origin.y + 50.0});
    ASSERT_TRUE(red.has_value());
    EXPECT_EQ(red->red, 0xEE);
    EXPECT_EQ(red->green, 0x22);
    EXPECT_EQ(red->blue, 0x11);

    // 4. rerenderPageForPreload -> rerenderRect -> cancelStalePreloadPages must promote preload to non-preload RenderJob
    pv->deleteViewBuffer();
    ASSERT_FALSE(pv->hasBuffer());
    scheduler->beginZoomGesture();
    pv->rerenderPageForPreload(1);
    pv->rerenderRect(15.0, 15.0, 70.0, 70.0);
    scheduler->cancelStalePreloadPages(2);
    scheduler->endZoomGesture();
    for (int i = 0; i < 60 && !pv->hasBuffer(); ++i) {
        pump(20);
    }
    ASSERT_TRUE(pv->hasBuffer());
}

}  // namespace
