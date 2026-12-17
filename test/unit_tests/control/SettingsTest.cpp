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

#include <fstream>
#include <iterator>
#include <string>

#include <gtest/gtest.h>

#include "control/settings/ButtonConfig.h"
#include "control/settings/Settings.h"

TEST(SettingsTest, testLoadDoesNotThrowForNonExistingFilePath) {
    Settings settings{"non-existing-file-path"};
    EXPECT_NO_THROW(settings.load());
}

// Rudimentary test for Settings save/load - very crude
TEST(SettingsTest, testReadWrite) {
    auto saveReloadTest = [&](const fs::path& dir) {
        std::cout << "Test saving in " << dir << std::endl;
        const fs::path outPath = dir / "xournalpp-test-units_Settings_testReadWrite.xml";
        if (fs::exists(outPath)) {
            std::cout << "Removing file (already exist): " << dir << std::endl;
            fs::remove(outPath);
        };

        Settings settings(outPath);
        settings.transactionStart();
        settings.setAudioDisabled(true);               // bool
        settings.setDefaultSaveName(u8"foo/bar€_%H");  // u8string
        settings.setPreferredLocale("es");             // string
        PageTemplateSettings tp;
        tp.parse("xoj/"
                 "template\ncopyLastPageSettings=false\ncopyLastPageSize=true\nsize=5.123x8.764\nbackgroundType="
                 "cµßtom\nbackgroundTypeConfig=m1=3,®ændomString=↓↓↓\nbackgroundColor=#abcdef\n");
        settings.setPageTemplateSettings(tp);                          // string
        settings.setDisplayDpi(123);                                   // int
        settings.setStabilizerDrag(3.1415);                            // double
        settings.setBackgroundColor(Color(123, 45, 67));               // Color
        settings.setColorPaletteSetting("foo/bar€_palette");           // path
        settings.setEraserVisibility(ERASER_VISIBILITY_HOVER);         // enum
        settings.setFont(XojFont{"myfontname italic 34"});             // Font
        settings.latexSettings.editorFont = XojFont{"myfonttest 52"};  // Font
        settings.setPreloadPagesAfter(145);                            // unsigned int
        settings.transactionEnd();                                     // calls save()

        Settings loaded(outPath);
        loaded.load();

        // For each type, we test one that has been changed and one that should be default
        EXPECT_EQ(settings.isAudioDisabled(), loaded.isAudioDisabled());                                    // bool
        EXPECT_EQ(settings.isAutoloadPdfXoj(), loaded.isAutoloadPdfXoj());                                  // bool
        EXPECT_EQ(settings.getDefaultSaveName(), loaded.getDefaultSaveName());                              // u8string
        EXPECT_EQ(settings.getDefaultPdfExportName(), loaded.getDefaultPdfExportName());                    // u8string
        EXPECT_EQ(settings.getPreferredLocale(), loaded.getPreferredLocale());                              // string
        EXPECT_EQ(settings.getPageTemplateSettings(), loaded.getPageTemplateSettings());                    // string
        EXPECT_EQ(settings.getDisplayDpi(), loaded.getDisplayDpi());                                        // int
        EXPECT_EQ(settings.getAddHorizontalSpaceAmountLeft(), loaded.getAddHorizontalSpaceAmountLeft());    // int
        EXPECT_EQ(settings.getStabilizerDrag(), loaded.getStabilizerDrag());                                // double
        EXPECT_EQ(settings.getCursorHighlightBorderWidth(), loaded.getCursorHighlightBorderWidth());        // double
        EXPECT_EQ(settings.getBackgroundColor(), loaded.getBackgroundColor());                              // Color
        EXPECT_EQ(settings.getActiveSelectionColor(), loaded.getActiveSelectionColor());                    // Color
        EXPECT_EQ(settings.getColorPaletteSetting(), loaded.getColorPaletteSetting());                      // path
        EXPECT_EQ(settings.getLastOpenPath(), loaded.getLastOpenPath());                                    // path
        EXPECT_EQ(settings.getEraserVisibility(), loaded.getEraserVisibility());                            // enum
        EXPECT_EQ(settings.getActiveViewMode(), loaded.getActiveViewMode());                                // enum
        EXPECT_EQ(settings.getFont().getName(), loaded.getFont().getName());                                // Font
        EXPECT_EQ(settings.getFont().getSize(), loaded.getFont().getSize());                                // Font
        EXPECT_EQ(settings.latexSettings.editorFont.getName(), loaded.latexSettings.editorFont.getName());  // Font
        EXPECT_EQ(settings.latexSettings.editorFont.getSize(), loaded.latexSettings.editorFont.getSize());  // Font
        EXPECT_EQ(settings.getPreloadPagesAfter(), loaded.getPreloadPagesAfter());    // unsigned int
        EXPECT_EQ(settings.getPreloadPagesBefore(), loaded.getPreloadPagesBefore());  // unsigned int

        fs::remove(outPath);
    };
    saveReloadTest(fs::temp_directory_path());
}

namespace {
auto makeTmpDir() -> fs::path {
    auto* dir = g_dir_make_tmp("xournalpp-chrome-settings-XXXXXX", nullptr);
    EXPECT_NE(dir, nullptr);
    fs::path folder(dir);
    g_free(dir);
    return folder;
}
}  // namespace

TEST(SettingsTest, selectedToolbarIsKeptAsSaved) {
    // Falling back to the default layout when the saved one does not exist is the window's job (not Settings')
    const auto folder = makeTmpDir();
    const auto path = folder / "settings.xml";
    {
        std::ofstream legacy(path);
        legacy << R"(<settings><property name="selectedToolbar" value="Portrait"/></settings>)";
    }

    Settings loaded(path);
    EXPECT_TRUE(loaded.load());
    EXPECT_EQ(loaded.getSelectedToolbar(), "Portrait");
    fs::remove_all(folder);
}

TEST(SettingsTest, legacyChromeSettingsAreIgnoredSilently) {
    const auto folder = makeTmpDir();
    const auto path = folder / "settings.xml";
    {
        std::ofstream legacy(path);
        legacy << R"(<settings><property name="menubarVisible" value="true"/>)"
                  R"(<property name="headerBarMigrated" value="true"/>)"
                  R"(<property name="keyboardLayoutMigrated" value="true"/>)"
                  R"(<property name="fullscreenViewModeAttributes" value="goFullscren,showMenubar,showSidebar"/>)"
                  R"(<property name="defaultViewModeAttributes" value="showMenubar"/></settings>)";
    }

    Settings loaded(path);
    EXPECT_TRUE(loaded.load());

    // The legacy showMenubar attribute is dropped, the others are kept
    const auto& modes = loaded.getViewModes();
    EXPECT_TRUE(modes.at(PresetViewModeIds::VIEW_MODE_FULLSCREEN).goFullscreen);
    EXPECT_TRUE(modes.at(PresetViewModeIds::VIEW_MODE_FULLSCREEN).showSidebar);
    EXPECT_FALSE(modes.at(PresetViewModeIds::VIEW_MODE_FULLSCREEN).showToolbar);
    EXPECT_EQ(viewModeToSettingsString(modes.at(PresetViewModeIds::VIEW_MODE_FULLSCREEN)), "goFullscren,showSidebar");

    // The removed keys are not written back
    loaded.save();
    std::string content;
    {
        std::ifstream saved(path);
        content.assign(std::istreambuf_iterator<char>(saved), std::istreambuf_iterator<char>());
    }
    EXPECT_EQ(content.find("menubarVisible"), std::string::npos);
    EXPECT_EQ(content.find("headerBarMigrated"), std::string::npos);
    EXPECT_EQ(content.find("keyboardLayoutMigrated"), std::string::npos);
    EXPECT_EQ(content.find("showMenubar"), std::string::npos);
    fs::remove_all(folder);
}

TEST(ViewModesTest, showMenubarAttributeIsIgnored) {
    const auto mode = settingsStringToViewMode("showMenubar,showToolbar");
    EXPECT_TRUE(mode.showToolbar);
    EXPECT_FALSE(mode.goFullscreen);
    EXPECT_FALSE(mode.showSidebar);
    EXPECT_EQ(viewModeToSettingsString(mode), "showToolbar");
    EXPECT_EQ(viewModeToSettingsString(settingsStringToViewMode("showMenubar")), "");
}

TEST(SettingsTest, removedFloatingToolboxButtonActionLoadsAsNoAction) {
    const auto folder = makeTmpDir();
    const auto path = folder / "settings.xml";
    {
        std::ofstream legacy(path);
        legacy << R"(<settings><property name="doActionOnStrokeFiltered" value="true"/>)"
                  R"(<data name="buttonConfig"><data name="middle">)"
                  R"(<attribute name="tool" type="string" value="showFloatingToolbox"/>)"
                  R"(</data></data></settings>)";
    }

    Settings loaded(path);
    EXPECT_TRUE(loaded.load());
    EXPECT_EQ(loaded.getButtonConfig(BUTTON_MOUSE_MIDDLE)->getAction(), TOOL_NONE);

    loaded.save();
    std::string content;
    {
        std::ifstream saved(path);
        content.assign(std::istreambuf_iterator<char>(saved), std::istreambuf_iterator<char>());
    }
    EXPECT_EQ(content.find("showFloatingToolbox"), std::string::npos);
    EXPECT_EQ(content.find("doActionOnStrokeFiltered"), std::string::npos);
    fs::remove_all(folder);
}
