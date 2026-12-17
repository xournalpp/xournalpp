/*
 * Xournal++
 *
 * Phase D1 GTK4 integration tests for Control::toolChanged text-justify sync,
 * ActionDatabase coverage of chrome overlay actions, async LatexSettingsPanel::checkDeps,
 * DeviceTestingArea >5 touch handling, and CommandPalette keycap layout.
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#include <chrono>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <adwaita.h>
#include <config-test.h>
#include <gio/gio.h>
#include <gtest/gtest.h>
#include <gtk/gtk.h>

#include "control/Control.h"
#include "control/ToolEnums.h"
#include "control/ToolHandler.h"
#include "control/actions/ActionDatabase.h"
#include "control/jobs/XournalScheduler.h"
#include "control/settings/LatexSettings.h"
#include "control/settings/Settings.h"
#include "gui/CommandPalette.h"
#include "gui/GladeSearchpath.h"
#include "gui/MainWindow.h"
#include "gui/dialog/DeviceTestingArea.h"
#include "gui/dialog/LatexSettingsPanel.h"
#include "gui/inputdevices/InputEvents.h"
#include "util/raii/GObjectSPtr.h"
#include "util/raii/GVariantSPtr.h"

#include "filesystem.h"

namespace {

int drainMainContext(int maxIterations = 300) {
    int count = 0;
    while (count < maxIterations && g_main_context_iteration(nullptr, false)) {
        ++count;
    }
    return count;
}

template <typename Predicate>
GtkWidget* findWidget(GtkWidget* root, Predicate&& pred) {
    if (!root) {
        return nullptr;
    }
    if (pred(root)) {
        return root;
    }
    for (GtkWidget* child = gtk_widget_get_first_child(root); child; child = gtk_widget_get_next_sibling(child)) {
        if (GtkWidget* found = findWidget(child, pred)) {
            return found;
        }
    }
    return nullptr;
}

template <typename Callback>
void forEachWidget(GtkWidget* root, Callback&& cb) {
    if (!root) {
        return;
    }
    cb(root);
    for (GtkWidget* child = gtk_widget_get_first_child(root); child; child = gtk_widget_get_next_sibling(child)) {
        forEachWidget(child, cb);
    }
}

struct ScopedTempFile {
    fs::path path;
    explicit ScopedTempFile(const std::string& name, const std::string& content) {
        gchar* raw = g_dir_make_tmp("xpp-phased1-gtk-XXXXXX", nullptr);
        EXPECT_NE(raw, nullptr);
        if (raw) {
            dir = fs::path(raw);
            g_free(raw);
            path = dir / name;
            std::ofstream out(path, std::ios::binary);
            out << content;
        }
    }
    ~ScopedTempFile() {
        if (!dir.empty()) {
            std::error_code ec;
            fs::remove_all(dir, ec);
        }
    }
    fs::path dir;
};

class PhaseD1DialogActionTest: public ::testing::Test {
protected:
    void SetUp() override {
        if (!gtk_init_check()) {
            GTEST_SKIP() << "Requires a GTK display";
        }
        adw_init();
        paths.addSearchDirectory(fs::path(PROJECT_BINARY_DIR) / "ui");
        paths.addSearchDirectory(fs::path(PROJECT_SOURCE_DIR) / "ui");

        static int appCounter = 0;
        const std::string appId = "com.github.xournalpp.PhaseD1DialogActionTest.t" + std::to_string(++appCounter);
        app = gtk_application_new(appId.c_str(), G_APPLICATION_NON_UNIQUE);
        GError* regErr = nullptr;
        ASSERT_TRUE(g_application_register(G_APPLICATION(app), nullptr, &regErr))
                << (regErr ? regErr->message : "unknown error");

        control = std::make_unique<Control>(G_APPLICATION(app), &paths);
        control->getSettings()->setAutosaveEnabled(false);
        window = std::make_unique<MainWindow>(&paths, control.get(), app);
        control->initWindow(window.get(), true);
        window->populate(&paths);
        control->openFileWithoutSavingTheCurrentDocument({}, false, -1, [](bool) {});
        window->show(nullptr);
        drainMainContext();
        control->getScheduler()->start();
    }

    void TearDown() override {
        if (control) {
            control->cancelPrintSession();
            control->clearSelection();
            control->getScheduler()->stop();
            drainMainContext();
        }
        window.reset();
        drainMainContext();
        control.reset();
        if (app) {
            g_object_unref(app);
            app = nullptr;
        }
        drainMainContext();
    }

    GladeSearchpath paths;
    GtkApplication* app = nullptr;
    std::unique_ptr<Control> control;
    std::unique_ptr<MainWindow> window;
};

}  // namespace

TEST_F(PhaseD1DialogActionTest, controlToolChangedSyncsTextJustifyFromJustifyCapability) {
    auto* tools = control->getToolHandler();
    auto* db = control->getActionDatabase();

    tools->getTool(TOOL_TEXT).setTextJustify(true);
    control->selectTool(TOOL_PEN);
    EXPECT_FALSE(db->isActionEnabled(Action::TEXT_ALIGNMENT));
    EXPECT_FALSE(db->isActionEnabled(Action::TEXT_JUSTIFY));

    control->selectTool(TOOL_TEXT);
    EXPECT_TRUE(db->isActionEnabled(Action::TEXT_ALIGNMENT));
    EXPECT_TRUE(db->isActionEnabled(Action::TEXT_JUSTIFY));

    xoj::util::GVariantSPtr state(g_action_get_state(G_ACTION(db->getAction(Action::TEXT_JUSTIFY).get())),
                                  xoj::util::adopt);
    ASSERT_TRUE(state);
    EXPECT_TRUE(g_variant_get_boolean(state.get()));

    tools->getTool(TOOL_TEXT).setTextJustify(false);
    tools->fireToolChanged();
    state.reset(g_action_get_state(G_ACTION(db->getAction(Action::TEXT_JUSTIFY).get())), xoj::util::adopt);
    ASSERT_TRUE(state);
    EXPECT_FALSE(g_variant_get_boolean(state.get()));
}

TEST_F(PhaseD1DialogActionTest, actionDatabaseDisablesAndRestoresChromeOverlayActions) {
    auto* db = control->getActionDatabase();
    auto* actionGroup = G_ACTION_GROUP(window->getWindow());

    for (Action a: {Action::COMMAND_PALETTE, Action::SHOW_SHORTCUTS, Action::MAIN_MENU}) {
        EXPECT_TRUE(db->getAction(a));
        EXPECT_TRUE(db->isActionEnabled(a));
        EXPECT_TRUE(g_action_group_get_action_enabled(actionGroup, Action_toString(a)));
    }

    gchar** accels = gtk_application_get_accels_for_action(app, "win.main-menu");
    ASSERT_NE(accels, nullptr);
    ASSERT_NE(accels[0], nullptr);
    EXPECT_STREQ(accels[0], "<Shift><Control>m");
    g_strfreev(accels);

    // Control::block() / unblock() must also disable and restore these actions uniformly.
    control->block("test-modal");
    for (Action a: {Action::COMMAND_PALETTE, Action::SHOW_SHORTCUTS, Action::MAIN_MENU}) {
        EXPECT_FALSE(db->isActionEnabled(a));
    }
    control->unblock();
    for (Action a: {Action::COMMAND_PALETTE, Action::SHOW_SHORTCUTS, Action::MAIN_MENU}) {
        EXPECT_TRUE(db->isActionEnabled(a));
    }

    EXPECT_TRUE(control->loadViewMode(PresetViewModeIds::VIEW_MODE_FULLSCREEN));
    EXPECT_TRUE(control->getSettings()->isFullscreen());
    EXPECT_TRUE(control->loadViewMode(PresetViewModeIds::VIEW_MODE_DEFAULT));
    EXPECT_FALSE(control->loadViewMode(static_cast<ViewModeId>(9999)));

    db->disableAll();
    for (Action a: {Action::COMMAND_PALETTE, Action::SHOW_SHORTCUTS, Action::MAIN_MENU}) {
        EXPECT_FALSE(db->isActionEnabled(a));
        EXPECT_FALSE(g_action_group_get_action_enabled(actionGroup, Action_toString(a)));
    }

    db->resetEnableStatus();
    for (Action a: {Action::COMMAND_PALETTE, Action::SHOW_SHORTCUTS, Action::MAIN_MENU}) {
        EXPECT_TRUE(db->isActionEnabled(a));
        EXPECT_TRUE(g_action_group_get_action_enabled(actionGroup, Action_toString(a)));
    }
}

TEST_F(PhaseD1DialogActionTest, latexSettingsPanelCheckDepsIsAsyncAndTeardownSafe) {
    ScopedTempFile tmpl("template.tex",
                        "\\documentclass{standalone}\\begin{document}%%XPP_TOOL_INPUT%%\\end{document}");
    ASSERT_FALSE(tmpl.path.empty());

    LatexSettings latex;
    latex.globalTemplatePath = tmpl.path;
    latex.defaultText = "x^2";
    latex.genCmd = "sh -c \"sleep 2\"";

    auto panel = std::make_unique<LatexSettingsPanel>(&paths);
    panel->load(latex);

    const auto start = std::chrono::steady_clock::now();
    panel->checkDeps();
    const auto elapsedMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();

    EXPECT_LT(elapsedMs, 500);
    EXPECT_TRUE(panel->isDepCheckRunning());

    // Re-triggering cancels the previous in-flight check cleanly.
    panel->checkDeps();
    EXPECT_TRUE(panel->isDepCheckRunning());

    // Destroying the panel while the subprocess is running must cancel cleanly with zero UAF.
    panel.reset();
    drainMainContext();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    drainMainContext();
}

TEST_F(PhaseD1DialogActionTest, deviceTestingAreaHandlesMoreThanFiveTouchesAndResetsContactBit) {
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    g_object_ref_sink(box);
    {
        DeviceTestingArea area(&paths, GTK_BOX(box), control->getSettings());

        std::vector<GtkWidget*> touchIndicators;
        forEachWidget(box, [&](GtkWidget* w) {
            if (gtk_widget_has_css_class(w, "setting-touch-indicator")) {
                touchIndicators.push_back(w);
            }
        });
        ASSERT_EQ(touchIndicators.size(), 5u);

        auto makeTouch = [](InputEventType type, double x, double y) {
            InputEvent ev;
            ev.type = type;
            ev.deviceClass = INPUT_DEVICE_TOUCHSCREEN;
            ev.relative = {x, y};
            return ev;
        };

        // Press 7 simultaneous touch sequences (> 5 indicator widgets).
        for (int i = 0; i < 7; ++i) {
            area.handle(makeTouch(BUTTON_PRESS_EVENT, 10.0 + i, 20.0), DeviceTestingArea::TOUCH);
        }
        EXPECT_EQ(area.getTouchSequenceCount(), 7u);
        EXPECT_TRUE(area.isTouchContactPressed());
        for (GtkWidget* ind: touchIndicators) {
            EXPECT_TRUE(gtk_widget_has_css_class(ind, "pressed"));
        }

        // Release all 7 touch sequences: counter must reach 0, all indicators unpressed, contact bit reset.
        for (int i = 0; i < 7; ++i) {
            area.handle(makeTouch(BUTTON_RELEASE_EVENT, 10.0 + i, 20.0), DeviceTestingArea::TOUCH);
        }
        EXPECT_EQ(area.getTouchSequenceCount(), 0u);
        EXPECT_FALSE(area.isTouchContactPressed());
        for (GtkWidget* ind: touchIndicators) {
            EXPECT_FALSE(gtk_widget_has_css_class(ind, "pressed"));
        }

        // Extra release when count == 0 must not underflow.
        area.handle(makeTouch(BUTTON_RELEASE_EVENT, 10.0, 20.0), DeviceTestingArea::TOUCH);
        EXPECT_EQ(area.getTouchSequenceCount(), 0u);
        EXPECT_FALSE(area.isTouchContactPressed());
    }

    g_object_unref(box);
    drainMainContext();
}

TEST_F(PhaseD1DialogActionTest, commandPaletteOmitsEmptyKeyCapsBoxWhenNoShortcut) {
    xoj::util::GObjectSPtr<GMenu> menu(g_menu_new(), xoj::util::adopt);
    {
        xoj::util::GObjectSPtr<GMenuItem> noShortcut(g_menu_item_new("About", "app.about"), xoj::util::adopt);
        g_menu_append_item(menu.get(), noShortcut.get());

        xoj::util::GObjectSPtr<GMenuItem> withBareKeyOnly(g_menu_item_new("Smart Select", nullptr), xoj::util::adopt);
        g_menu_item_set_action_and_target_value(withBareKeyOnly.get(), "win.select-tool",
                                                g_variant_new_uint64(TOOL_SMART_SELECT));
        g_menu_append_item(menu.get(), withBareKeyOnly.get());

        xoj::util::GObjectSPtr<GMenuItem> withBoth(g_menu_item_new("Pen", nullptr), xoj::util::adopt);
        g_menu_item_set_action_and_target_value(withBoth.get(), "win.select-tool", g_variant_new_uint64(TOOL_PEN));
        g_menu_append_item(menu.get(), withBoth.get());

        xoj::util::GObjectSPtr<GMenuItem> withAccel(g_menu_item_new("Save", "win.save"), xoj::util::adopt);
        g_menu_append_item(menu.get(), withAccel.get());
    }

    GtkWidget* popoverAnchor = window->get("popoverAnchor");
    ASSERT_TRUE(GTK_IS_BOX(popoverAnchor));
    GtkWidget* anchor = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_append(GTK_BOX(popoverAnchor), anchor);
    {
        CommandPalette palette(
                GTK_WINDOW(window->getWindow()), anchor, [m = menu.get()]() { return G_MENU_MODEL(m); }, []() {});
        palette.open();
        drainMainContext();

        GtkWidget* popover = findWidget(anchor, [](GtkWidget* w) { return GTK_IS_POPOVER(w); });
        ASSERT_NE(popover, nullptr);
        GtkWidget* list = findWidget(popover, [](GtkWidget* w) { return GTK_IS_LIST_BOX(w); });
        ASSERT_NE(list, nullptr);

        auto countChildren = [](GtkWidget* box) {
            int n = 0;
            for (GtkWidget* c = gtk_widget_get_first_child(box); c; c = gtk_widget_get_next_sibling(c)) {
                ++n;
            }
            return n;
        };

        // Row 0: "About" (no accel, no bare key) -> 3 children (check, label, path), NO empty caps box.
        GtkListBoxRow* row0 = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), 0);
        ASSERT_NE(row0, nullptr);
        EXPECT_EQ(countChildren(gtk_list_box_row_get_child(row0)), 3);

        // Row 1: "Smart Select" (bare key 'V', no accel) -> 4 children; caps box has 1 child (no empty box or "/").
        GtkListBoxRow* row1 = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), 1);
        ASSERT_NE(row1, nullptr);
        GtkWidget* row1Box = gtk_list_box_row_get_child(row1);
        EXPECT_EQ(countChildren(row1Box), 4);
        EXPECT_EQ(countChildren(gtk_widget_get_last_child(row1Box)), 1);

        // Row 2: "Pen" (accel Ctrl+Shift+P + "/" + bare key 'P') -> 4 children; caps box has 3 children.
        GtkListBoxRow* row2 = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), 2);
        ASSERT_NE(row2, nullptr);
        GtkWidget* row2Box = gtk_list_box_row_get_child(row2);
        EXPECT_EQ(countChildren(row2Box), 4);
        EXPECT_EQ(countChildren(gtk_widget_get_last_child(row2Box)), 3);

        // Row 3: "Save" (accel Ctrl+S) -> 4 children with 1 keycap box.
        GtkListBoxRow* row3 = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), 3);
        ASSERT_NE(row3, nullptr);
        GtkWidget* row3Box = gtk_list_box_row_get_child(row3);
        EXPECT_EQ(countChildren(row3Box), 4);
        EXPECT_EQ(countChildren(gtk_widget_get_last_child(row3Box)), 1);
    }

    drainMainContext();
    gtk_box_remove(GTK_BOX(popoverAnchor), anchor);
    drainMainContext();
}
