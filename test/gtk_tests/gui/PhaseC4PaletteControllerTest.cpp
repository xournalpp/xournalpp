/*
 * Xournal++
 *
 * Phase C4 GTK integration tests for Control empty palette loading,
 * stateless action Lua state lookup, ScrollHandler/LayerController edge cases,
 * RecentManager sort-before-truncate, and locale-independent CommandPalette filtering.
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
#include <vector>

#include <adwaita.h>
#include <config-features.h>
#include <config-test.h>
#include <gtest/gtest.h>
#include <gtk/gtk.h>

#include "control/Control.h"
#include "control/DeviceListHelper.h"
#include "control/ScrollHandler.h"
#include "control/jobs/XournalScheduler.h"
#include "control/layer/LayerController.h"
#include "control/settings/Settings.h"
#include "gui/CommandPalette.h"
#include "gui/GladeSearchpath.h"
#include "gui/MainWindow.h"
#include "gui/toolbarMenubar/model/ColorPalette.h"
#include "model/Document.h"
#include "model/Layer.h"
#include "model/XojPage.h"
#include "util/PathUtil.h"
#include "util/raii/GObjectSPtr.h"

#ifdef ENABLE_PLUGINS
#include "plugin/Plugin.h"
#endif

#include "filesystem.h"

namespace {

struct ScopedTempDir {
    fs::path dir;
    ScopedTempDir() {
        gchar* raw = g_dir_make_tmp("xpp-phasec4-gtk-XXXXXX", nullptr);
        EXPECT_NE(raw, nullptr);
        if (raw) {
            dir = fs::path(raw);
            g_free(raw);
        }
    }
    ~ScopedTempDir() {
        if (!dir.empty()) {
            std::error_code ec;
            fs::remove_all(dir, ec);
        }
    }
};

class PhaseC4PaletteControllerTest: public ::testing::Test {
protected:
    void SetUp() override {
        if (!gtk_init_check()) {
            GTEST_SKIP() << "Requires a GTK display";
        }
        adw_init();
        paths.addSearchDirectory(fs::path(PROJECT_BINARY_DIR) / "ui");
        paths.addSearchDirectory(fs::path(PROJECT_SOURCE_DIR) / "ui");
        static int appCounter = 0;
        const std::string appId = "com.github.xournalpp.PhaseC4Test.t" + std::to_string(++appCounter);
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
        pump(30);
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
            pump(20);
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
        const gint64 end = g_get_monotonic_time() + static_cast<gint64>(ms) * 1000;
        do {
            while (g_main_context_iteration(nullptr, false)) {}
            if (ms > 0) {
                g_usleep(5000);
            }
        } while (g_get_monotonic_time() < end);
    }

    GladeSearchpath paths;
    GtkApplication* app = nullptr;
    std::unique_ptr<Control> control;
    std::unique_ptr<MainWindow> window;
};

TEST_F(PhaseC4PaletteControllerTest, EmptyPaletteSettingLoadsDefaultSafely) {
    control->getSettings()->setColorPaletteSetting(fs::path{});
    EXPECT_NO_THROW(control->loadPaletteFromSettings());
    EXPECT_GT(control->getPalette().size(), 0U);

    // Also verify initial Control construction with nullptr palette handles empty palettePath.
    const fs::path settingsFile = Util::getConfigFile("settings.xml");
    {
        std::ofstream out(settingsFile);
        out << R"(<settings><property name="colorPalette" value=""/></settings>)";
    }
    auto freshCtrl = std::make_unique<Control>(G_APPLICATION(app), &paths);
    EXPECT_TRUE(freshCtrl->getSettings()->getColorPaletteSetting().empty());
    EXPECT_GT(freshCtrl->getPalette().size(), 0U);
}

#ifdef ENABLE_PLUGINS
TEST_F(PhaseC4PaletteControllerTest, LuaGetActionStateHandlesStatelessAndStatefulActions) {
    ScopedTempDir tmp;
    {
        std::ofstream ini(tmp.dir / "plugin.ini");
        ini << "[about]\nauthor=Test\nversion=1.0\ndescription=ActionState\n"
               "[default]\nenabled=true\n"
               "[plugin]\nmainfile=main.lua\n";
    }
    {
        std::ofstream luaFile(tmp.dir / "main.lua");
        luaFile << "function testActionState()\n"
                   "  local s1 = app.getActionState('save')\n"
                   "  assert(s1 == nil)\n"
                   "  local s2 = app.getActionState('select-tool')\n"
                   "  assert(type(s2) == 'number')\n"
                   "end\n";
    }

    Plugin plugin(control.get(), "ActionStateTest", tmp.dir);
    plugin.loadScript();
    ASSERT_TRUE(plugin.isValid());
    EXPECT_TRUE(plugin.callFunction("testActionState"));
}
#endif

TEST_F(PhaseC4PaletteControllerTest, ScrollHandlerAndLayerControllerHandleEmptyDocAndNullWindow) {
    // Empty document (0 pages) with live window: must not underflow or crash.
    control->getDocument()->clearDocument(true);
    ASSERT_EQ(control->getDocument()->getPageCount(), 0U);
    control->getScrollHandler()->goToPreviousPage();
    control->getScrollHandler()->goToLastPage();
    control->getScrollHandler()->scrollToAnnotatedPage(true);

    // LayerController on empty doc / null current page: must not crash.
    control->getLayerController()->showOrHideAllLayer(false);
    control->getLayerController()->setLayerVisible(1, false);

    // Headless ScrollHandler (window == nullptr): scrollToPage must not abort via g_error.
    auto headlessCtrl = std::make_unique<Control>(nullptr, &paths);
    EXPECT_EQ(headlessCtrl->getWindow(), nullptr);
    headlessCtrl->getScrollHandler()->scrollToPage(0);

    // DeviceListHelper InputDevice(nullptr) must not crash on null device/name.
    InputDevice nullDev(nullptr);
    EXPECT_EQ(nullDev.getName(), "");
}

TEST_F(PhaseC4PaletteControllerTest, CommandPaletteFiltersByActionIdsRegardlessOfLocaleStrings) {
    // Register dummy win.open-file-at, win.remove-file-at, win.clear-recent-files, win.save actions on window
    // (window already has them from MainWindow/RecentDocumentsSubmenu, so we only need a localized GMenuModel!).
    GMenu* root = g_menu_new();
    g_menu_append(root, "Speichern", "win.save");

    // Non-English submenu names ("Zuletzt verwendete Dokumente", "Einzelnes Dokument verwerfen")
    GMenu* recentMenu = g_menu_new();
    {
        GMenuItem* openItem = g_menu_item_new("1. /home/user/docs/notes.xopp", "win.open-file-at(uint64 0)");
        g_menu_append_item(recentMenu, openItem);
        g_object_unref(openItem);

        GMenuItem* clearItem = g_menu_item_new("Liste leeren", "win.clear-recent-files");
        g_menu_append_item(recentMenu, clearItem);
        g_object_unref(clearItem);

        GMenu* dismissSub = g_menu_new();
        GMenuItem* dismissItem =
                g_menu_item_new("1. Verwerfen /home/user/docs/notes.xopp", "win.remove-file-at(uint64 0)");
        g_menu_append_item(dismissSub, dismissItem);
        g_object_unref(dismissItem);
        g_menu_append_submenu(recentMenu, "Einzelnes Dokument verwerfen", G_MENU_MODEL(dismissSub));
        g_object_unref(dismissSub);
    }
    g_menu_append_submenu(root, "Zuletzt verwendete Dokumente", G_MENU_MODEL(recentMenu));
    g_object_unref(recentMenu);

    GtkWidget* anchor = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_window_set_child(GTK_WINDOW(window->getWindow()), anchor);

    CommandPalette palette(
            GTK_WINDOW(window->getWindow()), anchor, [root]() -> GMenuModel* { return G_MENU_MODEL(root); }, []() {});
    palette.open();

    // Locate internal entry & list inside CommandPalette's popover child
    GtkWidget* popover = gtk_widget_get_first_child(anchor);
    ASSERT_TRUE(GTK_IS_POPOVER(popover));
    GtkWidget* box = gtk_popover_get_child(GTK_POPOVER(popover));
    GtkWidget* entry = gtk_widget_get_first_child(box);
    ASSERT_TRUE(GTK_IS_SEARCH_ENTRY(entry));
    GtkWidget* scroller = gtk_widget_get_next_sibling(entry);
    ASSERT_TRUE(GTK_IS_SCROLLED_WINDOW(scroller));
    GtkWidget* viewport = gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(scroller));
    GtkWidget* list = GTK_IS_LIST_BOX(viewport) ? viewport : gtk_widget_get_first_child(viewport);
    ASSERT_TRUE(GTK_IS_LIST_BOX(list));

    auto collectVisibleLabels = [&](bool includeHidden) {
        std::vector<std::string> out;
        for (int i = 0; GtkListBoxRow* row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), i); ++i) {
            if (!includeHidden && !gtk_widget_get_child_visible(GTK_WIDGET(row))) {
                continue;
            }
            GtkWidget* rowBox = gtk_list_box_row_get_child(row);
            GtkWidget* check = gtk_widget_get_first_child(rowBox);
            GtkWidget* label = gtk_widget_get_next_sibling(check);
            out.emplace_back(gtk_label_get_text(GTK_LABEL(label)));
        }
        return out;
    };

    // 1. "Verwerfen..." (win.remove-file-at) must NEVER appear in the command list even when not English "› Dismiss".
    const auto allLabels = collectVisibleLabels(true);
    for (const auto& lbl: allLabels) {
        EXPECT_EQ(lbl.find("Verwerfen"), std::string::npos);
    }

    // 2. Empty query: "Speichern" is visible; "notes.xopp" (win.open-file-at) and "Liste leeren"
    // (win.clear-recent-files) are hidden!
    const auto emptyVisible = collectVisibleLabels(false);
    EXPECT_EQ(emptyVisible.size(), 1U);
    EXPECT_EQ(emptyVisible[0], "Speichern");

    // 3. Searching "reopen" finds win.open-file-at (relabeled to "notes.xopp") via locale-independent alias!
    // GtkSearchEntry debounces "search-changed" (~150 ms), so pump past its timer.
    gtk_editable_set_text(GTK_EDITABLE(entry), "reopen");
    std::vector<std::string> reopenVisible;
    for (int i = 0; i < 20; ++i) {
        pump(30);
        reopenVisible = collectVisibleLabels(false);
        if (reopenVisible.size() == 1U && reopenVisible[0] == "notes.xopp") {
            break;
        }
    }
    ASSERT_EQ(reopenVisible.size(), 1U);
    EXPECT_EQ(reopenVisible[0], "notes.xopp");

    g_object_unref(root);
}

}  // namespace
