#include "PageTypeSelectionPopoverGridOnly.h"

#include <string>  // for string

#include <glib.h>
#include <gtk/gtk.h>

#include "control/pagetype/PageTypeHandler.h"  // for PageTypeInfo
#include "gui/dialog/PageTemplateDialog.h"
#include "gui/menus/popoverMenus/PageTypeSelectionPopover.h"
#include "model/PageType.h"  // for PageType
#include "util/Assert.h"
#include "util/GtkUtil.h"

namespace {
constexpr auto G_ACTION_NAMESPACE = "popover";
constexpr auto SELECTION_ACTION_NAME = "select-page-type-template";
}  // namespace


PageTypeSelectionPopoverGridOnly::PageTypeSelectionPopoverGridOnly(PageTypeHandler* typesHandler,
                                                                   const Settings* settings,
                                                                   xoj::popup::PageTemplateDialog* parent):
        PageTypeSelectionMenuBase(typesHandler, settings, SELECTION_ACTION_NAME),
        parent(parent),
        popover(createPopover()) {

    xoj::util::GObjectSPtr<GSimpleActionGroup> group(g_simple_action_group_new(), xoj::util::adopt);
    g_action_map_add_action(G_ACTION_MAP(group.get()), G_ACTION(typeSelectionAction.get()));
    xoj::util::gtk::insertActionGroup(GTK_WIDGET(parent->getWindow()), G_ACTION_NAMESPACE, G_ACTION_GROUP(group.get()));
}

xoj::util::WidgetSPtr PageTypeSelectionPopoverGridOnly::createPopover() {
    std::string prefixedActionName = G_ACTION_NAMESPACE;
    prefixedActionName += ".";
    prefixedActionName += SELECTION_ACTION_NAME;

    GtkWidget* popover = gtk_popover_new();
    GtkWidget* grid = PageTypeSelectionPopover::createPreviewGrid(types->getPageTypes(), prefixedActionName);
    gtk_widget_set_margin_bottom(grid, 10);
    gtk_popover_set_child(GTK_POPOVER(popover), grid);

    return xoj::util::WidgetSPtr(popover, xoj::util::adopt);
}

void PageTypeSelectionPopoverGridOnly::entrySelected(const PageTypeInfo* info) {
    xoj_assert(info);
    parent->changeCurrentPageBackground(*info);
}
