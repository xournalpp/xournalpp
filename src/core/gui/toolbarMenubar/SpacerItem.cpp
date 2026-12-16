#include "SpacerItem.h"

#include <gtk/gtk.h>

#include "gui/toolbarMenubar/ToolbarIcon.h"
#include "util/i18n.h"
#include "util/raii/GObjectSPtr.h"  // for WidgetSPtr

static constexpr const char* ICON_NAME = "xopp-spacer";

SpacerItem::SpacerItem(const char* id): AbstractToolItem(id, Category::SEPARATORS) {}

auto SpacerItem::createItem(bool horizontal) -> xoj::util::WidgetSPtr {
    GtkWidget* spacer = gtk_separator_new(horizontal ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(spacer, "spacer");
    if (horizontal) {
        gtk_widget_set_hexpand(spacer, true);
    } else {
        gtk_widget_set_vexpand(spacer, true);
    }
    return xoj::util::WidgetSPtr(spacer, xoj::util::adopt);
}

auto SpacerItem::getToolDisplayName() const -> std::string { return _("Spacer"); }

auto SpacerItem::getNewToolIcon() const -> GtkWidget* { return xoj::toolbar::newToolbarIcon(ICON_NAME); }
