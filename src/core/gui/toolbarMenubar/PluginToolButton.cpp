#include "PluginToolButton.h"

#include "config-features.h"  // for ENABLE_PLUGINS

#ifdef ENABLE_PLUGINS

#include <utility>  // for move

#include "gui/toolbarMenubar/ToolbarIcon.h"
#include "plugin/Plugin.h"  // for ToolbarButtonEntry


PluginToolButton::PluginToolButton(ToolbarButtonEntry* t):
        AbstractToolItem(std::move(t->toolbarId), Category::PLUGINS), t(t) {}

PluginToolButton::~PluginToolButton() = default;

auto PluginToolButton::createItem(bool) -> xoj::util::WidgetSPtr {
    GtkWidget* btn = gtk_button_new();
    gtk_widget_set_focus_on_click(btn, false);
    gtk_button_set_has_frame(GTK_BUTTON(btn), false);
    xoj::toolbar::setToolbarButtonIcon(GTK_BUTTON(btn), t->iconName.c_str());
    gtk_widget_set_tooltip_text(btn, t->description.c_str());

    g_signal_connect(btn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
                         auto* te = static_cast<ToolbarButtonEntry*>(d);
                         te->plugin->executeToolbarButton(te);
                     }),
                     this->t);

    return xoj::util::WidgetSPtr(btn, xoj::util::adopt);
}

auto PluginToolButton::getToolDisplayName() const -> std::string { return this->t->description; }

auto PluginToolButton::getNewToolIcon() const -> GtkWidget* {
    return xoj::toolbar::newToolbarIcon(t->iconName.c_str());
}

#endif /* ENABLE_PLUGINS */
