/*
 * Xournal++
 *
 * Phase C3 GTK integration tests for input devices, eyedropper routing,
 * tool lifetimes, TextEditor, ImageHandler, GeometryTool, and ShapeRecognizer.
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include <adwaita.h>
#include <cairo.h>
#include <config-test.h>
#include <gdk/gdkkeysyms.h>
#include <gtest/gtest.h>
#include <gtk/gtk.h>

#include "control/Control.h"
#include "control/SetsquareController.h"
#include "control/ToolEnums.h"
#include "control/ToolHandler.h"
#include "control/actions/ActionDatabase.h"
#include "control/jobs/XournalScheduler.h"
#include "control/layer/LayerController.h"
#include "control/settings/ButtonConfig.h"
#include "control/settings/Settings.h"
#include "control/settings/SettingsEnums.h"
#include "control/tools/EditSelection.h"
#include "control/tools/ImageHandler.h"
#include "control/tools/StrokeHandler.h"
#include "control/tools/TextEditor.h"
#include "control/zoom/ZoomControl.h"
#include "enums/Action.enum.h"
#include "gui/GladeSearchpath.h"
#include "gui/Layout.h"
#include "gui/MainWindow.h"
#include "gui/PageView.h"
#include "gui/XournalView.h"
#include "gui/inputdevices/DeviceId.h"
#include "gui/inputdevices/GeometryToolInputHandler.h"
#include "gui/inputdevices/InputContext.h"
#include "gui/inputdevices/InputEvents.h"
#include "gui/inputdevices/MouseInputHandler.h"
#include "gui/inputdevices/PositionInputData.h"
#include "gui/inputdevices/TouchDrawingInputHandler.h"
#include "gui/scroll/ScrollHandling.h"
#include "gui/widgets/XournalWidget.h"
#include "model/Document.h"
#include "model/GeometryTool.h"
#include "model/Image.h"
#include "model/Layer.h"
#include "model/Point.h"
#include "model/Stroke.h"
#include "model/Text.h"
#include "model/XojPage.h"
#include "undo/UndoRedoHandler.h"
#include "util/Color.h"
#include "util/Matrix.h"
#include "util/Point.h"

#include "filesystem.h"

struct TextEditorTestPeer {
    static void commitString(TextEditor* te, const char* str) {
        TextEditor::iMCommitCallback(te->imContext.get(), str, te);
    }
    static void insertPasted(TextEditor* te, const char* str) { te->insertPastedText(str); }
    static void moveCursorToEnd(TextEditor* te) {
        GtkTextIter endIter;
        gtk_text_buffer_get_end_iter(te->buffer.get(), &endIter);
        te->moveCursorIterator(&endIter, false);
    }
    static void jumpLines(TextEditor* te, GtkTextIter* iter, int count) { te->jumpALine(iter, count); }
    static GtkTextBuffer* buffer(const TextEditor* te) { return te->buffer.get(); }
    static const std::optional<XojFont>& typingFont(const TextEditor* te) { return te->typingFont; }
    static const std::optional<Color>& typingColor(const TextEditor* te) { return te->typingColor; }
    static size_t historySize(const TextEditor* te) { return te->textEditHistory.size(); }
    static void prepareHistory(TextEditor* te) { te->prepareTextEditHistory(); }
    static void recordHistory(TextEditor* te) { te->recordTextEditHistory(); }
};

namespace {

std::string makePngBytes(int width, int height) {
    std::string out;
    cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
    cairo_surface_write_to_png_stream(
            surf,
            +[](void* closure, const unsigned char* data, unsigned int length) -> cairo_status_t {
                static_cast<std::string*>(closure)->append(reinterpret_cast<const char*>(data), length);
                return CAIRO_STATUS_SUCCESS;
            },
            &out);
    cairo_surface_destroy(surf);
    return out;
}

class PhaseC3InputToolsTest: public ::testing::Test {
protected:
    void SetUp() override {
        if (!gtk_init_check()) {
            GTEST_SKIP() << "Requires a GTK display";
        }
        adw_init();
        paths.addSearchDirectory(fs::path(PROJECT_BINARY_DIR) / "ui");
        paths.addSearchDirectory(fs::path(PROJECT_SOURCE_DIR) / "ui");
        static int appCounter = 0;
        const std::string appId = "com.github.xournalpp.PhaseC3Test.t" + std::to_string(++appCounter);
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
        settings->setInputSystemDrawOutsideWindowEnabled(false);
        window = std::make_unique<MainWindow>(&paths, control.get(), app);
        control->initWindow(window.get(), true);
        window->populate(&paths);
        control->openFileWithoutSavingTheCurrentDocument({}, false, -1, [](bool) {});
        ASSERT_TRUE(control->getCurrentPage());
        window->show(nullptr);
        pump(50);
        control->getZoomControl()->setZoom(1.0);
        control->getScheduler()->start();
        auto* xv = window->getXournal();
        for (int i = 0; i < 100; ++i) {
            pump(20);
            auto* pv0 = xv ? xv->getViewFor(0) : nullptr;
            auto* xournalWidget = xv ? GTK_XOURNAL(xv->getWidget()) : nullptr;
            if (pv0 && xournalWidget && xournalWidget->layout &&
                gtk_widget_get_width(xv->getWidget()) > 0 && pv0->getDisplayWidth() > 0) {
                const auto pos = pv0->getPixelPosition();
                if (xournalWidget->layout->getPageViewAt(pos.x + 50, pos.y + 50) == pv0) {
                    break;
                }
            }
        }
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
            pump(30);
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

    GdkDevice* getDefaultPointer() const {
        GdkSeat* seat = gdk_display_get_default_seat(gtk_widget_get_display(window->getWindow()));
        return seat ? gdk_seat_get_pointer(seat) : nullptr;
    }

    GladeSearchpath paths;
    GtkApplication* app = nullptr;
    std::unique_ptr<Control> control;
    std::unique_ptr<MainWindow> window;
};

TEST_F(PhaseC3InputToolsTest, PenInputHandlerLeaveScrollTimerCancelsCleanlyOnEnterEndAndTeardown) {
    auto* xv = window->getXournal();
    auto* input = GTK_XOURNAL(xv->getWidget())->input;
    ASSERT_NE(input, nullptr);
    auto* mouse = input->getMouseHandlerForTest();
    ASSERT_NE(mouse, nullptr);

    GdkDevice* pointer = getDefaultPointer();
    control->selectTool(TOOL_SELECT_RECT);  // Single-page tool so leave-window starts auto-scroll timer

    auto* pv0 = xv->getViewFor(0);
    ASSERT_NE(pv0, nullptr);
    const auto pvPos = pv0->getPixelPosition();
    ASSERT_EQ(GTK_XOURNAL(xv->getWidget())->layout->getPageViewAt(pvPos.x + 50, pvPos.y + 50), pv0);
    const auto scroll = xv->getScrollHandling()->getPosition();
    const xoj::util::Point<double> inPageWidget{pvPos.x - scroll.x + 50.0, pvPos.y - scroll.y + 50.0};
    const xoj::util::Point<double> inPageLayout{pvPos.x + 50.0, pvPos.y + 50.0};

    InputEvent enter{};
    enter.device = pointer;
    enter.deviceClass = INPUT_DEVICE_MOUSE;
    enter.deviceName = "mouse";
    enter.deviceId = pointer ? DeviceId(pointer) : DeviceId();
    enter.type = ENTER_EVENT;
    enter.absolute = inPageWidget;
    enter.relative = inPageLayout;
    enter.timestamp = 1;
    input->dispatchMouseEventForTest(enter);

    InputEvent press = enter;
    press.type = BUTTON_PRESS_EVENT;
    press.button = 1;
    press.timestamp = 2;
    input->dispatchMouseEventForTest(press);

    InputEvent leave = enter;
    leave.type = LEAVE_EVENT;
    leave.absolute = {2.0, 2.0};
    leave.relative = {2.0, 2.0};
    leave.timestamp = 3;
    input->dispatchMouseEventForTest(leave);
    EXPECT_TRUE(mouse->hasLeaveScrollTimerForTest());

    // Re-entering cancels the timer cleanly.
    enter.timestamp = 4;
    input->dispatchMouseEventForTest(enter);
    EXPECT_FALSE(mouse->hasLeaveScrollTimerForTest());

    // Leave again, then destroy window/input before timer fires (must not UAF when main context drains).
    leave.timestamp = 5;
    input->dispatchMouseEventForTest(leave);
    EXPECT_TRUE(mouse->hasLeaveScrollTimerForTest());

    window.reset();
    pump(50);
}

TEST_F(PhaseC3InputToolsTest, TextEditorOriginatingLayerFinalizeAndSelectToolAfterScrolling) {
    auto* xv = window->getXournal();
    auto* doc = control->getDocument();
    doc->lock();
    PageRef page0 = doc->getPage(0);
    Layer* layer1 = page0->getSelectedLayer();

    auto existingText = std::make_unique<Text>();
    existingText->setText("Existing");
    existingText->setTransformation(xoj::util::Matrix::TRANSLATION(40.0, 40.0));
    Text* existingPtr = existingText.get();
    layer1->addElement(std::move(existingText));

    PageRef page1 = std::make_shared<XojPage>(page0->getWidth(), page0->getHeight());
    doc->addPage(page1);
    doc->unlock();
    control->getLayerController()->addNewLayer(false);
    Layer* layer2 = page0->getSelectedLayer();
    ASSERT_NE(layer2, layer1);
    control->getLayerController()->switchToLay(1, false, false);
    ASSERT_EQ(page0->getSelectedLayer(), layer1);
    xv->pageInserted(1);
    pump(20);

    auto* pv0 = xv->getViewFor(0);
    ASSERT_NE(pv0, nullptr);
    control->selectTool(TOOL_TEXT);

    GdkDevice* pointer = getDefaultPointer();
    PositionInputData pos{};
    pos.deviceId = pointer ? DeviceId(pointer) : DeviceId();
    pos.x = existingPtr->getBoundingBox().x + 5.0;
    pos.y = existingPtr->getBoundingBox().y + 5.0;
    pv0->onButtonPressEvent(pos);
    pv0->onButtonReleaseEvent(pos);
    ASSERT_NE(pv0->getTextEditor(), nullptr);
    EXPECT_TRUE(existingPtr->isInEditing());

    // Switch active layer to layer2 while editing, then finalize text editing.
    control->getLayerController()->switchToLay(2, false, false);
    ASSERT_EQ(page0->getSelectedLayer(), layer2);
    pv0->endText();
    EXPECT_EQ(pv0->getTextEditor(), nullptr);

    // Originating layer1 must be updated (no invisible inEditing ghost left behind) and layer2 untouched.
    EXPECT_TRUE(layer2->getElements().empty());
    ASSERT_EQ(layer1->getElements().size(), 1u);
    auto* finalizedText = dynamic_cast<Text*>(layer1->getElements()[0].get());
    ASSERT_NE(finalizedText, nullptr);
    EXPECT_FALSE(finalizedText->isInEditing());

    // Open TextEditor on page0, then insert a new page at index 0 so page0 is no longer currentPageNo (0).
    control->getLayerController()->switchToLay(1, false, false);
    pv0->onButtonPressEvent(pos);
    pv0->onButtonReleaseEvent(pos);
    ASSERT_NE(pv0->getTextEditor(), nullptr);

    doc->lock();
    PageRef newFrontPage = std::make_shared<XojPage>(page0->getWidth(), page0->getHeight());
    doc->insertPage(newFrontPage, 0);
    doc->unlock();
    xv->pageInserted(0);
    ASSERT_EQ(control->getCurrentPageNo(), 0u);
    ASSERT_EQ(xv->getViewFor(0)->getPage(), newFrontPage);

    control->selectTool(TOOL_SELECT_RECT);
    EditSelection* sel = xv->getSelection();
    ASSERT_NE(sel, nullptr);
    EXPECT_EQ(sel->getSourcePage(), page0);
}

TEST_F(PhaseC3InputToolsTest, ImageHandlerMismatchedPageDoesNotPushDanglingUndoAction) {
    auto* doc = control->getDocument();
    PageRef page0 = doc->getPage(0);
    doc->lock();
    PageRef page1 = std::make_shared<XojPage>(page0->getWidth(), page0->getHeight());
    doc->addPage(page1);
    doc->unlock();
    window->getXournal()->pageInserted(1);
    control->firePageSelected(1);
    ASSERT_EQ(control->getCurrentPageNo(), 1u);

    auto img = std::make_unique<Image>();
    img->setImage(makePngBytes(4, 4));
    ASSERT_FALSE(img->renderBuffer().has_value());

    control->getUndoRedoHandler()->clearContents();
    EXPECT_FALSE(ImageHandler::addImageToDocument(std::move(img), page0, control.get(), true));
    EXPECT_FALSE(control->getUndoRedoHandler()->canUndo());
}

TEST_F(PhaseC3InputToolsTest, TouchDrawingDisallowedDoesNotLatchAndAltEyedropperGuardsConflicts) {
    auto* xv = window->getXournal();
    auto* input = GTK_XOURNAL(xv->getWidget())->input;
    ASSERT_NE(input, nullptr);
    auto* touchDraw = input->getTouchDrawingHandlerForTest();
    ASSERT_NE(touchDraw, nullptr);

    // Configure touch drawing as disallowed for device "touchscreen" while TOOL_PEN is selected.
    auto* settings = control->getSettings();
    settings->setTouchDrawingEnabled(true);
    ButtonConfig* touchCfg = settings->getButtonConfig(Button::BUTTON_TOUCH);
    ASSERT_NE(touchCfg, nullptr);
    touchCfg->device = "touchscreen";
    touchCfg->setDisableDrawing(true);

    control->selectTool(TOOL_PEN);
    GdkDevice* pointer = getDefaultPointer();
    int seqTag = 0;
    auto* seq = reinterpret_cast<GdkEventSequence*>(&seqTag);

    InputEvent press{};
    press.device = pointer;
    press.deviceClass = INPUT_DEVICE_TOUCHSCREEN;
    press.deviceName = "touchscreen";
    press.deviceId = pointer ? DeviceId(pointer) : DeviceId();
    press.type = BUTTON_PRESS_EVENT;
    press.absolute = {60.0, 60.0};
    press.relative = {60.0, 60.0};
    press.button = 1;
    press.sequence = seq;
    press.timestamp = 10;
    EXPECT_FALSE(touchDraw->handleImpl(press));

    InputEvent motion = press;
    motion.type = MOTION_EVENT;
    motion.absolute = {80.0, 80.0};
    motion.relative = {80.0, 80.0};
    motion.timestamp = 11;
    // Must return false so TouchInputHandler can pan rather than hijacking motion.
    EXPECT_FALSE(touchDraw->handleImpl(motion));

    // Alt eyedropper guards:
    KeyEvent altPress{GDK_KEY_Alt_L, GdkModifierType(0), nullptr};
    control->selectTool(TOOL_PEN);
    control->setToolDrawingType(DRAWING_TYPE_DEFAULT);
    EXPECT_TRUE(xv->canArmAltColorPick(altPress));

    control->setToolDrawingType(DRAWING_TYPE_RECTANGLE);
    EXPECT_FALSE(xv->canArmAltColorPick(altPress));

    control->setToolDrawingType(DRAWING_TYPE_DEFAULT);
    control->selectTool(TOOL_SMART_SELECT);
    EXPECT_FALSE(xv->canArmAltColorPick(altPress));

    // Eyedropper routing takes precedence over geometry tool.
    control->selectTool(TOOL_PEN);
    control->getActionDatabase()->fireChangeActionState(Action::SETSQUARE, true);
    ASSERT_NE(input->getGeometryToolInputHandler(), nullptr);

    control->beginColorPick();
    ASSERT_TRUE(xv->isPickingColor());

    InputEvent pickPress{};
    pickPress.device = pointer;
    pickPress.deviceClass = INPUT_DEVICE_PEN;
    pickPress.deviceName = "stylus";
    pickPress.deviceId = pointer ? DeviceId(pointer) : DeviceId();
    pickPress.type = BUTTON_PRESS_EVENT;
    pickPress.absolute = {100.0, 100.0};
    pickPress.relative = {100.0, 100.0};
    pickPress.button = 1;
    pickPress.timestamp = 20;
    EXPECT_TRUE(input->dispatchStylusEventForTest(pickPress));
    EXPECT_FALSE(xv->isPickingColor());
    EXPECT_TRUE(control->getCurrentPage()->getSelectedLayer()->getElements().empty());

    // Geometry tool TOOL_HAND release must return true (not fall through to false).
    control->selectTool(TOOL_HAND);
    auto* geomHandler = input->getGeometryToolInputHandler();
    ASSERT_NE(geomHandler, nullptr);
    auto* geomController = geomHandler->getController();
    ASSERT_NE(geomController, nullptr);
    ASSERT_NE(geomController->getGeometryTool(), nullptr);
    const auto toolOrigin = geomController->getGeometryTool()->getOrigin();
    const auto viewPos = geomController->getView()->getPixelPosition();
    const double zoom = xv->getZoom();
    // Point strictly below setsquare hypotenuse (posRelToSide(HYPOTENUSE, x, y).y < 0).
    const xoj::util::Point<double> layoutPoint{viewPos.x + toolOrigin.x * zoom,
                                               viewPos.y + (toolOrigin.y + 10.0) * zoom};

    InputEvent geomPress = pickPress;
    geomPress.deviceClass = INPUT_DEVICE_MOUSE;
    geomPress.deviceName = "mouse";
    geomPress.absolute = layoutPoint;
    geomPress.relative = layoutPoint;
    ASSERT_TRUE(geomHandler->handle(geomPress));
    InputEvent geomRelease = geomPress;
    geomRelease.type = BUTTON_RELEASE_EVENT;
    EXPECT_TRUE(geomHandler->handle(geomRelease));
    control->getActionDatabase()->fireChangeActionState(Action::SETSQUARE, false);
}

TEST_F(PhaseC3InputToolsTest, ShapeRecognizerMultiStrokeTriangleAndSingleUndoRedo) {
    auto* xv = window->getXournal();
    auto* pv = xv->getViewFor(0);
    ASSERT_NE(pv, nullptr);

    control->selectTool(TOOL_PEN);
    control->setToolDrawingType(DRAWING_TYPE_SHAPE_RECOGNIZER);
    control->getUndoRedoHandler()->clearContents();

    GdkDevice* pointer = getDefaultPointer();
    const DeviceId devId = pointer ? DeviceId(pointer) : DeviceId();
    auto drawLine = [&](Point a, Point b, guint32& ts) {
        PositionInputData p{};
        p.deviceId = devId;
        p.pressure = Point::NO_PRESSURE;
        p.x = a.x;
        p.y = a.y;
        p.timestamp = ts++;
        ASSERT_TRUE(pv->onButtonPressEvent(p));
        for (int i = 1; i <= 10; ++i) {
            const double t = static_cast<double>(i) / 10.0;
            p.x = a.x + (b.x - a.x) * t;
            p.y = a.y + (b.y - a.y) * t;
            p.timestamp = ts++;
            pv->onMotionNotifyEvent(p);
        }
        p.x = b.x;
        p.y = b.y;
        p.timestamp = ts++;
        pv->onButtonReleaseEvent(p);
    };

    guint32 ts = 100;
    const Point v0(100.0, 200.0);
    const Point v1(220.0, 200.0);
    const Point v2(160.0, 100.0);

    // Three separate strokes forming a triangle: persisted ShapeRecognizer recognizes the triangle on the 3rd stroke.
    drawLine(v0, v1, ts);
    drawLine(v1, v2, ts);
    drawLine(v2, v0, ts);

    Layer* layer = pv->getPage()->getSelectedLayer();
    ASSERT_EQ(layer->getElements().size(), 3u);
    auto* triangle = dynamic_cast<Stroke*>(layer->getElements().back().get());
    ASSERT_NE(triangle, nullptr);
    EXPECT_EQ(triangle->getPointCount(), 4u);  // Closed 3-vertex triangle (first point repeated at end)

    // Single undo must remove the recognized triangle directly (NOT turn it into a raw scribble requiring a 2nd undo).
    auto* undo = control->getUndoRedoHandler();
    ASSERT_TRUE(undo->canUndo());
    undo->undo();
    EXPECT_EQ(layer->getElements().size(), 2u);

    undo->redo();
    EXPECT_EQ(layer->getElements().size(), 3u);

    // Mid-stroke tool switch cancels active StrokeHandler cleanly without leaving orphaned strokes.
    PositionInputData start{};
    start.deviceId = devId;
    start.x = 50.0;
    start.y = 50.0;
    start.timestamp = ts++;
    ASSERT_TRUE(pv->onButtonPressEvent(start));
    start.x = 90.0;
    start.timestamp = ts++;
    pv->onMotionNotifyEvent(start);
    control->selectTool(TOOL_ERASER);
    pv->onButtonReleaseEvent(start);
    EXPECT_EQ(layer->getElements().size(), 3u);
}

TEST_F(PhaseC3InputToolsTest, TextEditorJumpALineClearedTypingOverridesPasteAndMoveWrapHistory) {
    auto* xv = window->getXournal();
    auto* pv = xv->getViewFor(0);
    ASSERT_NE(pv, nullptr);

    GdkDevice* pointer = getDefaultPointer();
    control->selectTool(TOOL_TEXT);
    PositionInputData pos{};
    pos.deviceId = pointer ? DeviceId(pointer) : DeviceId();
    pos.x = 50.0;
    pos.y = 50.0;
    ASSERT_TRUE(pv->onButtonPressEvent(pos));
    pv->onButtonReleaseEvent(pos);

    TextEditor* te = pv->getTextEditor();
    ASSERT_NE(te, nullptr);

    TextEditorTestPeer::commitString(te, "First line\nSecond line");
    te->setAlignment(TextAlignment::RIGHT);  // Sets NEEDS_PARAMETERS_UPDATE

    // jumpALine must sync layout via getUpToDateLayout() without stale line metrics.
    // Cursor is at end of line 1 ("Second line"); jumping -1 moves up to line 0.
    GtkTextIter iter;
    gtk_text_buffer_get_end_iter(TextEditorTestPeer::buffer(te), &iter);
    TextEditorTestPeer::jumpLines(te, &iter, -1);
    EXPECT_EQ(gtk_text_iter_get_line(&iter), 0);

    // Select range and set color (sets typingColor) + setBold (sets typingFont), then move cursor -> must clear both.
    te->selectAtCursor(TextEditor::SelectType::WORD);
    te->setColor(Color(0xFF0000U));
    EXPECT_TRUE(TextEditorTestPeer::typingColor(te).has_value());
    TextEditorTestPeer::moveCursorToEnd(te);
    EXPECT_FALSE(TextEditorTestPeer::typingColor(te).has_value());
    EXPECT_FALSE(TextEditorTestPeer::typingFont(te).has_value());

    // Set bold typing override with no selection, then paste: pasted text must inherit bold typingFont.
    te->setBold(true);
    EXPECT_TRUE(TextEditorTestPeer::typingFont(te).has_value());
    const size_t beforePasteEnd = te->getTextElement()->getText().size();
    TextEditorTestPeer::insertPasted(te, "XYZ");
    EXPECT_TRUE(Text::isBold(te->getTextElement()->getFontAtByteOffset(beforePasteEnd)));

    // Move/wrap edits recorded in textEditHistory must undo cleanly.
    const auto origPos = te->getTextElement()->getOrigin();
    const size_t histBeforeMove = TextEditorTestPeer::historySize(te);
    TextEditorTestPeer::prepareHistory(te);
    te->getTextElement()->move(25.0, 15.0);
    TextEditorTestPeer::recordHistory(te);
    EXPECT_GT(TextEditorTestPeer::historySize(te), histBeforeMove);
    ASSERT_TRUE(te->undoTextEdit());
    EXPECT_NEAR(te->getTextElement()->getOrigin().x, origPos.x, 1e-6);
    EXPECT_NEAR(te->getTextElement()->getOrigin().y, origPos.y, 1e-6);

    pv->endText();
}

}  // namespace
