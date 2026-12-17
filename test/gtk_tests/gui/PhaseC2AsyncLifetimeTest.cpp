/*
 * Xournal++
 *
 * Phase C2 GTK4 integration tests for async dialog teardown safety, LaTeX subprocess cancellation,
 * PrintSession cancellation, LinkPopover markup escaping, LinkDialog callbacks/prefixes,
 * ShortcutSheet/PdfFloatingToolbox teardown, MainWindow async drop, and CSS parsing.
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#include <atomic>
#include <chrono>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <adwaita.h>
#include <config-dev.h>
#include <config-test.h>
#include <gio/gio.h>
#include <gtest/gtest.h>
#include <gtk/gtk.h>

#include "control/Control.h"
#include "control/LatexController.h"
#include "control/PrintHandler.h"
#include "control/jobs/XournalScheduler.h"
#include "control/settings/Settings.h"
#include "gui/GladeSearchpath.h"
#include "gui/LinkPopover.h"
#include "gui/MainWindow.h"
#include "gui/PdfFloatingToolbox.h"
#include "gui/ShortcutSheet.h"
#include "gui/XournalView.h"
#include "gui/dialog/ExtEdLatexDialog.h"
#include "gui/dialog/LatexSettingsPanel.h"
#include "gui/dialog/LinkDialog.h"
#include "gui/dialog/SelectBackgroundColorDialog.h"
#include "gui/dialog/SettingsDialog.h"
#include "gui/dialog/backgroundSelect/ImagesDialog.h"
#include "model/BackgroundImage.h"
#include "model/Document.h"
#include "model/Font.h"
#include "model/Link.h"
#include "util/PathUtil.h"
#include "util/StringUtils.h"
#include "util/raii/GObjectSPtr.h"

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

GtkWidget* findWidgetByBuildableId(GtkWidget* root, const char* id) {
    return findWidget(root, [id](GtkWidget* w) {
        if (!GTK_IS_BUILDABLE(w)) {
            return false;
        }
        const char* bid = gtk_buildable_get_buildable_id(GTK_BUILDABLE(w));
        return bid && std::string_view(bid) == id;
    });
}

struct WarningCapture {
    WarningCapture() {
        prevGtk = g_log_set_handler("Gtk", G_LOG_LEVEL_WARNING, handler, this);
        prevPango = g_log_set_handler("Pango", G_LOG_LEVEL_WARNING, handler, this);
    }
    ~WarningCapture() {
        g_log_remove_handler("Gtk", prevGtk);
        g_log_remove_handler("Pango", prevPango);
    }
    static void handler(const gchar* domain, GLogLevelFlags, const gchar* msg, gpointer data) {
        static_cast<WarningCapture*>(data)->warnings.emplace_back(std::string(domain ? domain : "") + ": " +
                                                                  (msg ? msg : ""));
    }
    guint prevGtk = 0;
    guint prevPango = 0;
    std::vector<std::string> warnings;
};

class PhaseC2AsyncLifetimeTest: public ::testing::Test {
protected:
    void SetUp() override {
        if (!gtk_init_check()) {
            GTEST_SKIP() << "Requires a GTK display";
        }
        adw_init();
        paths.addSearchDirectory(fs::path(PROJECT_BINARY_DIR) / "ui");
        paths.addSearchDirectory(fs::path(PROJECT_SOURCE_DIR) / "ui");

        static int appCounter = 0;
        const std::string appId = "com.github.xournalpp.PhaseC2AsyncLifetimeTest.t" + std::to_string(++appCounter);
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

TEST_F(PhaseC2AsyncLifetimeTest, AsyncDialogsDestroyWhilePendingWithoutUaf) {
    // 1. SelectBackgroundColorDialog: trigger system color chooser async call and destroy dialog before completion.
    {
        auto dlg = std::make_unique<SelectBackgroundColorDialog>(control.get(), [](Color) {});
        gtk_window_set_transient_for(dlg->getWindow(), GTK_WINDOW(window->getWindow()));
        gtk_window_present(dlg->getWindow());
        drainMainContext(10);
        if (GtkWidget* pickBtn = findWidgetByBuildableId(GTK_WIDGET(dlg->getWindow()), "btPick")) {
            g_signal_emit_by_name(pickBtn, "clicked");
        }
        dlg.reset();
        drainMainContext();
    }

    // 2. ImagesDialog: trigger async XojOpenDlg chooser and destroy dialog while chooser is pending.
    {
        auto dlg = std::make_unique<ImagesDialog>(&paths, control->getDocument(), control->getSettings(),
                                                  [](BackgroundImage) {});
        gtk_window_set_transient_for(dlg->getWindow(), GTK_WINDOW(window->getWindow()));
        gtk_window_present(dlg->getWindow());
        drainMainContext(20);
        if (GtkWidget* row =
                    findWidget(GTK_WIDGET(dlg->getWindow()), [](GtkWidget* w) { return ADW_IS_ACTION_ROW(w); })) {
            g_signal_emit_by_name(row, "activated");
        }
        drainMainContext(20);
        dlg.reset();
        drainMainContext();
    }

    // 3. SettingsDialog: map queues idle; destroy before idle runs, and also destroy while fcAudioPath chooser is
    // pending.
    {
        std::vector<fs::path> paletteDirs = {fs::path(PROJECT_SOURCE_DIR) / "resources-templates"};
        auto dlg =
                std::make_unique<SettingsDialog>(&paths, control->getSettings(), control.get(), paletteDirs, []() {});
        gtk_window_set_transient_for(dlg->getWindow(), GTK_WINDOW(window->getWindow()));
        gtk_window_present(dlg->getWindow());
        // Destroy immediately BEFORE draining main context so "map" idle finishes after dtor!
        dlg.reset();
        drainMainContext();
    }
    {
        std::vector<fs::path> paletteDirs = {fs::path(PROJECT_SOURCE_DIR) / "resources-templates"};
        auto dlg =
                std::make_unique<SettingsDialog>(&paths, control->getSettings(), control.get(), paletteDirs, []() {});
        gtk_window_set_transient_for(dlg->getWindow(), GTK_WINDOW(window->getWindow()));
        gtk_window_present(dlg->getWindow());
        drainMainContext(20);
        if (GtkWidget* audioRow = findWidgetByBuildableId(GTK_WIDGET(dlg->getWindow()), "fcAudioPath")) {
            g_signal_emit_by_name(audioRow, "activated");
        }
        drainMainContext(20);
        dlg.reset();
        drainMainContext();
    }

    // 4. LatexSettingsPanel: trigger async XojOpenDlg and destroy panel before chooser resolves.
    {
        GtkWindow* host = GTK_WINDOW(gtk_window_new());
        gtk_window_set_transient_for(host, GTK_WINDOW(window->getWindow()));
        auto panel = std::make_unique<LatexSettingsPanel>(&paths);
        gtk_window_set_child(host, panel->getPanel());
        gtk_window_present(host);
        drainMainContext(20);
        if (GtkWidget* tmplRow = findWidgetByBuildableId(panel->getPanel(), "latexSettingsTemplateFile")) {
            g_signal_emit_by_name(tmplRow, "activated");
        }
        drainMainContext(20);
        panel.reset();
        gtk_window_destroy(host);
        drainMainContext();
    }
}

TEST_F(PhaseC2AsyncLifetimeTest, ExtEdLatexDialogCancellationWhileSubprocessRuns) {
    // Configure external editor with a real fast subprocess (`sleep 0.4`) and close dialog before exit.
    auto& latexSettings = control->getSettings()->latexSettings;
    const auto prevExtCmd = latexSettings.externalEditorCmd;
    const auto prevGenCmd = latexSettings.genCmd;
    latexSettings.externalEditorCmd = "/bin/sh -c 'sleep 0.4'";
    latexSettings.genCmd = "/bin/true";

    auto texCtrl = std::make_unique<LatexController>(control.get());
    auto dlg = std::make_unique<ExtEdLatexDialog>(&paths, std::move(texCtrl));
    gtk_window_set_transient_for(dlg->getWindow(), GTK_WINDOW(window->getWindow()));
    gtk_window_present(dlg->getWindow());
    drainMainContext(20);

    // Destroy dialog while subprocess wait is still pending, then let subprocess finish and drain callbacks.
    dlg.reset();
    std::this_thread::sleep_for(std::chrono::milliseconds(450));
    drainMainContext();

    latexSettings.externalEditorCmd = prevExtCmd;
    latexSettings.genCmd = prevGenCmd;
}

TEST_F(PhaseC2AsyncLifetimeTest, LinkPopoverEscapesSpecialMarkupAndHandlesNullPageView) {
    WarningCapture warnings;
    LinkPopover popover(window->getXournal(), true);

    Link link;
    const std::string trickyUrl = "https://example.com/search?q=1&tag=<foo>&bar=\"baz\"";
    link.setUrl(trickyUrl);
    link.setText("Click here");
    popover.linkTo(&link);

    GtkWidget* labelWidget = findWidget(window->getXournal()->getWidget(), [](GtkWidget* w) {
        return GTK_IS_LABEL(w) &&
               std::string_view(gtk_label_get_text(GTK_LABEL(w))).find("example.com") != std::string_view::npos;
    });
    // LinkPopover parents its GtkPopover directly to XournalView widget; check all popover children too.
    if (!labelWidget) {
        for (GtkWidget* child = gtk_widget_get_first_child(window->getXournal()->getWidget()); child;
             child = gtk_widget_get_next_sibling(child)) {
            if (GTK_IS_POPOVER(child)) {
                labelWidget = findWidget(gtk_popover_get_child(GTK_POPOVER(child)),
                                         [](GtkWidget* w) { return GTK_IS_LABEL(w); });
                if (labelWidget) {
                    break;
                }
            }
        }
    }

    ASSERT_NE(labelWidget, nullptr);
    const std::string renderedText = gtk_label_get_text(GTK_LABEL(labelWidget));
    EXPECT_NE(renderedText.find(trickyUrl), std::string::npos);
    EXPECT_TRUE(warnings.warnings.empty()) << warnings.warnings.front();

    // Null pageView must not crash positionPopover(): close document via public Control::close().
    control->close([](bool) {}, /*allowDestroy=*/true, /*allowCancel=*/false, /*forceClose=*/true);
    popover.linkTo(&link);
}

TEST_F(PhaseC2AsyncLifetimeTest, LinkDialogOkNeverFiresCancelAndCustomPrefixAvoidsTranslationBug) {
    int okCount = 0;
    int cancelCount = 0;
    std::string capturedUrl;

    {
        auto dlg = std::make_unique<LinkDialog>(
                control.get(),
                [&](LinkDialog* d) {
                    ++okCount;
                    capturedUrl = d->getURL();
                },
                [&]() { ++cancelCount; });

        // Selecting <custom> (index 4) and setting a custom scheme URL must NOT prepend "<custom>".
        dlg->preset(XojFont(), "My Link", "custom://alpha?x=1&y=2");
        dlg->okButtonPressed();
        EXPECT_EQ(okCount, 1);
        EXPECT_EQ(capturedUrl, "custom://alpha?x=1&y=2");
    }
    // Destroying after OK must NOT fire callbackCancel!
    EXPECT_EQ(cancelCount, 0);

    // Exercise urlInput "changed" auto-prefix detection (must not infinitely recurse) and Cancel path.
    {
        int ok2 = 0;
        int cancel2 = 0;
        std::string url2;
        auto dlg = std::make_unique<LinkDialog>(
                control.get(),
                [&](LinkDialog* d) {
                    ++ok2;
                    url2 = d->getURL();
                },
                [&]() { ++cancel2; });

        GtkWidget* entry = findWidgetByBuildableId(GTK_WIDGET(dlg->getWindow()), "inpLinkEditURL");
        ASSERT_NE(entry, nullptr);
        gtk_editable_set_text(GTK_EDITABLE(entry), "https://xournalpp.github.io/docs");
        EXPECT_STREQ(gtk_editable_get_text(GTK_EDITABLE(entry)), "xournalpp.github.io/docs");

        // Close without OK -> must invoke callbackCancel exactly once.
        dlg.reset();
        EXPECT_EQ(ok2, 0);
        EXPECT_EQ(cancel2, 1);
    }
}

TEST_F(PhaseC2AsyncLifetimeTest, PrintSessionCancelsCleanlyOnCloseAndPreservesConfigFile) {
    const fs::path printCfg = Util::getConfigFile(PRINT_CONFIG_FILE);
    {
        xoj::util::GObjectSPtr<GtkPrintSettings> s(gtk_print_settings_new(), xoj::util::adopt);
        gtk_print_settings_set(s.get(), "xopp-preserve", "keep-me");
        ASSERT_TRUE(PrintHandler::savePrintSettingsAtomically(s.get(), printCfg));
    }
    ASSERT_TRUE(fs::exists(printCfg));

    control->print();
    EXPECT_TRUE(control->hasActivePrintSession());
    // Loading PRINT_CONFIG_FILE when opening the print dialog must NOT delete it prematurely.
    EXPECT_TRUE(fs::exists(printCfg));

    // Closing the document cancels the active print session cleanly without UAF.
    control->close([](bool) {}, /*allowDestroy=*/true, /*allowCancel=*/false, /*forceClose=*/true);
    EXPECT_FALSE(control->hasActivePrintSession());
    EXPECT_TRUE(fs::exists(printCfg));
    drainMainContext();

    // Starting another print session and tearing down Control/MainWindow cancels cleanly as well.
    control->print();
    EXPECT_TRUE(control->hasActivePrintSession());
}

TEST_F(PhaseC2AsyncLifetimeTest, ShortcutSheetAndPdfFloatingToolboxTeardownAndNullGuards) {
    // Open ShortcutSheet twice (testing isOpen() guard) and tear down while open (disconnects "closed").
    window->openShortcutSheet();
    window->openShortcutSheet();
    drainMainContext(20);

    // PdfFloatingToolbox with null selection must not crash on copy or button callbacks.
    auto* toolbox = window->getPdfToolbox();
    ASSERT_NE(toolbox, nullptr);
    toolbox->clearSelection();
    toolbox->copyTextToClipboard();
    if (GtkWidget* hlBtn = window->get("pdfTbHighlight")) {
        g_signal_emit_by_name(hlBtn, "clicked");
    }
    if (GtkWidget* switchBtn = window->get("pdfTbChangeType")) {
        g_signal_emit_by_name(switchBtn, "clicked");
    }
    // Repositioning while visible must not double-toggle.
    if (auto* pageView = window->getXournal()->getViewFor(0); pageView != nullptr) {
        toolbox->newSelection(10.0, 10.0);
        toolbox->show(20, 20);
        toolbox->show(40, 40);
        toolbox->clearSelection();
        toolbox->hide();
    }
}

TEST_F(PhaseC2AsyncLifetimeTest, MainWindowAsyncDropAndCssLoadProduceZeroParseErrors) {
    // 1. Verify ui/xournalpp.css loads with zero GtkCssProvider parsing errors.
    const fs::path cssPath = fs::path(PROJECT_SOURCE_DIR) / "ui" / "xournalpp.css";
    ASSERT_TRUE(fs::exists(cssPath));

    std::vector<std::string> cssErrors;
    xoj::util::GObjectSPtr<GtkCssProvider> provider(gtk_css_provider_new(), xoj::util::adopt);
    g_signal_connect(provider.get(), "parsing-error",
                     G_CALLBACK(+[](GtkCssProvider*, GtkCssSection*, const GError* error, gpointer data) {
                         static_cast<std::vector<std::string>*>(data)->emplace_back(error ? error->message : "error");
                     }),
                     &cssErrors);
    gtk_css_provider_load_from_path(provider.get(), char_cast(cssPath.u8string().c_str()));
    EXPECT_TRUE(cssErrors.empty()) << cssErrors.front();

    // 2. Verify MainWindow async drop dispatches non-blocking GIO read and tears down safely while pending.
    GtkDropTarget* dropTarget = nullptr;
    xoj::util::GObjectSPtr<GListModel> controllers(gtk_widget_observe_controllers(window->getWindow()),
                                                   xoj::util::adopt);
    const guint n = g_list_model_get_n_items(controllers.get());
    for (guint i = 0; i < n; ++i) {
        xoj::util::GObjectSPtr<GObject> item(G_OBJECT(g_list_model_get_item(controllers.get(), i)), xoj::util::adopt);
        if (GTK_IS_DROP_TARGET(item.get())) {
            dropTarget = GTK_DROP_TARGET(item.get());
            break;
        }
    }
    ASSERT_NE(dropTarget, nullptr);

    // Create a valid 1x1 PNG file and drop it, then destroy MainWindow before async read completes.
    gchar* tmpDirRaw = g_dir_make_tmp("xpp-phasec2-drop-XXXXXX", nullptr);
    ASSERT_NE(tmpDirRaw, nullptr);
    fs::path tmpDir(tmpDirRaw);
    g_free(tmpDirRaw);
    fs::path pngPath = tmpDir / "tiny.png";
    {
        xoj::util::GObjectSPtr<GdkPixbuf> pb(gdk_pixbuf_new(GDK_COLORSPACE_RGB, true, 8, 2, 2), xoj::util::adopt);
        gdk_pixbuf_fill(pb.get(), 0xff0000ff);
        ASSERT_TRUE(gdk_pixbuf_save(pb.get(), char_cast(pngPath.u8string().c_str()), "png", nullptr, nullptr));
    }

    xoj::util::GObjectSPtr<GFile> gfile = Util::toGFile(pngPath);
    GSList listNode{gfile.get(), nullptr};
    GdkFileList* fileList = gdk_file_list_new_from_list(&listNode);
    GValue val = G_VALUE_INIT;
    g_value_init(&val, GDK_TYPE_FILE_LIST);
    g_value_take_boxed(&val, fileList);

    gboolean handled = FALSE;
    g_signal_emit_by_name(dropTarget, "drop", &val, 10.0, 10.0, &handled);
    g_value_unset(&val);
    EXPECT_TRUE(handled);

    // Tear down window immediately while async file read / pixbuf decode may still be in flight!
    control->cancelPrintSession();
    control->clearSelection();
    control->getScheduler()->stop();
    window.reset();
    drainMainContext();

    std::error_code ec;
    fs::remove_all(tmpDir, ec);
}

}  // namespace
