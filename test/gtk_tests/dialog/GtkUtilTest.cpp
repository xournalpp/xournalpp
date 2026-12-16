/*
 * Xournal++
 *
 * This file is part of the Xournal UnitTests
 *
 * @license GNU GPLv2 or later
 */

#include "util/GtkUtil.h"
#include "util/raii/GObjectSPtr.h"

#include "GtkTest.h"

// A toggle button following an action of a group which is neither "win" nor "app" must not be releasable
class UnreleasableToggleButtonCustomGroupTest: public GtkTest {
    void runTest(GtkApplication* app) override {
        GtkWidget* window = gtk_application_window_new(app);

        xoj::util::GObjectSPtr<GSimpleActionGroup> group(g_simple_action_group_new(), xoj::util::adopt);
        xoj::util::GObjectSPtr<GSimpleAction> action(
                g_simple_action_new_stateful("select", G_VARIANT_TYPE_UINT32, g_variant_new_uint32(1)),
                xoj::util::adopt);
        g_action_map_add_action(G_ACTION_MAP(group.get()), G_ACTION(action.get()));
        xoj::util::gtk::insertActionGroup(window, "popover", G_ACTION_GROUP(group.get()));

        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        GtkWidget* button = gtk_toggle_button_new();
        gtk_actionable_set_action_name(GTK_ACTIONABLE(button), "popover.select");
        gtk_actionable_set_action_target_value(GTK_ACTIONABLE(button), g_variant_new_uint32(1));
        xoj::util::gtk::setToggleButtonUnreleasable(GTK_TOGGLE_BUTTON(button));
        gtk_box_append(GTK_BOX(box), button);
        gtk_window_set_child(GTK_WINDOW(window), box);

        ASSERT_TRUE(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(button)));
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(button), false);  // Same as the user clicking on the button
        EXPECT_TRUE(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(button)));

        gtk_window_destroy(GTK_WINDOW(window));
    }
};
TEST_F(UnreleasableToggleButtonCustomGroupTest, selectedButtonOfCustomActionGroupStaysActive) {}
