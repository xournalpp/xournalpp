/*
 * Xournal++
 *
 * This file is part of the Xournal UnitTests
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#include <array>
#include <string>

#include <glib.h>
#include <gtest/gtest.h>
#include <gtk/gtk.h>

#include "control/settings/LatexSettings.h"
#include "gui/GladeSearchpath.h"
#include "gui/dialog/LatexSettingsPanel.h"

#include "GtkTest.h"
#include "config-features.h"
#include "config-test.h"
#include "filesystem.h"

#ifdef ENABLE_GTK_SOURCEVIEW
#include <gtksourceview/gtksource.h>

namespace {
void useDefaultStyleSchemeSearchPath(GtkSourceStyleSchemeManager* manager) {
    gtk_source_style_scheme_manager_set_search_path(manager, nullptr);
    gtk_source_style_scheme_manager_force_rescan(manager);
}

auto makeGladeSearchpath() -> GladeSearchpath {
    GladeSearchpath gladeSearchPath{};
    gladeSearchPath.addSearchDirectory(GET_UI_FOLDER);
    return gladeSearchPath;
}
}  // namespace

class MissingLatexStyleTest: public GtkTest {
protected:
    void runTest(GtkApplication* app) override {
        GtkSourceStyleSchemeManager* manager = gtk_source_style_scheme_manager_get_default();
        const auto emptyDir = fs::temp_directory_path() / "xournalpp-empty-gtksourceview-styles";
        fs::create_directories(emptyDir);
        std::string emptyDirString = emptyDir.string();
        std::array<gchar*, 2> searchPath{emptyDirString.data(), nullptr};
        gtk_source_style_scheme_manager_set_search_path(manager, searchPath.data());
        gtk_source_style_scheme_manager_force_rescan(manager);

        EXPECT_EQ(gtk_source_style_scheme_manager_get_scheme(manager, "classic"), nullptr);

        GladeSearchpath gladeSearchPath = makeGladeSearchpath();
        LatexSettings settings;
        settings.sourceViewThemeId = "unavailable-style";

        LatexSettingsPanel panel(&gladeSearchPath);
        panel.load(settings);
        panel.save(settings);

        EXPECT_EQ(settings.sourceViewThemeId, "unavailable-style");

        useDefaultStyleSchemeSearchPath(manager);
    }
};
TEST_F(MissingLatexStyleTest, savingWithoutAvailableStylePreservesConfiguredStyle) {}

class ValidLatexStyleTest: public GtkTest {
protected:
    void runTest(GtkApplication* app) override {
        GtkSourceStyleSchemeManager* manager = gtk_source_style_scheme_manager_get_default();
        useDefaultStyleSchemeSearchPath(manager);

        GladeSearchpath gladeSearchPath = makeGladeSearchpath();
        LatexSettings settings;
        settings.sourceViewThemeId = "cobalt";

        LatexSettingsPanel panel(&gladeSearchPath);
        panel.load(settings);

        LatexSettings savedSettings;
        panel.save(savedSettings);

        EXPECT_EQ(savedSettings.sourceViewThemeId, "cobalt");
    }
};
TEST_F(ValidLatexStyleTest, savingValidStyleSelectionPreservesSelectedStyle) {}
#endif
