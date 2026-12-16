#include <algorithm>
#include <set>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

#include "control/ToolEnums.h"
#include "enums/Action.enum.h"
#include "gui/ShortcutSheet.h"
#include "gui/inputdevices/BareKeyShortcuts.h"

namespace {
GVariant* toolTarget(ToolType tool) { return g_variant_new_uint64(tool); }
}  // namespace

TEST(KeyRegistry, everyBareKeyTriggersAKnownAction) {
    const auto bindings = xoj::keys::bareKeyBindings();
    ASSERT_FALSE(bindings.empty());
    for (const auto& b: bindings) {
        SCOPED_TRACE(b.keyLabel);
        ASSERT_NE(b.action, nullptr);
        const std::string_view action = b.action;
        ASSERT_TRUE(action.starts_with("win.")) << action;
        EXPECT_TRUE(Action_fromString(action.substr(4)).has_value()) << action;
        if (action == "win.select-tool") {
            EXPECT_GE(b.target, 0);
            EXPECT_LT(b.target, static_cast<gint64>(TOOL_END_ENTRY));
        } else {
            EXPECT_EQ(b.target, -1);
        }
        EXPECT_NE(std::string_view(b.keyLabel), "");
        EXPECT_NE(std::string_view(b.description), "");
        EXPECT_NE(std::string_view(b.group), "");
    }
}

TEST(KeyRegistry, bareKeyLabelsAreUnique) {
    std::set<std::string> labels;
    for (const auto& b: xoj::keys::bareKeyBindings()) {
        EXPECT_TRUE(labels.insert(b.keyLabel).second) << b.keyLabel;
    }
}

TEST(KeyRegistry, sheetRowsAreTheRegistryEntries) {
    // No application and no menu: the sheet is the bare keys and the keys without an action, and nothing else.
    const auto bindings = xoj::keys::bareKeyBindings();
    std::vector<std::string> expected;
    for (const auto& b: bindings) {
        expected.push_back(std::string(b.keyLabel) + "|" + b.description + "|" + b.group);
    }
    expected.push_back("Esc|Close popover or finish editing|Window");

    std::vector<std::string> shown;
    for (const auto& group: collectShortcutGroups(nullptr, nullptr)) {
        for (const auto& row: group.rows) {
            ASSERT_EQ(row.keys.size(), 1u) << row.description;
            shown.push_back(row.keys.front() + "|" + row.description + "|" + group.title);
        }
    }
    std::sort(expected.begin(), expected.end());
    std::sort(shown.begin(), shown.end());
    EXPECT_EQ(shown, expected);
}

TEST(KeyRegistry, sheetEntriesListEveryBareKeyInOrder) {
    std::vector<std::string> fromSheet;
    for (const auto& e: xoj::keys::sheetEntries()) {
        if (e.bareKey) {
            fromSheet.push_back(e.keyLabel);
        }
    }
    std::vector<std::string> fromBindings;
    for (const auto& b: xoj::keys::bareKeyBindings()) {
        fromBindings.push_back(b.keyLabel);
    }
    EXPECT_EQ(fromSheet, fromBindings);
}

TEST(KeyRegistry, sheetOwnsTheWindowAccelerators) {
    EXPECT_TRUE(xoj::keys::isSheetAction("win.command-palette"));
    EXPECT_TRUE(xoj::keys::isSheetAction("win.show-shortcuts"));
    EXPECT_FALSE(xoj::keys::isSheetAction("win.select-tool"));
    EXPECT_FALSE(xoj::keys::isSheetAction("win.save"));
}

TEST(KeyRegistry, paletteHintFindsTheKeyOfAToolCommand) {
    GVariant* pen = g_variant_ref_sink(toolTarget(TOOL_PEN));
    GVariant* eraser = g_variant_ref_sink(toolTarget(TOOL_ERASER));
    GVariant* selectRect = g_variant_ref_sink(toolTarget(TOOL_SELECT_RECT));
    EXPECT_EQ(xoj::keys::bareKeyFor("win.select-tool", pen), std::optional<std::string>("P"));
    EXPECT_EQ(xoj::keys::bareKeyFor("win.select-tool", eraser), std::optional<std::string>("E"));
    // A tool without bare key, a missing target and another action stay unhinted.
    EXPECT_FALSE(xoj::keys::bareKeyFor("win.select-tool", selectRect));
    EXPECT_FALSE(xoj::keys::bareKeyFor("win.select-tool", nullptr));
    EXPECT_FALSE(xoj::keys::bareKeyFor("win.save", nullptr));
    EXPECT_FALSE(xoj::keys::bareKeyFor("win.tool-color", nullptr));
    // The target must have the type of the menu items' targets.
    GVariant* wrongType = g_variant_ref_sink(g_variant_new_int32(TOOL_PEN));
    EXPECT_FALSE(xoj::keys::bareKeyFor("win.select-tool", wrongType));

    EXPECT_EQ(xoj::keys::bareKeyFor("win.tool-draw-rectangle", nullptr), std::optional<std::string>("R"));
    EXPECT_EQ(xoj::keys::bareKeyFor("win.show-shortcuts", nullptr), std::optional<std::string>("?"));
    g_variant_unref(pen);
    g_variant_unref(eraser);
    g_variant_unref(selectRect);
    g_variant_unref(wrongType);
}

TEST(KeyRegistry, everyPaletteHintComesFromABareKeyEntry) {
    // A hint is a key of the table and each key of the table that has a hint names a single command.
    std::set<std::string> labels;
    for (const auto& b: xoj::keys::bareKeyBindings()) {
        labels.insert(b.keyLabel);
        if (b.target >= 0) {
            GVariant* target = g_variant_ref_sink(g_variant_new_uint64(static_cast<guint64>(b.target)));
            EXPECT_EQ(xoj::keys::bareKeyFor(b.action, target), std::optional<std::string>(b.keyLabel));
            g_variant_unref(target);
        }
    }
    EXPECT_TRUE(labels.contains("P"));
}
