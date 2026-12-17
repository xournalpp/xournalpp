#include "PluginDialog.h"

#ifdef ENABLE_PLUGINS

#include <algorithm>
#include <string>  // for string

#include <adwaita.h>
#include <glib.h>

#include "control/settings/Settings.h"     // for Settings
#include "gui/Builder.h"
#include "gui/dialog/PluginDialogEntry.h"  // for PluginDialogEntry
#include "plugin/Plugin.h"                 // for Plugin
#include "plugin/PluginController.h"       // for PluginController

class GladeSearchpath;

constexpr auto UI_FILE = "plugin.ui";
constexpr auto UI_DIALOG_NAME = "pluginDialog";

PluginDialog::PluginDialog(GladeSearchpath* gladeSearchPath, Settings* settings,
                           const std::vector<std::unique_ptr<Plugin>>& pluginList):
        settings(settings) {
    Builder builder(gladeSearchPath, UI_FILE);
    window.reset(GTK_WINDOW(builder.get(UI_DIALOG_NAME)));
    applyButton = builder.get("btOk");

    auto* group = ADW_PREFERENCES_GROUP(builder.get("pluginGroup"));

    // Alphabetical, so that a plugin is easy to find regardless of the order the folders were scanned in
    std::vector<Plugin*> sorted;
    for (auto& p: pluginList) {
        sorted.push_back(p.get());
    }
    std::stable_sort(sorted.begin(), sorted.end(), [](Plugin* a, Plugin* b) {
        return g_utf8_collate(a->getName().c_str(), b->getName().c_str()) < 0;
    });
    for (Plugin* p: sorted) {
        this->plugins.push_back(
                std::make_unique<PluginDialogEntry>(p, gladeSearchPath, group, [this]() { updateApplyButton(); }));
    }

    auto* stack = GTK_STACK(builder.get("contentStack"));
    gtk_stack_set_visible_child_name(stack, this->plugins.empty() ? "empty" : "list");

    g_signal_connect_swapped(builder.get("btCancel"), "clicked", G_CALLBACK(gtk_window_close), this->window.get());
    g_signal_connect_swapped(applyButton, "clicked", G_CALLBACK(+[](PluginDialog* self) {
                                 self->saveSettings();
                                 gtk_window_close(self->window.get());
                             }),
                             this);

    // The first switch is the thing most people come here for: start there
    if (this->plugins.empty()) {
        gtk_window_set_focus(window.get(), builder.get("btCancel"));
    } else {
        this->plugins.front()->focus();
    }
}

void PluginDialog::updateApplyButton() {
    bool changed = std::any_of(plugins.begin(), plugins.end(), [](auto& p) { return p->isChanged(); });
    gtk_widget_set_sensitive(applyButton, changed);
}

void PluginDialog::saveSettings() {
    std::string pluginEnabled;
    std::string pluginDisabled;

    // Save plugin settings
    for (auto&& bcg: this->plugins) { bcg->saveSettings(pluginEnabled, pluginDisabled); }

    settings->setPluginEnabled(pluginEnabled);
    settings->setPluginDisabled(pluginDisabled);
}

#endif
