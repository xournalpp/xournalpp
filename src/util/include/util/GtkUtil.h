/*
 * Xournal++
 * Helper function for setting up some GtkWidget
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <optional>

#include <cairo.h>
#include <gtk/gtk.h>

#include "util/raii/GObjectSPtr.h"

namespace xoj::util::gtk {
/**
 * @brief if `btn` has the GtkActionable properties action-name and action-target set, and a corresponding action has
 * been added to any ascendent's GActionMap, then make the ToggleButton to never be unset when clicking on it. Only
 * changing the action state can unset the button (e.g. by clicking on another button with the same action but a
 * different state).
 */
void setToggleButtonUnreleasable(GtkToggleButton* btn);

/**
 * @brief Same as gtk_widget_insert_action_group(), but also remembers the group on the widget so that
 * setToggleButtonUnreleasable() can find actions whose prefix is neither "win" nor "app" (GTK4 offers no public way
 * to fetch a previously inserted group). Use it for every group a "unreleasable" toggle button relies on.
 */
void insertActionGroup(GtkWidget* widget, const char* prefix, GActionGroup* group);

/**
 * @brief Make so a widget is automatically enabled/disabled whenever the given action is
 */
void setWidgetFollowActionEnabled(GtkWidget* w, GAction* a);

/**
 * @brief returns the user-space DPI (i.e. scaled by HiDPI scaling) of the monitor the widget is on.
 * Return std::nullopt if the widget is not realized, or if the monitor reports an invalid physical size
 * (e.g. RDP sessions or monitors with missing EDID data)
 */
std::optional<double> getWidgetDPI(GtkWidget* w);

/**
 * @brief Convert a Cairo image surface into an immutable GdkTexture backed by copied pixel bytes.
 * Returns an empty GObjectSPtr if `surface` is null or has non-positive dimensions.
 */
xoj::util::GObjectSPtr<GdkTexture> cairoSurfaceToGdkTexture(cairo_surface_t* surface);
};  // namespace xoj::util::gtk
