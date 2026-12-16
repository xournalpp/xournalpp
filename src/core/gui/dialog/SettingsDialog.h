/*
 * Xournal++
 *
 * Settings Dialog
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <functional>
#include <string>  // for string
#include <vector>  // for vector

#include <gtk/gtk.h>  // for GtkWidget, GtkWindow

#include "audio/DeviceInfo.h"                    // for DeviceInfo
#include "control/tools/StrokeStabilizerEnum.h"  // for AveragingMethod, Pre...
#include "gui/Builder.h"
#include "util/raii/AliveFlag.h"
#include "util/raii/GSourceURef.h"
#include "util/raii/GtkWindowUPtr.h"

#include "ButtonConfigGui.h"
#include "LanguageConfigGui.h"
#include "LatexSettingsPanel.h"
#include "SettingsDialogPaletteTab.h"
#include "config-features.h"  // for ENABLE_AUDIO
#include "filesystem.h"       // for path

class Control;
class Settings;
class DeviceTestingArea;

struct Palette;

class SettingsDialog {
public:
    SettingsDialog(GladeSearchpath* gladeSearchPath, Settings* settings, Control* control,
                   const std::vector<fs::path>& paletteDirectories, std::function<void()> callback);
    ~SettingsDialog();

    inline GtkWindow* getWindow() const { return window.get(); }

private:
    void save();
    void setDpi(int dpi);

    /**
     * Set active regions
     */
    void enableWithCheckbox(const std::string& checkbox, const std::string& widget);
    void disableWithCheckbox(const std::string& checkbox, const std::string& widget);
    void enableWithEnabledCheckbox(const std::string& checkbox, const std::string& widget);

    /*
     * Listeners for changes to settings.
     */
    void customHandRecognitionToggled();
    void customStylusIconTypeChanged();

    /**
     * Update whether options can be selected, tooltips, etc. for
     * pressure sensitivity options (e.g. pressure multiplier).
     */
    void updatePressureSensitivityOptions();

private:
    /// Whether a change of the settings has to be applied when the window gets closed
    bool changed = false;
    /// Set by the destructor: the window is then torn down without applying anything
    bool beingDeleted = false;
    /// All the spin rows (their text is committed when the window gets closed)
    std::vector<GtkWidget*> spinRows;
    /// Connect the widgets so that changed is set when the user modifies a setting
    void trackChanges(GtkWidget* widget);
    /// Save the settings (if modified) and, if runCallback is set, run the callback. Applies at most once.
    void applyOnClose(bool runCallback = true);
    std::string pressureScaleDescription;

    void load();
    void loadCheckbox(const char* name, bool value);
    bool getCheckbox(const char* name);

    void loadSlider(const char* name, double value);
    double getSlider(const char* name);

    void initMouseButtonEvents(GladeSearchpath* gladeSearchPath);

    void showStabilizerAvMethodOptions(StrokeStabilizer::AveragingMethod method);
    void showStabilizerPreprocessorOptions(StrokeStabilizer::Preprocessor preprocessor);

#ifdef ENABLE_AUDIO
    void setAudioRecordingFolder(fs::path folder);
#endif

private:
    Settings* settings = nullptr;
    Control* control = nullptr;
    GtkWidget* callib = nullptr;
    int dpi = 72;

#ifdef ENABLE_AUDIO
    fs::path audioRecordingsFolder;
    std::vector<DeviceInfo> audioInputDevices;
    std::vector<DeviceInfo> audioOutputDevices;
#endif

    Builder builder;
    xoj::util::GtkWindowUPtr window;

    std::unique_ptr<DeviceTestingArea> deviceTestingArea;

    LanguageConfigGui languageConfig;
    std::vector<std::unique_ptr<ButtonConfigGui>> buttonConfigs;

    LatexSettingsPanel latexPanel;
    SettingsDialogPaletteTab paletteTab;

    std::function<void()> callback;

    xoj::util::GSourceURef mapIdle;
    xoj::util::AliveFlag aliveFlag;
};
