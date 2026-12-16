#include "DeviceListDialog.h"

#include <adwaita.h>
#include <gtk/gtk.h>

#include "control/settings/Settings.h"
#include "gui/Builder.h"

#include "DeviceClassConfigGui.h"

constexpr auto UI_FILE_NAME = "deviceList.ui";
constexpr auto UI_MAIN_ID = "deviceListDialog";

DeviceListDialog::DeviceListDialog(GladeSearchpath* gladeSearchPath, Settings* settings): settings(settings) {

    Builder builder(gladeSearchPath, UI_FILE_NAME);
    window.reset(GTK_WINDOW(builder.get(UI_MAIN_ID)));

    auto deviceList = DeviceListHelper::getDeviceList(settings);
    auto* group = ADW_PREFERENCES_GROUP(builder.get("deviceGroup"));
    this->deviceClassConfigs.reserve(deviceList.size());
    GtkWidget* firstRow = nullptr;
    for (const InputDevice& inputDevice: deviceList) {
        auto& entry = this->deviceClassConfigs.emplace_back(gladeSearchPath, group, settings);
        entry.setDevice(inputDevice);
        if (!firstRow) {
            firstRow = entry.getRow();
        }
    }

    auto* stack = GTK_STACK(builder.get("contentStack"));
    gtk_stack_set_visible_child_name(stack, deviceList.empty() ? "empty" : "list");

    // Start on the first device: changing a class is what this window is for
    GtkWidget* initialFocus = firstRow ? firstRow : builder.get("btCancel");
    gtk_window_set_focus(window.get(), initialFocus);
    g_signal_connect(window.get(), "map", G_CALLBACK(+[](GtkWidget* w, gpointer f) {
                         gtk_widget_grab_focus(GTK_WIDGET(f));
                         g_signal_handlers_disconnect_by_data(w, f);
                     }),
                     initialFocus);

    g_signal_connect_swapped(builder.get("btCancel"), "clicked", G_CALLBACK(gtk_window_close), this->window.get());
    g_signal_connect_swapped(builder.get("btOk"), "clicked", G_CALLBACK(+[](DeviceListDialog* self) {
                                 self->saveSettings();
                                 gtk_window_close(self->window.get());
                             }),
                             this);
}

void DeviceListDialog::saveSettings() {
    this->settings->transactionStart();
    for (auto& deviceClassConfigGui: this->deviceClassConfigs) {
        deviceClassConfigGui.saveSettings();
    }
    this->settings->transactionEnd();
}
