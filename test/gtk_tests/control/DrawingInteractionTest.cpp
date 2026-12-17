#include <cmath>
#include <iostream>
#include <memory>
#include <utility>
#include <vector>

#include <adwaita.h>
#include <cairo-pdf.h>
#include <config-test.h>
#include <glib/gstdio.h>
#include <gtest/gtest.h>
#include <gtk/gtk.h>

#include "control/Control.h"
#include "control/ScrollHandler.h"
#include "control/ToolHandler.h"
#include "control/actions/ActionDatabase.h"
#include "control/jobs/XournalScheduler.h"
#include "control/layer/LayerController.h"
#include "control/settings/Settings.h"
#include "control/tools/ArrowHandler.h"
#include "control/tools/EditSelection.h"
#include "control/tools/EllipseHandler.h"
#include "control/tools/PdfElemSelection.h"
#include "control/tools/RectangleHandler.h"
#include "control/tools/RulerHandler.h"
#include "control/tools/StrokeHandler.h"
#include "control/tools/TextEditor.h"
#include "control/zoom/ZoomControl.h"
#include "gui/GladeSearchpath.h"
#include "gui/MainWindow.h"
#include "gui/PageView.h"
#include "gui/PdfFloatingToolbox.h"
#include "gui/XournalView.h"
#include "gui/XournalppCursor.h"
#include "gui/inputdevices/BareKeyShortcuts.h"
#include "gui/inputdevices/MouseInputHandler.h"
#include "gui/inputdevices/PositionInputData.h"
#include "gui/scroll/ScrollHandling.h"
#include "gui/toolbarMenubar/model/ColorPalette.h"
#include "gui/widgets/XournalWidget.h"
#include "model/Document.h"
#include "model/Stroke.h"
#include "model/Text.h"
#include "model/XojPage.h"
#include "undo/UndoRedoHandler.h"

namespace {

class InjectedMouse: public MouseInputHandler {
public:
    using MouseInputHandler::MouseInputHandler;
    void press(InputEvent event) {
        deviceClassPressed = true;
        actionStart(event);
    }
    void move(InputEvent event) { actionMotion(event); }
    void release(InputEvent event) {
        deviceClassPressed = false;
        actionEnd(event);
    }
};

class DrawingInteractionTest: public ::testing::Test {
protected:
    void SetUp() override {
        if (!gtk_init_check()) {
            GTEST_SKIP() << "Requires a GTK display";
        }
        adw_init();
        paths.addSearchDirectory(fs::path(PROJECT_BINARY_DIR) / "ui");
        paths.addSearchDirectory(fs::path(PROJECT_SOURCE_DIR) / "ui");
        static int appCounter = 0;
        const std::string appId = "com.github.xournalpp.DrawingInteractionTest.t" + std::to_string(++appCounter);
        app = gtk_application_new(appId.c_str(), G_APPLICATION_NON_UNIQUE);
        GError* regErr = nullptr;
        ASSERT_TRUE(g_application_register(G_APPLICATION(app), nullptr, &regErr))
                << (regErr ? regErr->message : "unknown error");
        control = std::make_unique<Control>(G_APPLICATION(app), &paths);
        control->getSettings()->setAutosaveEnabled(false);
        control->getSettings()->setDrawDirModsEnabled(false);
        control->getSettings()->setSnapGrid(false);
        control->getSettings()->setSnapRotation(false);
        control->getSettings()->setStrokeFilterEnabled(false);
        window = std::make_unique<MainWindow>(&paths, control.get(), app);
        control->initWindow(window.get(), true);
        window->populate(&paths);
        control->openFileWithoutSavingTheCurrentDocument({}, false, -1, [](bool) {});
        page = control->getCurrentPage();
        ASSERT_TRUE(page);
        control->selectTool(TOOL_PEN);
        window->show(nullptr);
        while (g_main_context_iteration(nullptr, false)) {}
        control->getZoomControl()->setZoom(1.0);
        control->getScheduler()->start();
    }

    void TearDown() override {
        if (control) {
            control->clearSelection();
            control->getScheduler()->stop();
            while (g_main_context_iteration(nullptr, false)) {}
        }
        // Keep Control alive while the window's views unregister their listeners.
        window.reset();
        while (g_main_context_iteration(nullptr, false)) {}
        control.reset();
        if (app) {
            g_object_unref(app);
            app = nullptr;
        }
        while (g_main_context_iteration(nullptr, false)) {}
    }

    PositionInputData pos(double x, double y, GdkModifierType state = GdkModifierType(0)) {
        PositionInputData p{};
        p.x = x;
        p.y = y;
        p.pressure = Point::NO_PRESSURE;
        p.state = state;
        return p;
    }

    KeyEvent key(guint keyval, GdkModifierType state = GdkModifierType(0)) { return {keyval, state, nullptr}; }

    GladeSearchpath paths;
    GtkApplication* app = nullptr;
    std::unique_ptr<Control> control;
    std::unique_ptr<MainWindow> window;
    PageRef page;
};

TEST_F(DrawingInteractionTest, selectionCursorTracksHoverPressAndReleaseAcrossTools) {
    auto* view = window->getXournal();
    auto* pageView = view->getViewFor(0);
    auto* cursor = view->getCursor();
    auto* display = gtk_widget_get_display(view->getWidget());
    auto* pointer = gdk_seat_get_pointer(gdk_display_get_default_seat(display));
    InjectedMouse mouse(GTK_XOURNAL(view->getWidget())->input);
    const auto pagePosition = pageView->getPixelPosition();
    InputEvent event;
    event.device = pointer;
    event.deviceClass = INPUT_DEVICE_MOUSE;
    event.deviceId = DeviceId(pointer);
    event.button = 1;
    event.timestamp = 1000;
    event.absolute = {130, 130};
    event.relative = {double(pagePosition.x + 130), double(pagePosition.y + 130)};
    auto expectCursor = [&](const char* name) {
        GdkCursor* current = gtk_widget_get_cursor(view->getWidget());
        ASSERT_NE(current, nullptr) << name;
        EXPECT_STREQ(gdk_cursor_get_name(current), name) << name;
    };
    for (const auto tool: {TOOL_SMART_SELECT, TOOL_SELECT_OBJECT, TOOL_SELECT_RECT, TOOL_TEXT, TOOL_PEN}) {
        SCOPED_TRACE(int(tool));
        control->selectTool(tool);
        auto stroke = std::make_unique<Stroke>();
        stroke->setWidth(2);
        stroke->addPoint(Point(80, 80));
        stroke->addPoint(Point(180, 180));
        auto selection = SelectionFactory::createFromFloatingElement(control.get(), page, page->getSelectedLayer(),
                                                                     pageView, std::move(stroke));
        view->setSelection(selection.release());
        cursor->setInsidePage(true);
        event.state = GdkModifierType(0);
        event.type = MOTION_EVENT;
        mouse.move(event);
        expectCursor("all-scroll");
        auto* moveCursor = gtk_widget_get_cursor(view->getWidget());
        g_object_ref(moveCursor);
        event.relative = {double(pagePosition.x + 80), double(pagePosition.y + 80)};
        mouse.move(event);
        EXPECT_NE(gtk_widget_get_cursor(view->getWidget()), moveCursor);
        g_object_unref(moveCursor);
        event.relative = {double(pagePosition.x + 130), double(pagePosition.y + 130)};
        mouse.move(event);
        expectCursor("all-scroll");
        event.type = BUTTON_PRESS_EVENT;
        mouse.press(event);
        expectCursor("grabbing");
        event.type = BUTTON_RELEASE_EVENT;
        mouse.release(event);
        expectCursor("all-scroll");
        if (tool == TOOL_SMART_SELECT || tool == TOOL_SELECT_RECT || tool == TOOL_SELECT_OBJECT) {
            event.state = GDK_SHIFT_MASK;
            event.type = MOTION_EVENT;
            mouse.move(event);
            expectCursor(tool == TOOL_SELECT_RECT ? "crosshair" : "default");
            event.state = GdkModifierType(0);
            mouse.move(event);
            expectCursor("all-scroll");
        }
        control->clearSelection();
    }
}

TEST_F(DrawingInteractionTest, smartSelectTextCursorStaysInsideTheEditor) {
    control->selectTool(TOOL_SMART_SELECT);
    auto* view = window->getXournal();
    auto* pageView = view->getViewFor(0);
    auto text = std::make_unique<Text>();
    text->setText("Editable text");
    text->setFont(XojFont("Sans", 20));
    text->move(100, 100);
    auto selection = SelectionFactory::createFromFloatingElement(control.get(), page, page->getSelectedLayer(),
                                                                 pageView, std::move(text));
    view->setSelection(selection.release());
    view->getCursor()->setInsidePage(true);
    pageView->onButtonDoublePressEvent(pos(105, 105));
    ASSERT_NE(pageView->getTextEditor(), nullptr);
    pageView->getTextEditor()->mouseReleased();
    auto* display = gtk_widget_get_display(view->getWidget());
    auto expectCursor = [&](const char* name) {
        GdkCursor* current = gtk_widget_get_cursor(view->getWidget());
        ASSERT_NE(current, nullptr) << name;
        EXPECT_STREQ(gdk_cursor_get_name(current), name) << name;
    };
    expectCursor("text");
    pageView->updateHover(pos(105, 105));
    pageView->onMotionNotifyEvent(pos(105, 105));
    expectCursor("text");
    pageView->updateHover(pos(300, 300));
    pageView->onMotionNotifyEvent(pos(300, 300));
    expectCursor("default");
    pageView->updateHover(pos(105, 105));
    expectCursor("text");
    auto press = pos(105, 105);
    press.deviceId = DeviceId(gdk_seat_get_pointer(gdk_display_get_default_seat(display)));
    pageView->onButtonPressEvent(press);
    auto drag = press;
    drag.x = 300;
    drag.y = 300;
    pageView->onMotionNotifyEvent(drag);
    expectCursor("text");
    pageView->onButtonReleaseEvent(drag);
    pageView->updateHover(drag);
    expectCursor("default");
    pageView->updateHover(pos(105, 105));
    pageView->endText();
    expectCursor("default");
}

TEST_F(DrawingInteractionTest, shiftLocksSelectionMovementAndModifiersUpdateWithoutPointerMotion) {
    auto* view = window->getXournal();
    for (double zoom: {0.5, 1.0, 2.0}) {
        SCOPED_TRACE(zoom);
        control->getZoomControl()->setZoom(zoom);
        auto stroke = std::make_unique<Stroke>();
        stroke->setWidth(2);
        stroke->addPoint(Point(100, 100));
        stroke->addPoint(Point(200, 200));
        auto selection = SelectionFactory::createFromFloatingElement(control.get(), page, page->getSelectedLayer(),
                                                                     view->getViewFor(0), std::move(stroke));
        view->setSelection(selection.release());
        auto* selected = view->getSelection();
        const auto start = selected->getSnappedBounds();
        selected->mouseDown(CURSOR_SELECTION_MOVE, 150 * zoom, 150 * zoom);
        selected->mouseMove(180 * zoom, 160 * zoom, false, true);
        EXPECT_NEAR(selected->getSnappedBounds().x, start.x + 30, 1e-8);
        EXPECT_NEAR(selected->getSnappedBounds().y, start.y, 1e-8);
        selected->mouseMove(160 * zoom, 230 * zoom, false, true);
        EXPECT_NEAR(selected->getSnappedBounds().x, start.x + 10, 1e-8);
        EXPECT_NEAR(selected->getSnappedBounds().y, start.y, 1e-8);
        ASSERT_TRUE(view->onKeyReleaseEvent(key(GDK_KEY_Shift_L, GDK_SHIFT_MASK)));
        EXPECT_NEAR(selected->getSnappedBounds().x, start.x + 10, 1e-8);
        EXPECT_NEAR(selected->getSnappedBounds().y, start.y + 80, 1e-8);
        ASSERT_TRUE(view->onKeyPressEvent(key(GDK_KEY_Shift_L)));
        EXPECT_NEAR(selected->getSnappedBounds().x, start.x, 1e-8);
        EXPECT_NEAR(selected->getSnappedBounds().y, start.y + 80, 1e-8);
        selected->mouseMove(90 * zoom, 120 * zoom, false, true);
        EXPECT_NEAR(selected->getSnappedBounds().x, start.x, 1e-8);
        EXPECT_NEAR(selected->getSnappedBounds().y, start.y - 30, 1e-8);
        selected->mouseUp();
        const auto secondStart = selected->getSnappedBounds();
        selected->mouseDown(CURSOR_SELECTION_MOVE, 150 * zoom, 120 * zoom);
        selected->mouseMove(180 * zoom, 130 * zoom, false, true);
        EXPECT_NEAR(selected->getSnappedBounds().x, secondStart.x + 30, 1e-8);
        EXPECT_NEAR(selected->getSnappedBounds().y, secondStart.y, 1e-8);
        selected->mouseUp();
        control->clearSelection();
    }
}

TEST_F(DrawingInteractionTest, shiftMovementPreservesTheLockedCoordinateWithGridSnappingAndAlt) {
    page->setBackgroundType(PageType(PageTypeFormat::Plain));
    auto* view = window->getXournal();
    auto stroke = std::make_unique<Stroke>();
    stroke->setWidth(2);
    stroke->addPoint(Point(103, 107));
    stroke->addPoint(Point(203, 207));
    auto selection = SelectionFactory::createFromFloatingElement(control.get(), page, page->getSelectedLayer(),
                                                                 view->getViewFor(0), std::move(stroke));
    view->setSelection(selection.release());
    auto* selected = view->getSelection();
    const auto start = selected->getSnappedBounds();
    control->getSettings()->setSnapGridSize(20);
    control->getSettings()->setSnapGridTolerance(1);
    control->getSettings()->setSnapGrid(true);
    selected->mouseDown(CURSOR_SELECTION_MOVE, start.x + 5, start.y + 5);
    ASSERT_TRUE(view->onKeyPressEvent(key(GDK_KEY_Shift_L)));
    EXPECT_NEAR(selected->getSnappedBounds().x, start.x, 1e-8);
    EXPECT_NEAR(selected->getSnappedBounds().y, start.y, 1e-8);
    selected->mouseMove(start.x + 41, start.y + 12, false, true);
    EXPECT_NEAR(std::remainder(selected->getSnappedBounds().x, 20), 0, 1e-8);
    EXPECT_NEAR(selected->getSnappedBounds().y, start.y, 1e-8);
    ASSERT_TRUE(view->onKeyPressEvent(key(GDK_KEY_Alt_L, GDK_SHIFT_MASK)));
    EXPECT_NEAR(selected->getSnappedBounds().x, start.x + 36, 1e-8);
    EXPECT_NEAR(selected->getSnappedBounds().y, start.y, 1e-8);
    ASSERT_TRUE(view->onKeyReleaseEvent(key(GDK_KEY_Alt_L, GdkModifierType(GDK_SHIFT_MASK | GDK_ALT_MASK))));
    EXPECT_NEAR(std::remainder(selected->getSnappedBounds().x, 20), 0, 1e-8);
    EXPECT_NEAR(selected->getSnappedBounds().y, start.y, 1e-8);
    selected->mouseUp();
}

TEST_F(DrawingInteractionTest, smartSelectShiftMovementUsesDisplayCoordinatesAndSupportsUndo) {
    control->selectTool(TOOL_SMART_SELECT);
    control->getZoomControl()->setZoom(2);
    auto stroke = std::make_unique<Stroke>();
    stroke->setWidth(2);
    stroke->addPoint(Point(100, 100));
    stroke->addPoint(Point(200, 200));
    page->getSelectedLayer()->addElement(std::move(stroke));
    auto* view = window->getXournal();
    auto* pageView = view->getViewFor(0);
    auto* pointer = gdk_seat_get_pointer(gdk_display_get_default_seat(gtk_widget_get_display(view->getWidget())));
    InjectedMouse mouse(GTK_XOURNAL(view->getWidget())->input);
    const auto pagePosition = pageView->getPixelPosition();
    InputEvent event;
    event.device = pointer;
    event.deviceClass = INPUT_DEVICE_MOUSE;
    event.deviceId = DeviceId(pointer);
    event.button = 1;
    event.timestamp = 1000;
    event.absolute = {260, 260};
    event.relative = {double(pagePosition.x + 260), double(pagePosition.y + 260)};
    event.type = BUTTON_PRESS_EVENT;
    mouse.press(event);
    ASSERT_NE(view->getSelection(), nullptr);
    const auto start = view->getSelection()->getSnappedBounds();
    event.type = MOTION_EVENT;
    event.state = GDK_SHIFT_MASK;
    event.absolute = {360, 290};
    event.relative = {double(pagePosition.x + 360), double(pagePosition.y + 290)};
    mouse.move(event);
    EXPECT_NEAR(view->getSelection()->getSnappedBounds().x, start.x + 50, 1e-8);
    EXPECT_NEAR(view->getSelection()->getSnappedBounds().y, start.y, 1e-8);
    event.type = BUTTON_RELEASE_EVENT;
    mouse.release(event);
    control->clearSelection();
    ASSERT_TRUE(control->getUndoRedoHandler()->canUndo());
    control->getUndoRedoHandler()->undo();
    auto elements = page->getSelectedLayer()->getElementsView();
    ASSERT_EQ(elements.size(), 1);
    const auto* restored = dynamic_cast<const Stroke*>(elements.front());
    ASSERT_NE(restored, nullptr);
    EXPECT_NEAR(restored->getPoint(0).x, 100, 1e-8);
    EXPECT_NEAR(restored->getPoint(0).y, 100, 1e-8);
    control->getUndoRedoHandler()->redo();
    const auto redoneElements = page->getSelectedLayer()->getElementsView();
    const auto* moved = dynamic_cast<const Stroke*>(redoneElements.front());
    ASSERT_NE(moved, nullptr);
    EXPECT_NEAR(moved->getPoint(0).x, 150, 1e-8);
    EXPECT_NEAR(moved->getPoint(0).y, 100, 1e-8);
}

TEST_F(DrawingInteractionTest, smartSelectShiftRectangleStillAddsToTheExistingSelection) {
    control->selectTool(TOOL_SMART_SELECT);
    auto* view = window->getXournal();
    auto* pageView = view->getViewFor(0);
    auto first = std::make_unique<Stroke>();
    first->addPoint(Point(100, 100));
    first->addPoint(Point(150, 150));
    auto selection = SelectionFactory::createFromFloatingElement(control.get(), page, page->getSelectedLayer(),
                                                                 pageView, std::move(first));
    view->setSelection(selection.release());
    auto second = std::make_unique<Stroke>();
    second->addPoint(Point(300, 300));
    second->addPoint(Point(350, 350));
    page->getSelectedLayer()->addElement(std::move(second));
    auto press = pos(280, 280, GDK_SHIFT_MASK);
    press.deviceId =
            DeviceId(gdk_seat_get_pointer(gdk_display_get_default_seat(gtk_widget_get_display(view->getWidget()))));
    pageView->onButtonPressEvent(press);
    auto drag = press;
    drag.x = 370;
    drag.y = 370;
    pageView->onMotionNotifyEvent(drag);
    pageView->onButtonReleaseEvent(drag);
    ASSERT_NE(view->getSelection(), nullptr);
    EXPECT_EQ(view->getSelection()->getElementsView().size(), 2);
}

TEST_F(DrawingInteractionTest, rectangleModifiersChangeTheLivePreview) {
    RectangleHandler shape(control.get(), page);
    shape.onButtonPressEvent(pos(100, 100), 1);
    shape.onMotionNotifyEvent(pos(140, 120), 1);
    EXPECT_DOUBLE_EQ(shape.getShape()[2].x, 140);
    EXPECT_DOUBLE_EQ(shape.getShape()[2].y, 120);
    shape.onKeyPressEvent(key(GDK_KEY_Shift_L));
    EXPECT_DOUBLE_EQ(shape.getShape()[2].y, 140);
    shape.onKeyPressEvent(key(GDK_KEY_Alt_L, GDK_SHIFT_MASK));
    EXPECT_DOUBLE_EQ(shape.getShape().front().x, 60);
    EXPECT_DOUBLE_EQ(shape.getShape().front().y, 60);
    shape.onKeyReleaseEvent(key(GDK_KEY_Shift_L, GdkModifierType(GDK_SHIFT_MASK | GDK_ALT_MASK)));
    EXPECT_DOUBLE_EQ(shape.getShape().front().y, 80);
    shape.onSequenceCancelEvent();
}

TEST_F(DrawingInteractionTest, centeredCircleFitsItsDragBox) {
    EllipseHandler shape(control.get(), page);
    shape.onButtonPressEvent(pos(100, 100), 1);
    shape.onMotionNotifyEvent(pos(140, 120, GdkModifierType(GDK_SHIFT_MASK | GDK_ALT_MASK)), 1);
    const auto& points = shape.getShape();
    EXPECT_DOUBLE_EQ(points.front().x, 140);
    EXPECT_DOUBLE_EQ(points.front().y, 100);
    auto ymin = points.front().y, ymax = ymin;
    for (const auto& p: points) {
        ymin = std::min(ymin, p.y);
        ymax = std::max(ymax, p.y);
    }
    EXPECT_DOUBLE_EQ(ymin, 60);
    EXPECT_DOUBLE_EQ(ymax, 140);
    shape.onSequenceCancelEvent();
}

TEST_F(DrawingInteractionTest, linesSnapToDiagonalAndSupportCenteredDrawing) {
    RulerHandler shape(control.get(), page);
    shape.onButtonPressEvent(pos(100, 100), 1);
    shape.onMotionNotifyEvent(pos(140, 130, GdkModifierType(GDK_SHIFT_MASK | GDK_ALT_MASK)), 1);
    const auto& points = shape.getShape();
    EXPECT_NEAR(points[1].x - 100, points[1].y - 100, 1e-8);
    EXPECT_NEAR((points[0].x + points[1].x) / 2, 100, 1e-8);
    EXPECT_NEAR((points[0].y + points[1].y) / 2, 100, 1e-8);
    shape.onSequenceCancelEvent();
}

TEST_F(DrawingInteractionTest, spaceMovesTheUnfinishedRectangleWithoutResizing) {
    RectangleHandler shape(control.get(), page);
    shape.onButtonPressEvent(pos(100, 100), 1);
    shape.onMotionNotifyEvent(pos(140, 120), 1);
    ASSERT_TRUE(shape.onKeyPressEvent(key(GDK_KEY_space)));
    shape.onMotionNotifyEvent(pos(150, 135), 1);
    EXPECT_DOUBLE_EQ(shape.getShape().front().x, 110);
    EXPECT_DOUBLE_EQ(shape.getShape().front().y, 115);
    EXPECT_DOUBLE_EQ(shape.getShape()[2].x, 150);
    EXPECT_DOUBLE_EQ(shape.getShape()[2].y, 135);
    shape.onKeyReleaseEvent(key(GDK_KEY_space));
    shape.onMotionNotifyEvent(pos(160, 145), 1);
    EXPECT_DOUBLE_EQ(shape.getShape().front().x, 110);
    EXPECT_DOUBLE_EQ(shape.getShape()[2].x, 160);
    shape.onSequenceCancelEvent();
}

TEST_F(DrawingInteractionTest, escapeCancelsWithoutAnUndoEntryEvenAfterPointerRelease) {
    RectangleHandler shape(control.get(), page);
    shape.onButtonPressEvent(pos(100, 100), 1);
    shape.onMotionNotifyEvent(pos(140, 120), 1);
    ASSERT_TRUE(shape.onKeyPressEvent(key(GDK_KEY_Escape)));
    shape.onMotionNotifyEvent(pos(180, 180), 1);
    shape.onButtonReleaseEvent(pos(180, 180), 1);
    EXPECT_TRUE(shape.getShape().empty());
    EXPECT_TRUE(page->getSelectedLayer()->getElementsView().size() == 0);
    EXPECT_FALSE(control->getUndoRedoHandler()->canUndo());
}

TEST_F(DrawingInteractionTest, completedShapeIsOneUndoStep) {
    RectangleHandler shape(control.get(), page);
    shape.onButtonPressEvent(pos(100, 100), 1);
    shape.onMotionNotifyEvent(pos(140, 120), 1);
    shape.onButtonReleaseEvent(pos(150, 130), 1);
    ASSERT_EQ(page->getSelectedLayer()->getElementsView().size(), 1);
    control->getUndoRedoHandler()->undo();
    EXPECT_TRUE(page->getSelectedLayer()->getElementsView().size() == 0);
    EXPECT_FALSE(control->getUndoRedoHandler()->canUndo());
}

TEST_F(DrawingInteractionTest, shiftClickConnectsAtTheSelectedWidthAndSupportsUndo) {
    StraightLineConstraintState state;
    {
        StrokeHandler first(control.get(), page, state);
        first.onButtonPressEvent(pos(100, 100), 1);
        first.onButtonReleaseEvent(pos(100, 100), 1);
    }
    {
        StrokeHandler line(control.get(), page, state);
        line.onButtonPressEvent(pos(150, 130, GDK_SHIFT_MASK), 1);
        line.onButtonReleaseEvent(pos(150, 130, GDK_SHIFT_MASK), 1);
    }
    ASSERT_EQ(page->getSelectedLayer()->getElementsView().size(), 2);
    const auto* stroke = dynamic_cast<const Stroke*>(page->getSelectedLayer()->getElementsView().back());
    ASSERT_NE(stroke, nullptr);
    ASSERT_EQ(stroke->getPointCount(), 2);
    EXPECT_DOUBLE_EQ(stroke->getPoint(0).x, 100);
    EXPECT_DOUBLE_EQ(stroke->getPoint(1).x, 150);
    EXPECT_DOUBLE_EQ(stroke->getPoint(1).y, 130);
    EXPECT_FALSE(stroke->hasPressure());
    control->getUndoRedoHandler()->undo();
    EXPECT_EQ(page->getSelectedLayer()->getElementsView().size(), 1);
}

TEST_F(DrawingInteractionTest, heldSpaceAndWidthShortcutsPreserveTheTool) {
    auto* view = window->getXournal();
    const auto before = control->getToolHandler()->getToolType();
    const auto size = control->getToolHandler()->getSize();
    ASSERT_TRUE(view->onKeyPressEvent(key(GDK_KEY_space)));
    EXPECT_TRUE(view->isSpacePanHeld());
    EXPECT_EQ(control->getToolHandler()->getToolType(), before);
    ASSERT_TRUE(view->onKeyReleaseEvent(key(GDK_KEY_space)));
    EXPECT_FALSE(view->isSpacePanHeld());
    view->onKeyPressEvent(key(GDK_KEY_bracketright));
    EXPECT_EQ(control->getToolHandler()->getSize(), std::min(int(size) + 1, int(TOOL_SIZE_VERY_THICK)));
    view->releaseSpacePan();
}

TEST_F(DrawingInteractionTest, bareKeysSelectToolsAndChangeDrawingState) {
    auto* canvas = window->getXournal()->getWidget();
    ASSERT_TRUE(gtk_widget_grab_focus(canvas));
    auto* tools = control->getToolHandler();
    const auto press = [&](guint keyval, GdkModifierType state = GdkModifierType(0)) {
        return xoj::keys::handleBareKey(control.get(), keyval, state);
    };
    const std::pair<guint, ToolType> toolKeys[] = {
            {GDK_KEY_v, TOOL_SMART_SELECT}, {GDK_KEY_g, TOOL_HAND},
            {GDK_KEY_h, TOOL_HIGHLIGHTER},  {GDK_KEY_e, TOOL_ERASER},
            {GDK_KEY_t, TOOL_TEXT},         {GDK_KEY_m, TOOL_LATEX},
            {GDK_KEY_i, TOOL_IMAGE},        {GDK_KEY_l, TOOL_LASER_POINTER_PEN},
            {GDK_KEY_p, TOOL_PEN},
    };
    for (const auto& [keyval, tool]: toolKeys) {
        EXPECT_TRUE(press(keyval)) << keyval;
        EXPECT_EQ(tools->getToolType(), tool);
    }
    EXPECT_FALSE(press(GDK_KEY_h, GDK_CONTROL_MASK));
    EXPECT_FALSE(press(GDK_KEY_H, GDK_SHIFT_MASK));
    EXPECT_EQ(tools->getToolType(), TOOL_PEN);

    EXPECT_TRUE(press(GDK_KEY_r));
    EXPECT_EQ(tools->getDrawingType(), DRAWING_TYPE_RECTANGLE);
    EXPECT_TRUE(press(GDK_KEY_o));
    EXPECT_EQ(tools->getDrawingType(), DRAWING_TYPE_ELLIPSE);
    EXPECT_TRUE(press(GDK_KEY_a));
    EXPECT_EQ(tools->getDrawingType(), DRAWING_TYPE_ARROW);
    EXPECT_TRUE(press(GDK_KEY_p));
    EXPECT_EQ(tools->getDrawingType(), DRAWING_TYPE_DEFAULT);

    const auto& palette = control->getPalette();
    for (guint i = 0; i < 10; ++i) {
        EXPECT_TRUE(press(GDK_KEY_0 + (i + 1) % 10));
        EXPECT_EQ(tools->getColorMaskAlpha(), palette.getColorAt(i % palette.size()).getColor());
    }
    tools->setSize(TOOL_SIZE_VERY_FINE);
    EXPECT_TRUE(press(GDK_KEY_bracketleft));
    EXPECT_EQ(tools->getSize(), TOOL_SIZE_VERY_FINE);
    EXPECT_TRUE(press(GDK_KEY_bracketright));
    EXPECT_EQ(tools->getSize(), TOOL_SIZE_FINE);
    tools->setSize(TOOL_SIZE_VERY_THICK);
    EXPECT_TRUE(press(GDK_KEY_bracketright));
    EXPECT_EQ(tools->getSize(), TOOL_SIZE_VERY_THICK);

    const bool wasFilled = tools->getFill() != -1;
    EXPECT_TRUE(press(GDK_KEY_f));
    EXPECT_NE(tools->getFill() != -1, wasFilled);
    EXPECT_TRUE(press(GDK_KEY_f));
    EXPECT_EQ(tools->getFill() != -1, wasFilled);
}

TEST_F(DrawingInteractionTest, bareQuestionMarkDispatchesTheOptionalShortcutSheetAction) {
    auto* view = window->getXournal();
    ASSERT_TRUE(gtk_widget_grab_focus(view->getWidget()));
    auto* actions = G_ACTION_MAP(window->getWindow());
    g_action_map_remove_action(actions, "show-shortcuts");
    EXPECT_FALSE(view->onKeyPressEvent(key(GDK_KEY_question, GDK_SHIFT_MASK)));
    bool activated = false;
    auto* action = g_simple_action_new("show-shortcuts", nullptr);
    g_signal_connect(action, "activate",
                     G_CALLBACK(+[](GSimpleAction*, GVariant*, gpointer data) { *static_cast<bool*>(data) = true; }),
                     &activated);
    g_action_map_add_action(actions, G_ACTION(action));
    g_object_unref(action);

    EXPECT_TRUE(view->onKeyPressEvent(key(GDK_KEY_question, GDK_SHIFT_MASK)));
    EXPECT_TRUE(activated);
    g_action_map_remove_action(actions, "show-shortcuts");
}

TEST_F(DrawingInteractionTest, bareKeysRespectTextAndSearchFocus) {
    auto* view = window->getXournal();
    ASSERT_TRUE(gtk_widget_grab_focus(view->getWidget()));
    auto* pageView = view->getViewFor(0);
    ASSERT_TRUE(view->onKeyPressEvent(key(GDK_KEY_t)));
    pageView->onButtonPressEvent(pos(120, 120));
    pageView->onButtonReleaseEvent(pos(120, 120));
    ASSERT_NE(control->getTextEditor(), nullptr);
    EXPECT_FALSE(xoj::keys::handleBareKey(control.get(), GDK_KEY_p, GdkModifierType(0)));
    EXPECT_STREQ(gtk_label_get_text(GTK_LABEL(window->get("statusHint"))), "Esc finish · Ctrl+B bold");
    view->onKeyPressEvent(key(GDK_KEY_Escape));
    ASSERT_EQ(control->getTextEditor(), nullptr);

    control->getActionDatabase()->fireActivateAction(Action::SEARCH);
    EXPECT_FALSE(xoj::keys::handleBareKey(control.get(), GDK_KEY_p, GdkModifierType(0)));
    EXPECT_EQ(control->getToolHandler()->getToolType(), TOOL_TEXT);
}

TEST_F(DrawingInteractionTest, statusLineReportsToolPageLayerAndZoom) {
    auto* view = window->getXournal();
    ASSERT_TRUE(gtk_widget_grab_focus(view->getWidget()));
    ASSERT_TRUE(view->onKeyPressEvent(key(GDK_KEY_g)));
    EXPECT_STREQ(gtk_label_get_text(GTK_LABEL(window->get("statusTool"))), "Hand");
    EXPECT_STREQ(gtk_label_get_text(GTK_LABEL(window->get("statusHint"))), "Drag to pan");
    EXPECT_STREQ(gtk_button_get_label(GTK_BUTTON(window->get("statusPage"))), "Page 1 of 1");

    auto* zoom = control->getZoomControl();
    zoom->setZoom(zoom->getZoom100Value() * 1.25);
    EXPECT_STREQ(gtk_button_get_label(GTK_BUTTON(window->get("statusZoom"))), "125%");

    control->getActionDatabase()->fireActivateAction(Action::NEW_PAGE_AFTER);
    control->getScrollHandler()->scrollToPage(1);
    EXPECT_STREQ(gtk_button_get_label(GTK_BUTTON(window->get("statusPage"))), "Page 2 of 2");

    auto* layerBox = gtk_widget_get_first_child(window->get("statusLayer"));
    auto* layerMenu = GTK_MENU_BUTTON(gtk_widget_get_first_child(layerBox));
    auto* layerName = GTK_LABEL(gtk_menu_button_get_child(layerMenu));
    control->getLayerController()->setCurrentLayerName("Notes");
    EXPECT_STREQ(gtk_label_get_text(layerName), "Notes");
}

TEST_F(DrawingInteractionTest, pdfColorControlsDoNotChangeTheSelectedTool) {
    control->selectTool(TOOL_SMART_SELECT);
    const auto penColor = control->getToolHandler()->getTool(TOOL_PEN).getColor();
    const GdkRGBA blue{0.1f, 0.3f, 0.9f, 1.0f};
    auto* swatch = window->get("pdfTbHighlightColor");
    gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(swatch), &blue);
    EXPECT_EQ(control->getToolHandler()->getToolType(), TOOL_SMART_SELECT);
    EXPECT_EQ(control->getToolHandler()->getTool(TOOL_HIGHLIGHTER).getColor().blue, 230);
    EXPECT_EQ(control->getToolHandler()->getTool(TOOL_PEN).getColor(), penColor);
}

TEST_F(DrawingInteractionTest, existingHighlightCanBeRecoloredWithoutReselectingPdfText) {
    control->selectTool(TOOL_SMART_SELECT);
    auto highlight = std::make_unique<Stroke>();
    highlight->setToolType(StrokeTool::HIGHLIGHTER);
    highlight->setColor(Colors::yellow);
    highlight->setFill(80);
    highlight->setWidth(12);
    highlight->addPoint(Point(80, 80));
    highlight->addPoint(Point(180, 80));
    const auto* raw = highlight.get();
    control->getDocument()->lock();
    page->getSelectedLayer()->addElement(std::move(highlight));
    control->getDocument()->unlock();
    page->fireElementChanged(raw);
    auto* view = window->getXournal();
    auto selected = SelectionFactory::createFromElementOnActiveLayer(control.get(), page, view->getViewFor(0), raw);
    view->setSelection(selected.release());
    window->getPdfToolbox()->showForObjectSelection(100, 100);
    EXPECT_FALSE(window->getPdfToolbox()->isHidden());
    EXPECT_FALSE(gtk_widget_get_visible(window->get("pdfTbTextActions")));
    auto* swatch = window->get("pdfTbHighlightColor");
    const GdkRGBA green{0, 1, 0, 1};
    gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(swatch), &green);
    EXPECT_EQ(raw->getColor(), Color(0, 255, 0));
    EXPECT_EQ(raw->getFill(), 80);
    EXPECT_EQ(control->getToolHandler()->getToolType(), TOOL_SMART_SELECT);
    control->clearSelection();
    control->getUndoRedoHandler()->undo();
    EXPECT_EQ(raw->getColor(), Colors::yellow);
}

TEST_F(DrawingInteractionTest, temporaryPanDoesNotCreateInkThroughTheInputPipeline) {
    window->show(nullptr);
    while (g_main_context_iteration(nullptr, false)) {}
    auto* view = window->getXournal();
    InjectedMouse mouse(GTK_XOURNAL(view->getWidget())->input);
    auto* pointer = gdk_seat_get_pointer(gdk_display_get_default_seat(gtk_widget_get_display(view->getWidget())));
    InputEvent event;
    event.device = pointer;
    event.deviceClass = INPUT_DEVICE_MOUSE;
    event.deviceId = DeviceId(pointer);
    event.button = 1;
    event.timestamp = 1000;
    event.absolute = {200, 200};
    event.relative = {200, 200};
    event.type = BUTTON_PRESS_EVENT;
    view->onKeyPressEvent(key(GDK_KEY_space));
    mouse.press(event);
    event.type = MOTION_EVENT;
    event.absolute.y -= 40;
    event.relative.y -= 40;
    event.timestamp += 20;
    mouse.move(event);
    // Real input returns to GTK's main loop before the input handler is destroyed.
    while (g_main_context_iteration(nullptr, false)) {}
    view->onKeyReleaseEvent(key(GDK_KEY_space));
    event.type = BUTTON_RELEASE_EVENT;
    mouse.release(event);
    EXPECT_TRUE(page->getSelectedLayer()->getElementsView().size() == 0);
    EXPECT_EQ(control->getToolHandler()->getToolType(), TOOL_PEN);
    EXPECT_FALSE(view->isSpacePanHeld());
}

TEST_F(DrawingInteractionTest, shiftClickInkTakesPrecedenceOverOptionalTapSelection) {
    auto* view = window->getXournal();
    InjectedMouse mouse(GTK_XOURNAL(view->getWidget())->input);
    auto* pointer = gdk_seat_get_pointer(gdk_display_get_default_seat(gtk_widget_get_display(view->getWidget())));
    const auto pagePosition = view->getViewFor(0)->getPixelPosition();
    InputEvent event;
    event.device = pointer;
    event.deviceClass = INPUT_DEVICE_MOUSE;
    event.deviceId = DeviceId(pointer);
    event.button = 1;
    event.timestamp = 1000;
    event.absolute = {100, 100};
    event.relative = {double(pagePosition.x + 100), double(pagePosition.y + 100)};
    event.type = BUTTON_PRESS_EVENT;
    mouse.press(event);
    event.type = BUTTON_RELEASE_EVENT;
    event.timestamp += 20;
    mouse.release(event);
    ASSERT_EQ(page->getSelectedLayer()->getElementsView().size(), 1);
    control->getSettings()->setStrokeFilterEnabled(true);
    event.state = GDK_SHIFT_MASK;
    event.absolute = {150, 130};
    event.relative = {double(pagePosition.x + 150), double(pagePosition.y + 130)};
    event.timestamp += 1000;
    event.type = BUTTON_PRESS_EVENT;
    mouse.press(event);
    event.type = BUTTON_RELEASE_EVENT;
    event.timestamp += 20;
    mouse.release(event);
    EXPECT_EQ(page->getSelectedLayer()->getElementsView().size(), 2);
}

TEST_F(DrawingInteractionTest, pdfScrollZoomAndInkStress) {
    gchar* filename = nullptr;
    const int fd = g_file_open_tmp("xopp-interaction-XXXXXX.pdf", &filename, nullptr);
    ASSERT_GE(fd, 0);
    g_close(fd, nullptr);
    auto* surface = cairo_pdf_surface_create(filename, 595, 842);
    auto* cr = cairo_create(surface);
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 10);
    for (int p = 0; p < 30; ++p) {
        for (int line = 0; line < 60; ++line) {
            cairo_move_to(cr, 40, 40 + 12 * line);
            cairo_show_text(cr, "Dense lecture PDF: selection, annotation, scrolling and rendering.");
        }
        cairo_show_page(cr);
    }
    cairo_destroy(cr);
    cairo_surface_destroy(surface);
    bool loaded = false;
    control->openFileWithoutSavingTheCurrentDocument(fs::path(filename), false, 0, [&](bool ok) { loaded = ok; });
    ASSERT_TRUE(loaded);
    auto* view = window->getXournal();
    std::vector<double> pageReadyMs;
    for (size_t p: {0U, 15U, 29U, 5U, 20U, 0U}) {
        const auto start = g_get_monotonic_time();
        view->scrollTo(p);
        const auto deadline = start + 5 * G_TIME_SPAN_SECOND;
        auto* target = view->getViewFor(p);
        while (!target->hasBuffer() && g_get_monotonic_time() < deadline) {
            while (g_main_context_iteration(nullptr, false)) {}
            g_usleep(1000);
        }
        ASSERT_TRUE(target->hasBuffer());
        pageReadyMs.push_back(double(g_get_monotonic_time() - start) / 1000);
    }
    auto* zoom = control->getZoomControl();
    control->getScheduler()->beginZoomGesture();
    zoom->startZoomSequence({200, 200});
    for (int i = 1; i <= 10; ++i) {
        zoom->zoomSequenceChange(1.0 + 0.05 * i, true, {2, 1});
    }
    zoom->endZoomSequence();
    control->getScheduler()->endZoomGesture();
    control->selectTool(TOOL_PEN);
    control->getToolHandler()->setDrawingType(DRAWING_TYPE_DEFAULT);
    auto* pageView = view->getViewFor(view->getCurrentPage());
    const double currentZoom = view->getZoom();
    auto press = pos(100 * currentZoom, 100 * currentZoom);
    pageView->onButtonPressEvent(press);
    double maximumDispatchUs = 0;
    for (int i = 1; i <= 200; ++i) {
        auto sample = pos((100 + i) * currentZoom, (100 + 5 * std::sin(i * 0.1)) * currentZoom);
        const auto start = g_get_monotonic_time();
        pageView->onMotionNotifyEvent(sample);
        maximumDispatchUs = std::max(maximumDispatchUs, double(g_get_monotonic_time() - start));
        if (i % 20 == 0) {
            while (g_main_context_iteration(nullptr, false)) {}
        }
    }
    pageView->onButtonReleaseEvent(pos(300 * currentZoom, 100 * currentZoom));
    EXPECT_EQ(pageView->getPage()->getSelectedLayer()->getElementsView().size(), 1);
    std::sort(pageReadyMs.begin(), pageReadyMs.end());
    std::cout << "XOPP_INTERACTION_RESULT {\"pages\":30,\"page_ready_median_ms\":" << pageReadyMs[3]
              << ",\"page_ready_max_ms\":" << pageReadyMs.back() << ",\"pen_dispatch_max_us\":" << maximumDispatchUs
              << "}\n";
    g_unlink(filename);
    g_free(filename);
}

TEST_F(DrawingInteractionTest, pdfTextCanBeHighlightedInAChosenColorWithoutLeavingSmartSelect) {
    bool loaded = false;
    control->openFileWithoutSavingTheCurrentDocument(
            fs::path(GET_TESTFILE(u8"packaged_xopp/pdfBackground/old.xopp.bg.pdf")), false, 0,
            [&](bool ok) { loaded = ok; });
    ASSERT_TRUE(loaded);
    control->selectTool(TOOL_SMART_SELECT);
    const auto penColor = control->getToolHandler()->getTool(TOOL_PEN).getColor();
    auto* toolbox = window->getPdfToolbox();
    toolbox->newSelection(55, 60);
    auto* selected = toolbox->getSelection();
    selected->setToolType(TOOL_SELECT_PDF_TEXT_LINEAR);
    selected->currentPos(250, 80, XojPdfPageSelectionStyle::Linear);
    ASSERT_TRUE(selected->finalizeSelectionAndRepaint(XojPdfPageSelectionStyle::Linear));
    toolbox->show(200, 200);
    auto* swatch = window->get("pdfTbHighlightColor");
    const GdkRGBA pink{1, 0, 1, 1};
    gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(swatch), &pink);
    EXPECT_FALSE(toolbox->hasSelection());
    const auto elements = control->getCurrentPage()->getSelectedLayer()->getElementsView();
    ASSERT_GT(elements.size(), 0);
    EXPECT_EQ(elements.front()->getColor(), Color(255, 0, 255));
    EXPECT_EQ(control->getToolHandler()->getToolType(), TOOL_SMART_SELECT);
    EXPECT_EQ(control->getToolHandler()->getTool(TOOL_PEN).getColor(), penColor);
    control->getUndoRedoHandler()->undo();
    EXPECT_EQ(control->getCurrentPage()->getSelectedLayer()->getElementsView().size(), 0);
}

TEST_F(DrawingInteractionTest, presetColorHighlightsPdfTextInOneClickAndSupportsUndo) {
    bool loaded = false;
    control->openFileWithoutSavingTheCurrentDocument(
            fs::path(GET_TESTFILE(u8"packaged_xopp/pdfBackground/old.xopp.bg.pdf")), false, 0,
            [&](bool ok) { loaded = ok; });
    ASSERT_TRUE(loaded);
    control->selectTool(TOOL_SMART_SELECT);
    const auto penColor = control->getToolHandler()->getTool(TOOL_PEN).getColor();
    auto* toolbox = window->getPdfToolbox();
    toolbox->newSelection(55, 60);
    auto* selected = toolbox->getSelection();
    selected->setToolType(TOOL_SELECT_PDF_TEXT_LINEAR);
    selected->currentPos(250, 80, XojPdfPageSelectionStyle::Linear);
    ASSERT_TRUE(selected->finalizeSelectionAndRepaint(XojPdfPageSelectionStyle::Linear));
    toolbox->show(200, 200);
    ASSERT_TRUE(gtk_widget_get_visible(window->get("pdfTbTextActions")));
    g_signal_emit_by_name(window->get("pdfTbPresetBlue"), "clicked");
    EXPECT_FALSE(toolbox->hasSelection());
    const auto elements = control->getCurrentPage()->getSelectedLayer()->getElementsView();
    ASSERT_GT(elements.size(), 0);
    EXPECT_EQ(elements.front()->getColor(), Color(116, 192, 252));
    EXPECT_EQ(control->getToolHandler()->getToolType(), TOOL_SMART_SELECT);
    EXPECT_EQ(control->getToolHandler()->getTool(TOOL_PEN).getColor(), penColor);
    control->getUndoRedoHandler()->undo();
    EXPECT_EQ(control->getCurrentPage()->getSelectedLayer()->getElementsView().size(), 0);
}

}  // namespace
