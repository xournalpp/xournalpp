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
#include <string>
#include <vector>

#include <glib.h>
#include <gtest/gtest.h>

#include "gui/ToolbarDefinitions.h"
#include "gui/toolbarMenubar/model/ColorPalette.h"
#include "gui/toolbarMenubar/model/ToolbarData.h"
#include "gui/toolbarMenubar/model/ToolbarModel.h"

#include "config-test.h"
#include "filesystem.h"

namespace {

/// Collects the g_warning/g_message output while alive
class LogCapture {
public:
    LogCapture() { previous = g_log_set_default_handler(&LogCapture::handler, this); }
    ~LogCapture() { g_log_set_default_handler(previous, nullptr); }

    std::vector<std::string> warnings;

private:
    static void handler(const gchar*, GLogLevelFlags level, const gchar* message, gpointer self) {
        if (level & G_LOG_LEVEL_WARNING) {
            static_cast<LogCapture*>(self)->warnings.emplace_back(message);
        }
    }

    GLogFunc previous = nullptr;
};

auto writeIni(const std::string& content) -> fs::path {
    auto* dir = g_dir_make_tmp("xournalpp-toolbar-model-XXXXXX", nullptr);
    EXPECT_NE(dir, nullptr);
    fs::path folder(dir);
    g_free(dir);
    const auto path = folder / "toolbar.ini";
    std::ofstream out(path);
    out << content;
    return path;
}

auto ids(const ToolbarModel& model) -> std::vector<std::string> {
    std::vector<std::string> result;
    for (const auto& d: model.getToolbars()) {
        result.push_back(d->getId());
    }
    return result;
}

}  // namespace

TEST(ToolbarModel, onlyTwoSlotsExist) {
    ASSERT_EQ(TOOLBAR_DEFINITIONS_LEN, 2);
    EXPECT_STREQ(TOOLBAR_DEFINITIONS[0].propName, "toolbarTop1");
    EXPECT_STREQ(TOOLBAR_DEFINITIONS[1].propName, "toolbarLeft1");
}

TEST(ToolbarModel, shippedLayoutsUseOnlyTheTwoSlots) {
    LogCapture log;
    Palette palette(fs::path{});
    ToolbarModel model;
    const fs::path shipped = fs::path(std::u8string(PROJECT_SOURCE_DIR) + u8"/resources-templates/toolbar.ini.in");
    ASSERT_TRUE(model.parse(shipped, true, palette));

    const auto layouts = ids(model);
    ASSERT_FALSE(layouts.empty());
    EXPECT_EQ(layouts.front(), ToolbarModel::DEFAULT_ID);
    EXPECT_LE(layouts.size(), 3u);
    EXPECT_TRUE(log.warnings.empty()) << log.warnings.front();
}

TEST(ToolbarModel, ignoredSlotsWarnOncePerLayout) {
    const auto path = writeIni("[Old]\n"
                               "name=Old classic layout\n"
                               "toolbarTop1=PEN,ERASER\n"
                               "toolbarTop2=HIGHLIGHTER\n"
                               "toolbarLeft2=TEXT\n"
                               "toolbarBottom1=PAGE_SPIN,ZOOM_SLIDER\n"
                               "toolbarFloat1=PEN\n"
                               "\n"
                               "[Fine]\n"
                               "toolbarTop1=PEN\n"
                               "toolbarLeft1=COLOR_SELECT\n");

    LogCapture log;
    Palette palette(fs::path{});
    ToolbarModel model;
    ASSERT_TRUE(model.parse(path, false, palette));
    EXPECT_EQ(ids(model), (std::vector<std::string>{"Old", "Fine"}));

    ASSERT_EQ(log.warnings.size(), 1u);
    // Only look at the part naming the ignored keys (the message also states which slots exist)
    const auto msg = log.warnings.front().substr(0, log.warnings.front().find(" (only"));
    EXPECT_NE(msg.find("Old"), std::string::npos);
    for (const char* key: {"toolbarTop2", "toolbarLeft2", "toolbarBottom1", "toolbarFloat1"}) {
        EXPECT_NE(msg.find(key), std::string::npos) << key;
    }
    EXPECT_EQ(msg.find("toolbarTop1"), std::string::npos);
    EXPECT_EQ(msg.find("Fine"), std::string::npos);
    fs::remove_all(path.parent_path());
}

TEST(ToolbarModel, missingLayoutFallsBackToTheDefault) {
    const auto path = writeIni("[Keyboard]\ntoolbarTop1=PEN\n\n[Other]\ntoolbarTop1=ERASER\n");
    Palette palette(fs::path{});
    ToolbarModel model;
    ASSERT_TRUE(model.parse(path, true, palette));

    ASSERT_NE(model.findOrDefault("Other"), nullptr);
    EXPECT_EQ(model.findOrDefault("Other")->getId(), "Other");
    // A removed classic layout (e.g. "Portrait") resolves to the default one
    ASSERT_NE(model.findOrDefault("Portrait"), nullptr);
    EXPECT_EQ(model.findOrDefault("Portrait")->getId(), ToolbarModel::DEFAULT_ID);
    EXPECT_EQ(model.findOrDefault("")->getId(), ToolbarModel::DEFAULT_ID);
    fs::remove_all(path.parent_path());
}
