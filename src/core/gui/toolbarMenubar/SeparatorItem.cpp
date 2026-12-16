#include "SeparatorItem.h"

#include <gtk/gtk.h>

#include "gui/toolbarMenubar/ToolbarIcon.h"
#include "util/i18n.h"
#include "util/raii/GObjectSPtr.h"  // for WidgetSPtr

static constexpr const char* ICON_NAME = "xopp-separator";

SeparatorItem::SeparatorItem(const char* id): AbstractToolItem(id, Category::SEPARATORS) {}

auto SeparatorItem::createItem(bool horizontal) -> xoj::util::WidgetSPtr {
    GtkWidget* sep = gtk_separator_new(horizontal ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL);
    return xoj::util::WidgetSPtr(sep, xoj::util::adopt);
}

auto SeparatorItem::getToolDisplayName() const -> std::string { return _("Separator"); }

auto SeparatorItem::getNewToolIcon() const -> GtkWidget* { return xoj::toolbar::newToolbarIcon(ICON_NAME); }
