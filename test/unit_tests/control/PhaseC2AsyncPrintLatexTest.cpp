/*
 * Xournal++
 *
 * Phase C2 unit tests for ExtEdLatexDialog argv helper, emergency-save preservation,
 * atomic print config persistence, and Control/ZoomControl liveness tokens.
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

#include <config-test.h>
#include <glib.h>
#include <gtest/gtest.h>
#include <gtk/gtk.h>

#include "control/Control.h"
#include "control/PrintHandler.h"
#include "control/zoom/ZoomControl.h"
#include "gui/GladeSearchpath.h"
#include "gui/dialog/ExtEdLatexDialog.h"
#include "model/Document.h"
#include "undo/UndoRedoHandler.h"
#include "util/StringUtils.h"
#include "util/raii/GObjectSPtr.h"

#include "filesystem.h"

namespace {

struct ScopedTempDir {
    fs::path dir;
    ScopedTempDir() {
        gchar* raw = g_dir_make_tmp("xpp-phasec2-unit-XXXXXX", nullptr);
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

std::unique_ptr<Control> makeHeadlessControl() {
    GladeSearchpath paths;
    paths.addSearchDirectory(fs::path(PROJECT_BINARY_DIR) / "ui");
    paths.addSearchDirectory(fs::path(PROJECT_SOURCE_DIR) / "ui");
    return std::make_unique<Control>(nullptr, &paths);
}

TEST(PhaseC2AsyncPrintLatexTest, ExtEdLatexDialogArgvPreservesQuotesAndSpaces) {
    std::string err;
    const fs::path trickyPath = fs::path("/tmp/dir with spaces/it's a \"quoted\" file (1).tex");

    auto argv = ExtEdLatexDialog::buildEditorArgv("code --wait", trickyPath, err);
    EXPECT_TRUE(err.empty()) << err;
    ASSERT_EQ(argv.size(), 3u);
    EXPECT_EQ(argv[0], "code");
    EXPECT_EQ(argv[1], "--wait");
    EXPECT_EQ(argv[2], char_cast(trickyPath.u8string()));

    err.clear();
    auto quotedCmdArgv = ExtEdLatexDialog::buildEditorArgv("\"/opt/my editor/bin\" --new-window", trickyPath, err);
    EXPECT_TRUE(err.empty()) << err;
    ASSERT_EQ(quotedCmdArgv.size(), 3u);
    EXPECT_EQ(quotedCmdArgv[0], "/opt/my editor/bin");
    EXPECT_EQ(quotedCmdArgv[1], "--new-window");
    EXPECT_EQ(quotedCmdArgv[2], char_cast(trickyPath.u8string()));

    err.clear();
    auto badArgv = ExtEdLatexDialog::buildEditorArgv("vim 'unterminated", trickyPath, err);
    EXPECT_TRUE(badArgv.empty());
    EXPECT_FALSE(err.empty());
}

TEST(PhaseC2AsyncPrintLatexTest, EmergencySavePreservesFileOnLoadFailureAndDeletesOnSuccess) {
    ScopedTempDir tmp;
    ASSERT_FALSE(tmp.dir.empty());
    const fs::path emergencyFile = tmp.dir / "emergencysave.xopp";
    {
        std::ofstream out(emergencyFile, std::ios::binary);
        out << "corrupted-or-unloaded-emergency-backup";
    }
    ASSERT_TRUE(fs::exists(emergencyFile));

    auto ctrl = makeHeadlessControl();
    ctrl->getDocument()->setFilepath(tmp.dir / "original.xopp");

    // Failed restore MUST NOT delete emergencysave.xopp or mutate document/undo state.
    ctrl->finishEmergencySaveRestore(emergencyFile, false);
    EXPECT_TRUE(fs::exists(emergencyFile));
    EXPECT_EQ(ctrl->getDocument()->getFilepath(), tmp.dir / "original.xopp");
    EXPECT_FALSE(ctrl->getUndoRedoHandler()->canUndo());

    // Successful restore clears document filepath, records EmergencySaveRestore undo action, and deletes backup.
    ctrl->finishEmergencySaveRestore(emergencyFile, true);
    EXPECT_FALSE(fs::exists(emergencyFile));
    EXPECT_TRUE(ctrl->getDocument()->getFilepath().empty());
    EXPECT_TRUE(ctrl->getUndoRedoHandler()->canUndo());
}

TEST(PhaseC2AsyncPrintLatexTest, PrintSettingsSavedAtomicallyAndPreservedOnError) {
    ScopedTempDir tmp;
    ASSERT_FALSE(tmp.dir.empty());
    const fs::path cfgPath = tmp.dir / "print-config.ini";

    xoj::util::GObjectSPtr<GtkPrintSettings> settings(gtk_print_settings_new(), xoj::util::adopt);
    gtk_print_settings_set(settings.get(), "xopp-test-key", "first-value");
    ASSERT_TRUE(PrintHandler::savePrintSettingsAtomically(settings.get(), cfgPath));
    ASSERT_TRUE(fs::exists(cfgPath));

    {
        GError* err = nullptr;
        xoj::util::GObjectSPtr<GtkPrintSettings> loaded(
                gtk_print_settings_new_from_file(char_cast(cfgPath.u8string().c_str()), &err), xoj::util::adopt);
        ASSERT_EQ(err, nullptr);
        ASSERT_TRUE(loaded);
        EXPECT_STREQ(gtk_print_settings_get(loaded.get(), "xopp-test-key"), "first-value");
    }

    // Overwriting with new settings leaves no leftover temp files.
    gtk_print_settings_set(settings.get(), "xopp-test-key", "second-value");
    ASSERT_TRUE(PrintHandler::savePrintSettingsAtomically(settings.get(), cfgPath));
    {
        GError* err = nullptr;
        xoj::util::GObjectSPtr<GtkPrintSettings> loaded(
                gtk_print_settings_new_from_file(char_cast(cfgPath.u8string().c_str()), &err), xoj::util::adopt);
        ASSERT_EQ(err, nullptr);
        ASSERT_TRUE(loaded);
        EXPECT_STREQ(gtk_print_settings_get(loaded.get(), "xopp-test-key"), "second-value");
    }

    size_t fileCount = 0;
    for (const auto& entry: fs::directory_iterator(tmp.dir)) {
        (void)entry;
        ++fileCount;
    }
    EXPECT_EQ(fileCount, 1u);

    // Invalid/null save must fail without deleting existing settings file.
    EXPECT_FALSE(PrintHandler::savePrintSettingsAtomically(nullptr, cfgPath));
    EXPECT_TRUE(fs::exists(cfgPath));
}

TEST(PhaseC2AsyncPrintLatexTest, ControlAndZoomControlAliveTokensInvalidateOnTeardown) {
    auto zoom = std::make_unique<ZoomControl>();
    auto zoomToken = zoom->getAliveToken();
    EXPECT_TRUE(zoomToken.isAlive());
    zoom.reset();
    EXPECT_FALSE(zoomToken.isAlive());

    auto ctrl = makeHeadlessControl();
    auto ctrlToken = ctrl->getAliveToken();
    EXPECT_TRUE(ctrlToken.isAlive());
    ctrl->cancelPrintSession();
    EXPECT_FALSE(ctrl->hasActivePrintSession());
    ctrl.reset();
    EXPECT_FALSE(ctrlToken.isAlive());
}

}  // namespace
