#include "PluginDialogEntry.h"

#ifdef ENABLE_PLUGINS

#include <algorithm>  // for replace

#include <gtk/gtk.h>

#include "gui/Builder.h"
#include "plugin/Plugin.h"
#include "util/i18n.h"

#include "filesystem.h"  // for path

class GladeSearchpath;

constexpr auto UI_FILE = "pluginEntry.ui";
constexpr auto UI_WIDGET_NAME = "pluginRow";

/// Sets the value of a "property" row, hides the row if there is nothing to show
static void setRowValue(Builder& builder, const char* id, const std::string& value) {
    auto* row = ADW_ACTION_ROW(builder.get(id));
    adw_action_row_set_subtitle(row, value.c_str());
    gtk_widget_set_visible(GTK_WIDGET(row), !value.empty());
}

PluginDialogEntry::PluginDialogEntry(Plugin* plugin, GladeSearchpath* gladeSearchPath, AdwPreferencesGroup* group,
                                     std::function<void()> onChanged):
        plugin(plugin), onChanged(std::move(onChanged)) {
    Builder builder(gladeSearchPath, UI_FILE);
    auto* row = ADW_EXPANDER_ROW(builder.get(UI_WIDGET_NAME));
    adw_preferences_group_add(group, GTK_WIDGET(row));  // the group takes ownership
    stateSwitch = GTK_SWITCH(builder.get("swEnabled"));

    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), plugin->getName().c_str());

    // The one line under the name is the description with line breaks flattened; the full text is in the details
    std::string description = plugin->getDescription();
    std::replace(description.begin(), description.end(), '\n', ' ');
    adw_expander_row_set_subtitle(row, description.c_str());

    setRowValue(builder, "rowDescription", plugin->getDescription());
    setRowValue(builder, "rowAuthor", plugin->getAuthor());
    setRowValue(builder, "rowVersion", plugin->getVersion());
    setRowValue(builder, "rowPath", char_cast(plugin->getPath().u8string().c_str()));
    // Keeps the wording of the former check button ("default enabled" / "default disabled")
    setRowValue(builder, "rowDefault", plugin->isDefaultEnabled() ? _("Enabled") : _("Disabled"));

    gtk_switch_set_active(stateSwitch, plugin->isEnabled());
    g_signal_connect(stateSwitch, "notify::active", G_CALLBACK(+[](GObject*, GParamSpec*, gpointer d) {
                         auto* self = static_cast<PluginDialogEntry*>(d);
                         if (self->onChanged) {
                             self->onChanged();
                         }
                     }),
                     this);
}

auto PluginDialogEntry::isChanged() const -> bool {
    return static_cast<bool>(gtk_switch_get_active(stateSwitch)) != plugin->isEnabled();
}

void PluginDialogEntry::focus() { gtk_widget_grab_focus(GTK_WIDGET(stateSwitch)); }

auto PluginDialogEntry::getName() const -> const std::string& { return plugin->getName(); }

void PluginDialogEntry::saveSettings(std::string& pluginEnabled, std::string& pluginDisabled) {
    bool state = gtk_switch_get_active(stateSwitch);

    if (state == plugin->isDefaultEnabled()) {
        return;
    }

    if (state) {
        if (!pluginEnabled.empty()) {
            pluginEnabled += ",";
        }
        pluginEnabled.append(char_cast(plugin->getPath().u8string()));
    } else {
        if (!pluginDisabled.empty()) {
            pluginDisabled += ",";
        }
        pluginDisabled.append(char_cast(plugin->getPath().u8string()));
    }
}

#endif
