#include <gtest/gtest.h>

#include "gui/menus/MenuIndex.h"

using xoj::menu::acceleratorToKeys;
using xoj::menu::collectMenuCommands;
using xoj::menu::fuzzyScore;

TEST(MenuIndex, fuzzyScoreRanksSubstringAboveSubsequence) {
    EXPECT_GT(fuzzyScore("export", "Export as PDF"), fuzzyScore("expdf", "Export as PDF"));
    EXPECT_GE(fuzzyScore("expdf", "Export as PDF"), 0);
    EXPECT_LT(fuzzyScore("zzz", "Export as PDF"), 0);
    EXPECT_EQ(fuzzyScore("", "anything"), 0);
}

TEST(MenuIndex, fuzzyScoreIsCaseInsensitiveAndTokenized) {
    EXPECT_GE(fuzzyScore("PAIR pages", "Pair Pages"), 0);
    EXPECT_GE(fuzzyScore("view layout", "View › Layout Vertical"), 0);
    EXPECT_LT(fuzzyScore("pair zoom", "Pair Pages"), 0);
    // Word-start hits beat mid-word hits.
    EXPECT_GT(fuzzyScore("page", "Page Up"), fuzzyScore("page", "Homepage"));
}

TEST(MenuIndex, acceleratorToKeysSplitsModifiers) {
    EXPECT_EQ(acceleratorToKeys("<Ctrl><Shift>s"), (std::vector<std::string>{"Ctrl", "Shift", "S"}));
    EXPECT_EQ(acceleratorToKeys("F5"), (std::vector<std::string>{"F5"}));
    EXPECT_EQ(acceleratorToKeys("<Ctrl>question"), (std::vector<std::string>{"Ctrl", "?"}));
    EXPECT_TRUE(acceleratorToKeys("not-a-key").empty());
}

TEST(MenuIndex, collectsNestedCommandsWithPaths) {
    GMenu* root = g_menu_new();
    GMenu* file = g_menu_new();
    GMenu* section = g_menu_new();
    g_menu_append(section, "_Save", "win.save");
    g_menu_append(section, "Dismiss__me", "win.dismiss");
    g_menu_append_section(file, nullptr, G_MENU_MODEL(section));
    GMenu* layout = g_menu_new();
    GMenuItem* item = g_menu_item_new("_Vertical", nullptr);
    g_menu_item_set_action_and_target_value(item, "win.set-layout-vertical", g_variant_new_boolean(true));
    g_menu_append_item(layout, item);
    g_menu_append_submenu(file, "Layout", G_MENU_MODEL(layout));
    g_menu_append_submenu(root, "_File", G_MENU_MODEL(file));

    auto cmds = collectMenuCommands(G_MENU_MODEL(root));
    ASSERT_EQ(cmds.size(), 3u);
    EXPECT_EQ(cmds[0].label, "Save");
    EXPECT_EQ(cmds[0].path, "File");
    EXPECT_EQ(cmds[1].label, "Dismiss_me");
    EXPECT_EQ(cmds[2].label, "Vertical");
    EXPECT_EQ(cmds[2].path, "File › Layout");
    EXPECT_EQ(cmds[2].detailedAction, "win.set-layout-vertical(true)");

    g_object_unref(item);
    g_object_unref(layout);
    g_object_unref(section);
    g_object_unref(file);
    g_object_unref(root);
}
