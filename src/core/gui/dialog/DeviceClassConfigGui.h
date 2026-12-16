/*
 * Xournal++
 *
 * The configuration for a button in the Settings Dialog
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <adwaita.h>
#include <gtk/gtk.h>  // for GtkWidget, GtkBox

#include "control/DeviceListHelper.h"  // for InputDevice

class Settings;
class GladeSearchpath;

class DeviceClassConfigGui {
public:
    DeviceClassConfigGui(GladeSearchpath* gladeSearchPath, GtkBox* box, Settings* settings, bool showApplyBtn = false);
    DeviceClassConfigGui(GladeSearchpath* gladeSearchPath, AdwPreferencesGroup* group, Settings* settings);
    ~DeviceClassConfigGui();

    [[nodiscard]] GtkWidget* getRow() const { return cbDeviceClass; }

public:
    void loadSettings();
    void saveSettings();

    /// Set the device represented by the entry.
    /// Please call saveSettings() beforehand if the settings of the previous device need to be saved.
    void setDevice(const InputDevice& device);

    inline bool representsDevice(const InputDevice& dev) const { return dev == device; }

private:
    Settings* settings;
    InputDevice device;

    GtkWidget* cbDeviceClass;

    /// In the device testing area, the class is saved (to the settings) as soon as it is changed
    bool applyOnChange = false;
    bool hasDevice = false;
    bool loading = false;
    bool compactRow = false;
};
