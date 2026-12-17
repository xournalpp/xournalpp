#include "DeviceClassConfigGui.h"

#include <string>  // for allocator, char_traits

#include <adwaita.h>

#include "control/DeviceListHelper.h"        // for InputDevice
#include "control/settings/Settings.h"       // for Settings
#include "control/settings/SettingsEnums.h"  // for InputDeviceTypeOption
#include "gui/Builder.h"                     // for Builder
#include "util/Assert.h"                     // for xoj_assert
#include "util/i18n.h"                       // for _

class GladeSearchpath;

constexpr auto UI_FILE = "settingsDeviceClassConfig.ui";
constexpr auto UI_WIDGET_NAME = "deviceClassBox";

DeviceClassConfigGui::DeviceClassConfigGui(GladeSearchpath* gladeSearchPath, GtkBox* box, Settings* settings,
                                           bool showApplyBtn):
        settings(settings), applyOnChange(showApplyBtn) {
    Builder builder(gladeSearchPath, UI_FILE);
    gtk_box_append(box, builder.get(UI_WIDGET_NAME));  // box takes ownership of it all!

    this->cbDeviceClass = builder.get("cbDeviceClass");

    if (applyOnChange) {
        // No device yet: the row stays disabled until the user touches a device in the testing area
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(cbDeviceClass), _("Last device used"));
        adw_action_row_set_subtitle(ADW_ACTION_ROW(cbDeviceClass), _("Use a device in the test area above"));
        gtk_widget_set_sensitive(cbDeviceClass, false);
        g_signal_connect(cbDeviceClass, "notify::selected", G_CALLBACK(+[](GObject*, GParamSpec*, gpointer d) {
                             auto* self = static_cast<DeviceClassConfigGui*>(d);
                             if (!self->loading && self->hasDevice) {
                                 self->saveSettings();
                             }
                         }),
                         this);
    }
}

DeviceClassConfigGui::DeviceClassConfigGui(GladeSearchpath* gladeSearchPath, AdwPreferencesGroup* group,
                                           Settings* settings):
        settings(settings), compactRow(true) {
    Builder builder(gladeSearchPath, UI_FILE);
    GtkWidget* listBox = builder.get(UI_WIDGET_NAME);
    this->cbDeviceClass = builder.get("cbDeviceClass");

    g_object_ref(this->cbDeviceClass);
    gtk_list_box_remove(GTK_LIST_BOX(listBox), this->cbDeviceClass);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(this->cbDeviceClass), nullptr);
    adw_preferences_group_add(group, this->cbDeviceClass);
    g_object_unref(this->cbDeviceClass);
}

DeviceClassConfigGui::~DeviceClassConfigGui() = default;

void DeviceClassConfigGui::setDevice(const InputDevice& d) {
    this->device = d;
    this->hasDevice = true;
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(this->cbDeviceClass),
                                  (device.getName() + " (" + device.getType() + ")").c_str());
    if (!this->compactRow) {
        adw_action_row_set_subtitle(ADW_ACTION_ROW(this->cbDeviceClass), _("Class of device"));
    }
    gtk_widget_set_sensitive(cbDeviceClass, true);

    loadSettings();
}

void DeviceClassConfigGui::loadSettings() {
    // Get device class of device if available
    // Dropdown order in settingsDeviceClassConfig.ui matches InputDeviceTypeOption (0..4):
    // 0: Disabled, 1: Mouse, 2: Pen, 3: Eraser, 4: Touchscreen
    InputDeviceTypeOption deviceType =
            this->settings->getDeviceClassForDevice(this->device.getName(), this->device.getSource());
    guint idx = static_cast<guint>(deviceType);
    if (idx > static_cast<guint>(InputDeviceTypeOption::Touchscreen)) {
        idx = 0;
    }
    this->loading = true;
    adw_combo_row_set_selected(ADW_COMBO_ROW(this->cbDeviceClass), idx);
    this->loading = false;
}

void DeviceClassConfigGui::saveSettings() {
    guint selected = adw_combo_row_get_selected(ADW_COMBO_ROW(this->cbDeviceClass));
    xoj_assert(selected != GTK_INVALID_LIST_POSITION);
    auto deviceClass = static_cast<InputDeviceTypeOption>(selected);
    this->settings->setDeviceClassForDevice(this->device.getName(), this->device.getSource(), deviceClass);
}
