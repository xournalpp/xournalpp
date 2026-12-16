#include "SettingsDialog.h"

#include <algorithm>    // for max
#include <cmath>        // for lround
#include <cstddef>      // for NULL, size_t
#include <type_traits>  // for __underlying_type_im...

#include <adwaita.h>
#include <gdk/gdk.h>      // for GdkRGBA, GdkRectangle
#include <glib-object.h>  // for G_CALLBACK, g_signal...

#include "control/AudioController.h"             // for AudioController
#include "control/Control.h"                     // for Control
#include "control/settings/Settings.h"           // for Settings, SElement
#include "control/settings/SettingsEnums.h"      // for STYLUS_CURSOR_ARROW
#include "control/tools/StrokeStabilizerEnum.h"  // for AveragingMethod, Pre...
#include "gui/MainWindow.h"                      // for MainWindow
#include "gui/XournalView.h"                     // for XournalView
#include "gui/toolbarMenubar/ToolMenuHandler.h"  // for ToolMenuHandler
#include "gui/toolbarMenubar/icon/ColorIcon.h"
#include "gui/toolbarMenubar/model/ColorPalette.h"  // for Palette
#include "gui/widgets/ZoomCallib.h"                 // for zoomcallib_new, zoom...
#include "model/PageType.h"                         // for PageType
#include "util/Color.h"                             // for GdkRGBA_to_argb, rgb...
#include "util/GtkUtil.h"                           // for getWidgetDPI
#include "util/PathUtil.h"                          // for fromGFile
#include "util/Util.h"                              // for systemWithMessage
#include <gtk/gtk.h>
#include "util/i18n.h"                              // for _

#include "config-features.h"  // for ENABLE_GTK_SOURCEVIEW
#ifdef ENABLE_GTK_SOURCEVIEW
#include <gtksourceview/gtksource.h>  // for GTK_SOURCE_IS_STYLE_SCHEME_CHOOSER
#endif

#include "util/raii/CStringWrapper.h"               // for OwnedCString
#include "util/raii/CairoWrappers.h"                // for CairoSurfaceSPtr
#include "util/safe_casts.h"                        // for round_cast
#include "util/utf8_view.h"                         // for utf8

#include "ButtonConfigGui.h"       // for ButtonConfigGui
#include "DeviceTestingArea.h"     // for DeviceTestingArea
#include "LanguageConfigGui.h"     // for LanguageConfigGui
#include "LatexSettingsPanel.h"    // for LatexSettingsPanel
#include "XojOpenDlg.h"            // for showSelectFolderDialog
#include "filesystem.h"            // for is_directory

class GladeSearchpath;

using std::string;
using std::vector;

constexpr auto UI_FILE = "settings.ui";
constexpr auto UI_DIALOG_NAME = "settingsDialog";

namespace {
inline bool isActive(GtkWidget* w) {
    if (ADW_IS_SWITCH_ROW(w)) {
        return adw_switch_row_get_active(ADW_SWITCH_ROW(w));
    }
    return gtk_check_button_get_active(GTK_CHECK_BUTTON(w));
}
inline void setActive(GtkWidget* w, bool value) {
    if (ADW_IS_SWITCH_ROW(w)) {
        adw_switch_row_set_active(ADW_SWITCH_ROW(w), value);
    } else {
        gtk_check_button_set_active(GTK_CHECK_BUTTON(w), value);
    }
}
inline double spinValue(GtkWidget* w) { return adw_spin_row_get_value(ADW_SPIN_ROW(w)); }
inline int spinInt(GtkWidget* w) { return static_cast<int>(std::lround(spinValue(w))); }
inline void setSpin(GtkWidget* w, double value) { adw_spin_row_set_value(ADW_SPIN_ROW(w), value); }
}  // namespace

SettingsDialog::SettingsDialog(GladeSearchpath* gladeSearchPath, Settings* settings, Control* control,
                               const std::vector<fs::path>& paletteDirectories, std::function<void()> callback):
        settings(settings),
        control(control),
        callib(zoomcallib_new()),
        builder(gladeSearchPath, UI_FILE),
        window(GTK_WINDOW(builder.get(UI_DIALOG_NAME))),
        languageConfig(builder.get("cbLanguage"), settings),
        latexPanel(gladeSearchPath),
        paletteTab(gladeSearchPath, paletteDirectories),
        callback(callback) {

    // Pages are listed in the order LaTeX, Language, Palette: re-add the language page behind the LaTeX page
    {
        auto* prefWindow = ADW_PREFERENCES_WINDOW(window.get());
        auto* languagePage = ADW_PREFERENCES_PAGE(builder.get("pageLanguage"));
        g_object_ref(languagePage);
        adw_preferences_window_remove(prefWindow, languagePage);
        adw_preferences_window_add(prefWindow, ADW_PREFERENCES_PAGE(latexPanel.getPanel()));
        adw_preferences_window_add(prefWindow, languagePage);
        adw_preferences_window_add(prefWindow, ADW_PREFERENCES_PAGE(paletteTab.getPanel()));
        g_object_unref(languagePage);
    }

    gtk_box_append(GTK_BOX(builder.get("zoomVBox")), callib);

    initMouseButtonEvents(gladeSearchPath);

    GtkBox* container = GTK_BOX(builder.get("boxInputDeviceTest"));
    deviceTestingArea = std::make_unique<DeviceTestingArea>(gladeSearchPath, container, this->settings);

    g_signal_connect(GTK_RANGE(builder.get("zoomCallibSlider")), "value-changed",
                     G_CALLBACK(+[](GtkRange* range, gpointer self) {
                         static_cast<SettingsDialog*>(self)->setDpi(round_cast<int>(gtk_range_get_value(range)));
                     }),
                     this);

    g_signal_connect_swapped(builder.get("cbEnablePressureInference"), "notify::active",
                             G_CALLBACK(+[](SettingsDialog* self) { self->updatePressureSensitivityOptions(); }), this);

    g_signal_connect_swapped(builder.get("cbSettingPresureSensitivity"), "notify::active",
                             G_CALLBACK(+[](SettingsDialog* self) { self->updatePressureSensitivityOptions(); }), this);

    g_signal_connect_swapped(
            builder.get("cbAutosave"), "notify::active",
            G_CALLBACK(+[](SettingsDialog* self) { self->enableWithCheckbox("cbAutosave", "spAutosaveTimeout"); }),
            this);

    g_signal_connect_swapped(builder.get("cbIgnoreFirstStylusEvents"), "notify::active",
                             G_CALLBACK(+[](SettingsDialog* self) {
                                 self->enableWithCheckbox("cbIgnoreFirstStylusEvents", "spNumIgnoredStylusEvents");
                             }),
                             this);

    // Reset the default names
    g_signal_connect_swapped(builder.get("btResetSaveName"), "clicked", G_CALLBACK(+[](SettingsDialog* self) {
                                 gtk_editable_set_text(GTK_EDITABLE(self->builder.get("txtDefaultSaveName")),
                                                       _("%F-Note-%H-%M"));
                             }),
                             this);
    g_signal_connect_swapped(builder.get("btResetPdfName"), "clicked", G_CALLBACK(+[](SettingsDialog* self) {
                                 gtk_editable_set_text(GTK_EDITABLE(self->builder.get("txtDefaultPdfName")),
                                                       _("%{name}_annotated"));
                             }),
                             this);

    g_signal_connect_swapped(builder.get("btTestEnable"), "clicked", G_CALLBACK(+[](SettingsDialog* self) {
                                 Util::systemWithMessage(gtk_editable_get_text(
                                         GTK_EDITABLE(self->builder.get("txtEnableTouchCommand"))));
                             }),
                             this);

    g_signal_connect_swapped(builder.get("btTestDisable"), "clicked", G_CALLBACK(+[](SettingsDialog* self) {
                                 Util::systemWithMessage(gtk_editable_get_text(
                                         GTK_EDITABLE(self->builder.get("txtDisableTouchCommand"))));
                             }),
                             this);

    g_signal_connect_swapped(builder.get("cbAddVerticalSpace"), "notify::active", G_CALLBACK(+[](SettingsDialog* self) {
                                 self->enableWithCheckbox("cbAddVerticalSpace", "spAddVerticalSpaceAbove");
                                 self->enableWithCheckbox("cbAddVerticalSpace", "spAddVerticalSpaceBelow");
                             }),
                             this);

    g_signal_connect_swapped(builder.get("cbAddHorizontalSpace"), "notify::active",
                             G_CALLBACK(+[](SettingsDialog* self) {
                                 self->enableWithCheckbox("cbAddHorizontalSpace", "spAddHorizontalSpaceLeft");
                                 self->enableWithCheckbox("cbAddHorizontalSpace", "spAddHorizontalSpaceRight");
                             }),
                             this);

    g_signal_connect_swapped(builder.get("cbUnlimitedScrolling"), "notify::active",
                             G_CALLBACK(+[](SettingsDialog* self) {
                                 self->disableWithCheckbox("cbUnlimitedScrolling", "cbAddHorizontalSpace");
                                 self->disableWithCheckbox("cbUnlimitedScrolling", "cbAddVerticalSpace");
                                 self->enableWithEnabledCheckbox("cbAddHorizontalSpace", "spAddHorizontalSpaceLeft");
                                 self->enableWithEnabledCheckbox("cbAddVerticalSpace", "spAddVerticalSpaceAbove");
                                 self->enableWithEnabledCheckbox("cbAddHorizontalSpace", "spAddHorizontalSpaceRight");
                                 self->enableWithEnabledCheckbox("cbAddVerticalSpace", "spAddVerticalSpaceBelow");
                             }),
                             this);

    g_signal_connect_swapped(builder.get("cbDrawDirModsEnabled"), "notify::active",
                             G_CALLBACK(+[](SettingsDialog* self) {
                                 self->enableWithCheckbox("cbDrawDirModsEnabled", "spDrawDirModsRadius");
                             }),
                             this);

    g_signal_connect_swapped(builder.get("cbStrokeFilterEnabled"), "notify::active",
                             G_CALLBACK(+[](SettingsDialog* self) {
                                 self->enableWithCheckbox("cbStrokeFilterEnabled", "spStrokeIgnoreTime");
                                 self->enableWithCheckbox("cbStrokeFilterEnabled", "spStrokeIgnoreLength");
                                 self->enableWithCheckbox("cbStrokeFilterEnabled", "spStrokeSuccessiveTime");
                                 self->enableWithCheckbox("cbStrokeFilterEnabled", "cbTrySelectOnStrokeFiltered");
                             }),
                             this);

    g_signal_connect_swapped(builder.get("cbDisableAudio"), "notify::active", G_CALLBACK(+[](SettingsDialog* self) {
                                 self->disableWithCheckbox("cbDisableAudio", "sidAudio1");
                                 self->disableWithCheckbox("cbDisableAudio", "sidAudio2");
                                 self->disableWithCheckbox("cbDisableAudio", "sidAudio3");
                                 self->disableWithCheckbox("cbDisableAudio", "sidAudio4");
                             }),
                             this);

    g_signal_connect_swapped(builder.get("cbDisableTouchOnPenNear"), "notify::active",
                             G_CALLBACK(+[](SettingsDialog* self) { self->customHandRecognitionToggled(); }), this);

    g_signal_connect_swapped(builder.get("cbTouchDisableMethod"), "notify::selected",
                             G_CALLBACK(+[](SettingsDialog* self) { self->customHandRecognitionToggled(); }), this);

    g_signal_connect_swapped(builder.get("cbEnableZoomGestures"), "notify::active",
                             G_CALLBACK(+[](SettingsDialog* self) {
                                 self->enableWithCheckbox("cbEnableZoomGestures", "spTouchZoomStartThreshold");
                             }),
                             this);

    g_signal_connect_swapped(builder.get("cbStylusCursorType"), "notify::selected",
                             G_CALLBACK(+[](SettingsDialog* self) { self->customStylusIconTypeChanged(); }), this);

    g_signal_connect_swapped(builder.get("cbHighlightPosition"), "notify::active",
                             G_CALLBACK(+[](SettingsDialog* self) { self->customStylusIconTypeChanged(); }), this);

    g_signal_connect(builder.get("cbStabilizerAveragingMethods"), "notify::selected",
                     G_CALLBACK(+[](GObject* dropDown, GParamSpec*, gpointer self) {
                         static_cast<SettingsDialog*>(self)->showStabilizerAvMethodOptions(
                                 static_cast<StrokeStabilizer::AveragingMethod>(
                                         adw_combo_row_get_selected(ADW_COMBO_ROW(dropDown))));
                     }),
                     this);

    g_signal_connect(builder.get("cbStabilizerPreprocessors"), "notify::selected",
                     G_CALLBACK(+[](GObject* dropDown, GParamSpec*, gpointer self) {
                         static_cast<SettingsDialog*>(self)->showStabilizerPreprocessorOptions(
                                 static_cast<StrokeStabilizer::Preprocessor>(
                                         adw_combo_row_get_selected(ADW_COMBO_ROW(dropDown))));
                     }),
                     this);

    g_signal_connect_swapped(builder.get("cbUseSpacesAsTab"), "notify::active", G_CALLBACK(+[](SettingsDialog* self) {
                                 self->enableWithCheckbox("cbUseSpacesAsTab", "sbNumberOfSpacesForTab");
                             }),
                             this);

#ifdef ENABLE_AUDIO
    g_signal_connect(builder.get("fcAudioPath"), "activated", G_CALLBACK(+[](AdwActionRow* row, gpointer d) {
                         auto* self = static_cast<SettingsDialog*>(d);
                         xoj::OpenDlg::showSelectFolderDialog(
                                 GTK_WINDOW(gtk_widget_get_ancestor(GTK_WIDGET(row), GTK_TYPE_WINDOW)),
                                 _("Select folder for audio recordings"), self->audioRecordingsFolder,
                                 [self, alive = self->aliveFlag.token()](fs::path p) {
                                     if (!alive) {
                                         return;
                                     }
                                     self->setAudioRecordingFolder(std::move(p));
                                 });
                     }),
                     this);
#endif

    load();

    // The first keyboard focus goes to the first setting of the first page
    gtk_window_set_focus(window.get(), builder.get("cbAutosave"));

    // Settings are applied when the window is closed (Escape, close button, Ctrl+W), if anything has been changed
    trackChanges(GTK_WIDGET(window.get()));
    g_signal_connect(window.get(), "close-request", G_CALLBACK(+[](GtkWindow*, gpointer d) -> gboolean {
                         static_cast<SettingsDialog*>(d)->applyOnClose();
                         return false;  // Let the other handlers close and delete the window
                     }),
                     this);
    // The window can also go away without any close-request (e.g. destroyed with its parent when the application
    // quits, or hidden programmatically). Save the pending changes then (the window is still intact when it gets
    // unmapped). Do not run the callback: it refreshes the main window, which may be going away as well.
    // The "changed" flag guards against applying twice.
    g_signal_connect(window.get(), "unmap", G_CALLBACK(+[](GtkWidget*, gpointer d) {
                         auto* self = static_cast<SettingsDialog*>(d);
                         if (!self->beingDeleted) {
                             self->applyOnClose(false);
                         }
                     }),
                     this);
    // Changes done while loading the window (e.g. the automatic DPI) are not changes done by the user
    g_signal_connect(window.get(), "map", G_CALLBACK(+[](GtkWidget*, gpointer d) {
                         auto* self = static_cast<SettingsDialog*>(d);
                         self->mapIdle = g_idle_add(
                                 +[](gpointer data) -> gboolean {
                                     auto* dlg = static_cast<SettingsDialog*>(data);
                                     dlg->mapIdle.consume();
                                     dlg->changed = false;
                                     return G_SOURCE_REMOVE;
                                 },
                                 self);
                     }),
                     this);
}

SettingsDialog::~SettingsDialog() {
    // The window is destroyed after this body ran: do not apply anything while it is torn down
    beingDeleted = true;
    aliveFlag.invalidate();
    mapIdle.cancel();
}

void SettingsDialog::trackChanges(GtkWidget* widget) {
    auto markChanged = G_CALLBACK(+[](SettingsDialog* self) { self->changed = true; });
    if (ADW_IS_SWITCH_ROW(widget)) {
        g_signal_connect_swapped(widget, "notify::active", markChanged, this);
    } else if (ADW_IS_SPIN_ROW(widget)) {
        g_signal_connect_swapped(widget, "notify::value", markChanged, this);
        spinRows.push_back(widget);
    } else if (ADW_IS_COMBO_ROW(widget)) {
        g_signal_connect_swapped(widget, "notify::selected", markChanged, this);
    } else if (ADW_IS_ENTRY_ROW(widget)) {
        g_signal_connect_swapped(widget, "changed", markChanged, this);
    } else if (GTK_IS_COLOR_DIALOG_BUTTON(widget)) {
        g_signal_connect_swapped(widget, "notify::rgba", markChanged, this);
    } else if (GTK_IS_FONT_DIALOG_BUTTON(widget)) {
        g_signal_connect_swapped(widget, "notify::font-desc", markChanged, this);
    } else if (GTK_IS_RANGE(widget)) {
        g_signal_connect_swapped(widget, "value-changed", markChanged, this);
    } else if (GTK_IS_LIST_BOX(widget)) {
        g_signal_connect_swapped(widget, "selected-rows-changed", markChanged, this);
    } else if (GTK_IS_CHECK_BUTTON(widget)) {
        g_signal_connect_swapped(widget, "toggled", markChanged, this);
    } else if (const char* id = GTK_IS_BUILDABLE(widget) ? gtk_buildable_get_buildable_id(GTK_BUILDABLE(widget)) :
                                                           nullptr) {
        // Rows showing a chosen file or folder
        if (std::string_view(id) == "fcAudioPath") {
            g_signal_connect_swapped(widget, "notify::subtitle", markChanged, this);
        } else if (std::string_view(id) == "lbTemplateFile") {
            g_signal_connect_swapped(widget, "notify::label", markChanged, this);
        }
    }
#ifdef ENABLE_GTK_SOURCEVIEW
    if (GTK_SOURCE_IS_STYLE_SCHEME_CHOOSER(widget)) {
        g_signal_connect_swapped(widget, "notify::style-scheme", G_CALLBACK(+[](SettingsDialog* self) { self->changed = true; }),
                                 this);
    }
#endif

    for (GtkWidget* child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        trackChanges(child);
    }
}

void SettingsDialog::applyOnClose(bool runCallback) {
    // A number typed in a spin row is only taken into account once it is committed
    for (GtkWidget* row: spinRows) {
        adw_spin_row_update(ADW_SPIN_ROW(row));
    }
    if (!changed) {
        return;
    }
    changed = false;
    save();
    if (runCallback) {
        callback();
    }
}

void SettingsDialog::initMouseButtonEvents(GladeSearchpath* gladeSearchPath) {
    auto emplaceButton = [gladeSearchPath, &btns = buttonConfigs, settings = settings, &bld = builder](
                                 const char* group, Button button, const char* title = nullptr, bool withDevice = false) {
        btns.emplace_back(std::make_unique<ButtonConfigGui>(gladeSearchPath, bld.get(group), settings, button,
                                                            withDevice, title));
    };

    emplaceButton("groupMouseButtons", BUTTON_MOUSE_LEFT, _("Left Mouse Button"));
    emplaceButton("groupMouseButtons", BUTTON_MOUSE_MIDDLE, _("Middle Mouse Button"));
    emplaceButton("groupMouseButtons", BUTTON_MOUSE_RIGHT, _("Right Mouse Button"));
    emplaceButton("groupMouseButtons", BUTTON_MOUSE_4, _("4th Mouse Button"));
    emplaceButton("groupMouseButtons", BUTTON_MOUSE_5, _("5th Mouse Button"));
    emplaceButton("groupStylusButtons", BUTTON_STYLUS_ONE, _("Button 1"));
    emplaceButton("groupStylusButtons", BUTTON_STYLUS_TWO, _("Button 2"));
    emplaceButton("groupStylusButtons", BUTTON_ERASER, _("Eraser"));
    emplaceButton("groupTouchDevice", BUTTON_TOUCH, nullptr, true);
    emplaceButton("groupDefaultTool", BUTTON_DEFAULT);
}

void SettingsDialog::setDpi(int dpi) {
    if (this->dpi == dpi) {
        return;
    }

    this->dpi = dpi;
    zoomcallib_set_val(ZOOM_CALLIB(callib), dpi);
}

void SettingsDialog::loadCheckbox(const char* name, bool value) { setActive(builder.get(name), value); }

auto SettingsDialog::getCheckbox(const char* name) -> bool { return isActive(builder.get(name)); }

void SettingsDialog::loadSlider(const char* name, double value) {
    GtkRange* range = GTK_RANGE(builder.get(name));
    gtk_range_set_value(range, value);
}

auto SettingsDialog::getSlider(const char* name) -> double {
    GtkRange* range = GTK_RANGE(builder.get(name));
    return gtk_range_get_value(range);
}

/**
 * Checkbox was toggled, enable / disable it
 */
void SettingsDialog::enableWithCheckbox(const string& checkboxId, const string& widgetId) {
    bool enabled = isActive(builder.get(checkboxId));
    gtk_widget_set_sensitive(builder.get(widgetId), enabled);
}

void SettingsDialog::disableWithCheckbox(const string& checkboxId, const string& widgetId) {
    bool enabled = isActive(builder.get(checkboxId));
    gtk_widget_set_sensitive(builder.get(widgetId), !enabled);
}

/**
 * similar to enableWithCheckbox, but also disables widget if the checkbox is disabled
 */
void SettingsDialog::enableWithEnabledCheckbox(const string& checkboxId, const string& widgetId) {
    GtkWidget* checkboxWidget = builder.get(checkboxId);
    bool const enabled = gtk_widget_get_sensitive(checkboxWidget) && isActive(checkboxWidget);
    gtk_widget_set_sensitive(builder.get(widgetId), enabled);
}

void SettingsDialog::updatePressureSensitivityOptions() {
    GtkWidget* sensitivityOptionsFrame = builder.get("framePressureSensitivityScale");
    bool havePressureInput = getCheckbox("cbSettingPresureSensitivity") || getCheckbox("cbEnablePressureInference");

    auto* group = ADW_PREFERENCES_GROUP(sensitivityOptionsFrame);
    if (pressureScaleDescription.empty()) {
        pressureScaleDescription = adw_preferences_group_get_description(group);
    }
    if (!havePressureInput) {
        adw_preferences_group_set_description(
                group, _("Enable pressure sensitivity or pressure inference to change this setting!"));
    } else {
        adw_preferences_group_set_description(group, pressureScaleDescription.c_str());
    }
    gtk_widget_set_tooltip_text(sensitivityOptionsFrame,
                                havePressureInput ?
                                        _("Filter input pressure. Multiply the pressure by the pressure multiplier."
                                          " If less than the minimum, use the minimum pressure.") :
                                        _("Enable pressure sensitivity or pressure inference to change this setting!"));
    gtk_widget_set_sensitive(sensitivityOptionsFrame, havePressureInput);
}

void SettingsDialog::customHandRecognitionToggled() {
    GtkWidget* cbTouchDisableMethod = builder.get("cbTouchDisableMethod");
    guint touchMethod = adw_combo_row_get_selected(ADW_COMBO_ROW(cbTouchDisableMethod));
    bool handRecognition = getCheckbox("cbDisableTouchOnPenNear");
    gtk_widget_set_sensitive(cbTouchDisableMethod, handRecognition);
    gtk_widget_set_sensitive(builder.get("spTouchDisableTimeout"), handRecognition);
    gtk_widget_set_sensitive(builder.get("boxCustomTouchDisableSettings"), handRecognition && touchMethod == 2);
}

void SettingsDialog::customStylusIconTypeChanged() {
    GtkWidget* cbStylusCursorType = builder.get("cbStylusCursorType");
    guint stylusCursorType = adw_combo_row_get_selected(ADW_COMBO_ROW(cbStylusCursorType));
    bool showCursorHighlightOptions =
            (stylusCursorType != STYLUS_CURSOR_NONE && stylusCursorType != STYLUS_CURSOR_ARROW);
    gtk_widget_set_sensitive(builder.get("highlightCursorGrid"), showCursorHighlightOptions);

    bool highlight = getCheckbox("cbHighlightPosition");
    for (const char* id: {"rowCursorHighlightColor", "cursorHighlightRadius", "cursorHighlightBorderWidth",
                          "rowCursorHighlightBorderColor"}) {
        gtk_widget_set_sensitive(builder.get(id), highlight);
    }
}

void SettingsDialog::showStabilizerAvMethodOptions(StrokeStabilizer::AveragingMethod method) {
    bool showArithmetic = method == StrokeStabilizer::AveragingMethod::ARITHMETIC;
    gtk_widget_set_visible(builder.get("sbStabilizerBuffersize"), showArithmetic);

    bool showSigma = method == StrokeStabilizer::AveragingMethod::VELOCITY_GAUSSIAN;
    gtk_widget_set_visible(builder.get("sbStabilizerSigma"), showSigma);

    bool preprocessorOn = static_cast<StrokeStabilizer::Preprocessor>(adw_combo_row_get_selected(ADW_COMBO_ROW(
                                  builder.get("cbStabilizerPreprocessors")))) != StrokeStabilizer::Preprocessor::NONE;
    bool sensitive = showSigma || showArithmetic || preprocessorOn;
    gtk_widget_set_sensitive(builder.get("cbStabilizerEnableFinalizeStroke"), sensitive);
}

void SettingsDialog::showStabilizerPreprocessorOptions(StrokeStabilizer::Preprocessor preprocessor) {
    bool showDeadzone = preprocessor == StrokeStabilizer::Preprocessor::DEADZONE;
    gtk_widget_set_visible(builder.get("sbStabilizerDeadzoneRadius"), showDeadzone);
    gtk_widget_set_visible(builder.get("cbStabilizerEnableCuspDetection"), showDeadzone);

    bool showInertia = preprocessor == StrokeStabilizer::Preprocessor::INERTIA;
    gtk_widget_set_visible(builder.get("sbStabilizerDrag"), showInertia);
    gtk_widget_set_visible(builder.get("sbStabilizerMass"), showInertia);

    bool averagingOn = static_cast<StrokeStabilizer::AveragingMethod>(adw_combo_row_get_selected(
                               ADW_COMBO_ROW(builder.get("cbStabilizerAveragingMethods")))) !=
                       StrokeStabilizer::AveragingMethod::NONE;
    bool sensitive = showDeadzone || showInertia || averagingOn;
    gtk_widget_set_sensitive(builder.get("cbStabilizerEnableFinalizeStroke"), sensitive);
}

void SettingsDialog::load() {
    loadCheckbox("cbSettingPresureSensitivity", settings->isPressureSensitivity());
    loadCheckbox("cbEnableZoomGestures", settings->isZoomGesturesEnabled());
    loadCheckbox("cbForceZoomToFitOnLoad", settings->getForceZoomToFitOnLoad());
    loadCheckbox("cbShowSidebarRight", settings->isSidebarOnRight());
    loadCheckbox("cbShowScrollbarLeft", settings->isScrollbarOnLeft());
    loadCheckbox("cbAutoloadMostRecent", settings->isAutoloadMostRecent());
    loadCheckbox("cbAutoloadXoj", settings->isAutoloadPdfXoj());
    loadCheckbox("cbAutosave", settings->isAutosaveEnabled());
    loadCheckbox("cbAddVerticalSpace", settings->getAddVerticalSpace());
    loadCheckbox("cbAddHorizontalSpace", settings->getAddHorizontalSpace());
    loadCheckbox("cbUnlimitedScrolling", settings->getUnlimitedScrolling());
    loadCheckbox("cbDrawDirModsEnabled", settings->getDrawDirModsEnabled());
    loadCheckbox("cbStrokeFilterEnabled", settings->getStrokeFilterEnabled());
    loadCheckbox("cbTrySelectOnStrokeFiltered", settings->getTrySelectOnStrokeFiltered());
    loadCheckbox("cbSnapRecognizedShapesEnabled", settings->getSnapRecognizedShapesEnabled());
    loadCheckbox("cbRestoreLineWidthEnabled", settings->getRestoreLineWidthEnabled());
    loadCheckbox("cbStockIcons", settings->areStockIconsUsed());
    loadCheckbox("cbShowPageShadow", settings->isShowPageShadow());
    loadCheckbox("cbHideHorizontalScrollbar", settings->getScrollbarHideType() & SCROLLBAR_HIDE_HORIZONTAL);
    loadCheckbox("cbHideVerticalScrollbar", settings->getScrollbarHideType() & SCROLLBAR_HIDE_VERTICAL);
    loadCheckbox("cbDisableScrollbarFadeout", settings->isScrollbarFadeoutDisabled());
    loadCheckbox("cbDisableAudio", settings->isAudioDisabled());
    loadCheckbox("cbEnablePressureInference", settings->isPressureGuessingEnabled());
    loadCheckbox("cbTouchDrawing", settings->getTouchDrawingEnabled());
    loadCheckbox("cbDisableGtkInertialScroll", !settings->getGtkTouchInertialScrollingEnabled());
    const bool ignoreStylusEventsEnabled = settings->getIgnoredStylusEvents() != 0;  // 0 means disabled, >0 enabled
    loadCheckbox("cbIgnoreFirstStylusEvents", ignoreStylusEventsEnabled);
    loadCheckbox("cbInputSystemDrawOutsideWindow", settings->getInputSystemDrawOutsideWindowEnabled());

    /**
     * Tab size related settings
     */
    loadCheckbox("cbUseSpacesAsTab", settings->getUseSpacesAsTab());
    setSpin(builder.get("sbNumberOfSpacesForTab"), settings->getNumberOfSpacesForTab());
    gtk_widget_set_sensitive(builder.get("sbNumberOfSpacesForTab"), settings->getUseSpacesAsTab());

    // Laser pointer
    setSpin(builder.get("sbLaserFadeOutTime"),
                              settings->getLaserPointerFadeOutTime());

    /**
     * Stabilizer related settings
     */
    loadCheckbox("cbStabilizerEnableCuspDetection", settings->getStabilizerCuspDetection());
    loadCheckbox("cbStabilizerEnableFinalizeStroke", settings->getStabilizerFinalizeStroke());

    GtkWidget* sbStabilizerBuffersize = builder.get("sbStabilizerBuffersize");
    setSpin(sbStabilizerBuffersize,
                              static_cast<double>(settings->getStabilizerBuffersize()));
    GtkWidget* sbStabilizerDeadzoneRadius = builder.get("sbStabilizerDeadzoneRadius");
    setSpin(sbStabilizerDeadzoneRadius, settings->getStabilizerDeadzoneRadius());
    GtkWidget* sbStabilizerDrag = builder.get("sbStabilizerDrag");
    setSpin(sbStabilizerDrag, settings->getStabilizerDrag());
    GtkWidget* sbStabilizerMass = builder.get("sbStabilizerMass");
    setSpin(sbStabilizerMass, settings->getStabilizerMass());
    GtkWidget* sbStabilizerSigma = builder.get("sbStabilizerSigma");
    setSpin(sbStabilizerSigma, settings->getStabilizerSigma());

    AdwComboRow* cbStabilizerAveragingMethods = ADW_COMBO_ROW(builder.get("cbStabilizerAveragingMethods"));
    adw_combo_row_set_selected(cbStabilizerAveragingMethods,
                               static_cast<guint>(settings->getStabilizerAveragingMethod()));
    showStabilizerAvMethodOptions(settings->getStabilizerAveragingMethod());
    AdwComboRow* cbStabilizerPreprocessors = ADW_COMBO_ROW(builder.get("cbStabilizerPreprocessors"));
    adw_combo_row_set_selected(cbStabilizerPreprocessors, static_cast<guint>(settings->getStabilizerPreprocessor()));
    showStabilizerPreprocessorOptions(settings->getStabilizerPreprocessor());
    /***********/

    AdwComboRow* cbSidebarNumberingStyle = ADW_COMBO_ROW(builder.get("cbSidebarPageNumberStyle"));
    adw_combo_row_set_selected(cbSidebarNumberingStyle, static_cast<guint>(settings->getSidebarNumberingStyle()));

    GtkWidget* txtDefaultSaveName = builder.get("txtDefaultSaveName");
    gtk_editable_set_text(GTK_EDITABLE(txtDefaultSaveName), char_cast(settings->getDefaultSaveName().c_str()));

    GtkWidget* txtDefaultPdfName = builder.get("txtDefaultPdfName");
    gtk_editable_set_text(GTK_EDITABLE(txtDefaultPdfName), char_cast(settings->getDefaultPdfExportName().c_str()));

    GtkWidget* spAutosaveTimeout = builder.get("spAutosaveTimeout");
    setSpin(spAutosaveTimeout, settings->getAutosaveTimeout());

    GtkWidget* spNumIgnoredStylusEvents = builder.get("spNumIgnoredStylusEvents");
    if (!ignoreStylusEventsEnabled) {  // The spinButton's value should be >= 1
        setSpin(spNumIgnoredStylusEvents, 1);
    } else {
        setSpin(spNumIgnoredStylusEvents, settings->getIgnoredStylusEvents());
    }

    GtkWidget* spPairsOffset = builder.get("spPairsOffset");
    setSpin(spPairsOffset, settings->getPairsOffset());

    // Order of the entries in the .ui file: on draw, on scroll, disabled
    switch (settings->getEmptyLastPageAppend()) {
        case EmptyLastPageAppendType::OnDrawOfLastPage:
            adw_combo_row_set_selected(ADW_COMBO_ROW(builder.get("cbLastPageAppend")), 0);
            break;
        case EmptyLastPageAppendType::OnScrollToEndOfLastPage:
            adw_combo_row_set_selected(ADW_COMBO_ROW(builder.get("cbLastPageAppend")), 1);
            break;
        case EmptyLastPageAppendType::Disabled:
        default:
            adw_combo_row_set_selected(ADW_COMBO_ROW(builder.get("cbLastPageAppend")), 2);
            break;
    }

    GtkWidget* spSnapRotationTolerance = builder.get("spSnapRotationTolerance");
    setSpin(spSnapRotationTolerance, settings->getSnapRotationTolerance());

    GtkWidget* spSnapGridTolerance = builder.get("spSnapGridTolerance");
    setSpin(spSnapGridTolerance, settings->getSnapGridTolerance());

    GtkWidget* spSnapGridSize = builder.get("spSnapGridSize");
    setSpin(spSnapGridSize, settings->getSnapGridSize() / DEFAULT_GRID_SIZE);

    GtkWidget* spStrokeRecognizerMinSize = builder.get("spStrokeRecognizerMinSize");
    setSpin(spStrokeRecognizerMinSize, settings->getStrokeRecognizerMinSize());

    setSpin(builder.get("edgePanSpeed"), settings->getEdgePanSpeed());
    setSpin(builder.get("edgePanMaxMult"), settings->getEdgePanMaxMult());

    GtkWidget* spZoomStep = builder.get("spZoomStep");
    setSpin(spZoomStep, settings->getZoomStep());

    GtkWidget* spZoomStepScroll = builder.get("spZoomStepScroll");
    setSpin(spZoomStepScroll, settings->getZoomStepScroll());

    GtkWidget* spAddHorizontalSpaceRight = builder.get("spAddHorizontalSpaceRight");
    setSpin(spAddHorizontalSpaceRight, settings->getAddHorizontalSpaceAmountRight());

    GtkWidget* spAddVerticalSpaceAbove = builder.get("spAddVerticalSpaceAbove");
    setSpin(spAddVerticalSpaceAbove, settings->getAddVerticalSpaceAmountAbove());

    GtkWidget* spAddHorizontalSpaceLeft = builder.get("spAddHorizontalSpaceLeft");
    setSpin(spAddHorizontalSpaceLeft, settings->getAddHorizontalSpaceAmountLeft());

    GtkWidget* spAddVerticalSpaceBelow = builder.get("spAddVerticalSpaceBelow");
    setSpin(spAddVerticalSpaceBelow, settings->getAddVerticalSpaceAmountBelow());

    GtkWidget* spDrawDirModsRadius = builder.get("spDrawDirModsRadius");
    setSpin(spDrawDirModsRadius, settings->getDrawDirModsRadius());

    GtkWidget* spReRenderThreshold = builder.get("spReRenderThreshold");
    setSpin(spReRenderThreshold, settings->getPDFPageRerenderThreshold());

    GtkWidget* spTouchZoomStartThreshold = builder.get("spTouchZoomStartThreshold");
    setSpin(spTouchZoomStartThreshold, settings->getTouchZoomStartThreshold());

    {
        int time = 0;
        double length = 0;
        int successive = 0;
        settings->getStrokeFilter(&time, &length, &successive);

        GtkWidget* spStrokeIgnoreTime = builder.get("spStrokeIgnoreTime");
        setSpin(spStrokeIgnoreTime, time);
        GtkWidget* spStrokeIgnoreLength = builder.get("spStrokeIgnoreLength");
        setSpin(spStrokeIgnoreLength, length);
        GtkWidget* spStrokeSuccessiveTime = builder.get("spStrokeSuccessiveTime");
        setSpin(spStrokeSuccessiveTime, successive);
    }


    auto* zoomCallibAutomaticCb = builder.get("zoomCallibAutomaticCb");
    auto* zoomCallibSlider = GTK_RANGE(builder.get("zoomCallibSlider"));

    g_signal_connect_object(
            zoomCallibAutomaticCb, "notify::active", G_CALLBACK(+[](GObject* btn, GParamSpec*, gpointer slider) {
                bool active = adw_switch_row_get_active(ADW_SWITCH_ROW(btn));
                gtk_widget_set_sensitive(GTK_WIDGET(slider), !active);
                if (active) {
                    auto dpi = xoj::util::gtk::getWidgetDPI(GTK_WIDGET(slider));
                    gtk_range_set_value(GTK_RANGE(slider), dpi.value_or(Util::DPI_NORMALIZATION_FACTOR));
                }
            }),
            zoomCallibSlider, GConnectFlags(0));

    if (auto dpi = settings->getDisplayDpi(); dpi == -1) {
        loadCheckbox("zoomCallibAutomaticCb", true);
        g_signal_connect(zoomCallibSlider, "realize", G_CALLBACK(+[](GtkWidget* slider, gpointer) {
                             auto dpi = xoj::util::gtk::getWidgetDPI(slider);
                             gtk_range_set_value(GTK_RANGE(slider), dpi.value_or(Util::DPI_NORMALIZATION_FACTOR));
                         }),
                         nullptr);
        this->setDpi(72);
    } else {
        loadCheckbox("zoomCallibAutomaticCb", false);
        this->setDpi(dpi);
    }
    gtk_range_set_value(zoomCallibSlider, this->dpi);


    loadSlider("scaleMinimumPressure", settings->getMinimumPressure());
    loadSlider("scalePressureMultiplier", settings->getPressureMultiplier());

    GdkRGBA color = Util::rgb_to_GdkRGBA(settings->getBorderColor());
    gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(builder.get("colorBorder")), &color);
    color = Util::rgb_to_GdkRGBA(settings->getBackgroundColor());
    gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(builder.get("colorBackground")), &color);
    color = Util::rgb_to_GdkRGBA(settings->getSelectionColor());
    gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(builder.get("colorSelection")), &color);
    color = Util::rgb_to_GdkRGBA(settings->getActiveSelectionColor());
    gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(builder.get("colorSelectionActive")), &color);

    {
        const auto& recolor = settings->getRecolorParameters();
        loadCheckbox("cbRecolorDrawingArea", recolor.recolorizeMainView);
        loadCheckbox("cbRecolorPreviewSidebar", recolor.recolorizeSidebarMiniatures);
        color = Util::argb_to_GdkRGBA(recolor.recolor.getLight());
        gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(builder.get("recolorLight")), &color);
        color = Util::argb_to_GdkRGBA(recolor.recolor.getDark());
        gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(builder.get("recolorDark")), &color);
    }

    loadCheckbox("cbHighlightPosition", settings->isHighlightPosition());
    color = Util::argb_to_GdkRGBA(settings->getCursorHighlightColor());
    gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(builder.get("cursorHighlightColor")), &color);
    color = Util::argb_to_GdkRGBA(settings->getCursorHighlightBorderColor());
    gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(builder.get("cursorHighlightBorderColor")), &color);
    setSpin(builder.get("cursorHighlightRadius"),
                              settings->getCursorHighlightRadius());
    setSpin(builder.get("cursorHighlightBorderWidth"),
                              settings->getCursorHighlightBorderWidth());

    switch (settings->getStylusCursorType()) {
        case STYLUS_CURSOR_NONE:
            adw_combo_row_set_selected(ADW_COMBO_ROW(builder.get("cbStylusCursorType")), 0);
            break;
        case STYLUS_CURSOR_BIG:
            adw_combo_row_set_selected(ADW_COMBO_ROW(builder.get("cbStylusCursorType")), 2);
            break;
        case STYLUS_CURSOR_ARROW:
            adw_combo_row_set_selected(ADW_COMBO_ROW(builder.get("cbStylusCursorType")), 3);
            break;
        case STYLUS_CURSOR_DOT:
        default:
            adw_combo_row_set_selected(ADW_COMBO_ROW(builder.get("cbStylusCursorType")), 1);
            break;
    }

    switch (settings->getEraserVisibility()) {
        case ERASER_VISIBILITY_NEVER:
            adw_combo_row_set_selected(ADW_COMBO_ROW(builder.get("cbEraserVisibility")), 0);
            break;
        case ERASER_VISIBILITY_HOVER:
            adw_combo_row_set_selected(ADW_COMBO_ROW(builder.get("cbEraserVisibility")), 2);
            break;
        case ERASER_VISIBILITY_TOUCH:
            adw_combo_row_set_selected(ADW_COMBO_ROW(builder.get("cbEraserVisibility")), 3);
            break;
        case ERASER_VISIBILITY_ALWAYS:
        default:
            adw_combo_row_set_selected(ADW_COMBO_ROW(builder.get("cbEraserVisibility")), 1);
            break;
    }

    switch (settings->getIconTheme()) {
        case ICON_THEME_LUCIDE:
            adw_combo_row_set_selected(ADW_COMBO_ROW(builder.get("cbIconTheme")), 1);
            break;
        case ICON_THEME_COLOR:
        default:
            adw_combo_row_set_selected(ADW_COMBO_ROW(builder.get("cbIconTheme")), 0);
            break;
    }

    switch (settings->getThemeVariant()) {
        case THEME_VARIANT_FORCE_LIGHT:
            adw_combo_row_set_selected(ADW_COMBO_ROW(builder.get("cbThemeVariant")), 1);
            break;
        case THEME_VARIANT_FORCE_DARK:
            adw_combo_row_set_selected(ADW_COMBO_ROW(builder.get("cbThemeVariant")), 2);
            break;
        case THEME_VARIANT_USE_SYSTEM:
        default:
            adw_combo_row_set_selected(ADW_COMBO_ROW(builder.get("cbThemeVariant")), 0);
            break;
    }

    auto viewMode = settings->getViewModes().at(PresetViewModeIds::VIEW_MODE_FULLSCREEN);
    bool showFullscreenToolbar = viewMode.showToolbar;
    bool showFullscreenSidebar = viewMode.showSidebar;
    viewMode = settings->getViewModes().at(PresetViewModeIds::VIEW_MODE_PRESENTATION);
    bool showPresentationToolbar = viewMode.showToolbar;
    bool showPresentationSidebar = viewMode.showSidebar;
    bool goPresentationFullscreen = viewMode.goFullscreen;

    loadCheckbox("cbShowFullscreenToolbar", showFullscreenToolbar);
    loadCheckbox("cbShowFullscreenSidebar", showFullscreenSidebar);
    loadCheckbox("cbShowPresentationToolbar", showPresentationToolbar);
    loadCheckbox("cbShowPresentationSidebar", showPresentationSidebar);
    loadCheckbox("cbPresentationGoFullscreen", goPresentationFullscreen);
    loadCheckbox("cbShowFilepathInTitlebar", settings->isFilepathInTitlebarShown());
    loadCheckbox("cbShowPageNumberInTitlebar", settings->isPageNumberInTitlebarShown());

    setSpin(builder.get("preloadPagesBefore"),
                              static_cast<double>(settings->getPreloadPagesBefore()));
    setSpin(builder.get("preloadPagesAfter"),
                              static_cast<double>(settings->getPreloadPagesAfter()));
    loadCheckbox("cbEagerPageCleanup", settings->isEagerPageCleanup());

    disableWithCheckbox("cbUnlimitedScrolling", "cbAddVerticalSpace");
    disableWithCheckbox("cbUnlimitedScrolling", "cbAddHorizontalSpace");

    enableWithCheckbox("cbAutosave", "spAutosaveTimeout");
    enableWithCheckbox("cbIgnoreFirstStylusEvents", "spNumIgnoredStylusEvents");
    enableWithEnabledCheckbox("cbAddVerticalSpace", "spAddVerticalSpaceAbove");
    enableWithEnabledCheckbox("cbAddHorizontalSpace", "spAddHorizontalSpaceRight");
    enableWithEnabledCheckbox("cbAddVerticalSpace", "spAddVerticalSpaceBelow");
    enableWithEnabledCheckbox("cbAddHorizontalSpace", "spAddHorizontalSpaceLeft");
    enableWithCheckbox("cbDrawDirModsEnabled", "spDrawDirModsRadius");
    enableWithCheckbox("cbStrokeFilterEnabled", "spStrokeIgnoreTime");
    enableWithCheckbox("cbStrokeFilterEnabled", "spStrokeIgnoreLength");
    enableWithCheckbox("cbStrokeFilterEnabled", "spStrokeSuccessiveTime");
    enableWithCheckbox("cbStrokeFilterEnabled", "cbTrySelectOnStrokeFiltered");
    enableWithCheckbox("cbEnableZoomGestures", "spTouchZoomStartThreshold");
    customHandRecognitionToggled();
    customStylusIconTypeChanged();
    updatePressureSensitivityOptions();


    SElement& touch = settings->getCustomElement("touch");
    bool disablePen = false;
    touch.getBool("disableTouch", disablePen);
    loadCheckbox("cbDisableTouchOnPenNear", disablePen);

    string disableMethod;
    touch.getString("method", disableMethod);
    int methodId = 0;
    if (disableMethod == "X11") {
        methodId = 1;
    } else if (disableMethod == "custom") {
        methodId = 2;
    }

    adw_combo_row_set_selected(ADW_COMBO_ROW(builder.get("cbTouchDisableMethod")), static_cast<guint>(methodId));

    string cmd;
    touch.getString("cmdEnable", cmd);
    gtk_editable_set_text(GTK_EDITABLE(builder.get("txtEnableTouchCommand")), cmd.c_str());

    cmd = "";
    touch.getString("cmdDisable", cmd);
    gtk_editable_set_text(GTK_EDITABLE(builder.get("txtDisableTouchCommand")), cmd.c_str());

    int timeoutMs = 1000;
    touch.getInt("timeout", timeoutMs);
    setSpin(builder.get("spTouchDisableTimeout"), timeoutMs / 1000.0);

#ifdef ENABLE_AUDIO
    setAudioRecordingFolder(settings->getAudioFolder());
    if (this->control->getAudioController()) {
        this->audioInputDevices = this->control->getAudioController()->getInputDevices();
        {
            auto* ddInput = ADW_COMBO_ROW(builder.get("cbAudioInputDevice"));
            xoj::util::GObjectSPtr<GtkStringList> inputModel(gtk_string_list_new(nullptr), xoj::util::adopt);
            gtk_string_list_append(inputModel.get(), "System default");
            guint selectedInput = 0;
            for (size_t i = 0; i < this->audioInputDevices.size(); i++) {
                gtk_string_list_append(inputModel.get(), this->audioInputDevices[i].getDeviceName().c_str());
                if (this->audioInputDevices[i].getSelected()) {
                    selectedInput = static_cast<guint>(i + 1);
                }
            }
            adw_combo_row_set_model(ddInput, G_LIST_MODEL(inputModel.get()));
            adw_combo_row_set_selected(ddInput, selectedInput);
        }

        this->audioOutputDevices = this->control->getAudioController()->getOutputDevices();
        {
            auto* ddOutput = ADW_COMBO_ROW(builder.get("cbAudioOutputDevice"));
            xoj::util::GObjectSPtr<GtkStringList> outputModel(gtk_string_list_new(nullptr), xoj::util::adopt);
            gtk_string_list_append(outputModel.get(), "System default");
            guint selectedOutput = 0;
            for (size_t i = 0; i < this->audioOutputDevices.size(); i++) {
                gtk_string_list_append(outputModel.get(), this->audioOutputDevices[i].getDeviceName().c_str());
                if (this->audioOutputDevices[i].getSelected()) {
                    selectedOutput = static_cast<guint>(i + 1);
                }
            }
            adw_combo_row_set_model(ddOutput, G_LIST_MODEL(outputModel.get()));
            adw_combo_row_set_selected(ddOutput, selectedOutput);
        }

        switch (static_cast<int>(settings->getAudioSampleRate())) {
            case 16000:
                adw_combo_row_set_selected(ADW_COMBO_ROW(builder.get("cbAudioSampleRate")), 0);
                break;
            case 96000:
                adw_combo_row_set_selected(ADW_COMBO_ROW(builder.get("cbAudioSampleRate")), 2);
                break;
            case 192000:
                adw_combo_row_set_selected(ADW_COMBO_ROW(builder.get("cbAudioSampleRate")), 3);
                break;
            case 44100:
            default:
                adw_combo_row_set_selected(ADW_COMBO_ROW(builder.get("cbAudioSampleRate")), 1);
                break;
        }

        setSpin(builder.get("spAudioGain"), settings->getAudioGain());
        setSpin(builder.get("spDefaultSeekTime"), settings->getDefaultSeekTime());
    }
#else
    adw_preferences_window_remove(ADW_PREFERENCES_WINDOW(window.get()),
                                  ADW_PREFERENCES_PAGE(builder.get("pageAudio")));
#endif

    this->latexPanel.load(settings->latexSettings);
    paletteTab.renderPaletteTab(this->control->getPalette().getFilePath());
}

void SettingsDialog::save() {
    settings->transactionStart();

    settings->setPressureSensitivity(getCheckbox("cbSettingPresureSensitivity"));
    settings->setMinimumPressure(getSlider("scaleMinimumPressure"));
    settings->setPressureMultiplier(getSlider("scalePressureMultiplier"));
    settings->setZoomGesturesEnabled(getCheckbox("cbEnableZoomGestures"));
    settings->setSidebarOnRight(getCheckbox("cbShowSidebarRight"));
    settings->setScrollbarOnLeft(getCheckbox("cbShowScrollbarLeft"));
    settings->setAutoloadMostRecent(getCheckbox("cbAutoloadMostRecent"));
    settings->setAutoloadPdfXoj(getCheckbox("cbAutoloadXoj"));
    settings->setAutosaveEnabled(getCheckbox("cbAutosave"));
    settings->setAddVerticalSpace(getCheckbox("cbAddVerticalSpace"));
    settings->setAddHorizontalSpace(getCheckbox("cbAddHorizontalSpace"));
    settings->setUnlimitedScrolling(getCheckbox("cbUnlimitedScrolling"));
    settings->setDrawDirModsEnabled(getCheckbox("cbDrawDirModsEnabled"));
    settings->setStrokeFilterEnabled(getCheckbox("cbStrokeFilterEnabled"));
    settings->setTrySelectOnStrokeFiltered(getCheckbox("cbTrySelectOnStrokeFiltered"));
    settings->setSnapRecognizedShapesEnabled(getCheckbox("cbSnapRecognizedShapesEnabled"));
    settings->setRestoreLineWidthEnabled(getCheckbox("cbRestoreLineWidthEnabled"));
    settings->setAreStockIconsUsed(getCheckbox("cbStockIcons"));
    settings->setShowPageShadow(getCheckbox("cbShowPageShadow"));
    settings->setPressureGuessingEnabled(getCheckbox("cbEnablePressureInference"));
    settings->setTouchDrawingEnabled(getCheckbox("cbTouchDrawing"));
    settings->setGtkTouchInertialScrollingEnabled(!getCheckbox("cbDisableGtkInertialScroll"));
    settings->setInputSystemDrawOutsideWindowEnabled(getCheckbox("cbInputSystemDrawOutsideWindow"));
    settings->setScrollbarFadeoutDisabled(getCheckbox("cbDisableScrollbarFadeout"));
    settings->setAudioDisabled(getCheckbox("cbDisableAudio"));

    /**
     * Tab size relate settings
     */
    settings->setUseSpacesAsTab(getCheckbox("cbUseSpacesAsTab"));
    settings->setNumberOfSpacesForTab(static_cast<unsigned int>(
            spinInt(builder.get("sbNumberOfSpacesForTab"))));

    settings->setLaserPointerFadeOutTime(static_cast<unsigned int>(
            spinInt(builder.get("sbLaserFadeOutTime"))));

    /**
     * Stabilizer related settings
     */
    settings->setStabilizerAveragingMethod(static_cast<StrokeStabilizer::AveragingMethod>(
            adw_combo_row_get_selected(ADW_COMBO_ROW(builder.get("cbStabilizerAveragingMethods")))));
    settings->setStabilizerPreprocessor(static_cast<StrokeStabilizer::Preprocessor>(
            adw_combo_row_get_selected(ADW_COMBO_ROW(builder.get("cbStabilizerPreprocessors")))));
    settings->setStabilizerBuffersize(static_cast<size_t>(
            spinInt(builder.get("sbStabilizerBuffersize"))));
    settings->setStabilizerDeadzoneRadius(
            spinValue(builder.get("sbStabilizerDeadzoneRadius")));
    settings->setStabilizerDrag(spinValue(builder.get("sbStabilizerDrag")));
    settings->setStabilizerMass(spinValue(builder.get("sbStabilizerMass")));
    settings->setStabilizerSigma(spinValue(builder.get("sbStabilizerSigma")));
    settings->setStabilizerCuspDetection(getCheckbox("cbStabilizerEnableCuspDetection"));
    settings->setStabilizerFinalizeStroke(getCheckbox("cbStabilizerEnableFinalizeStroke"));

    settings->setSidebarNumberingStyle(static_cast<SidebarNumberingStyle>(
            adw_combo_row_get_selected(ADW_COMBO_ROW(builder.get("cbSidebarPageNumberStyle")))));

    auto scrollbarHideType =
            static_cast<std::make_unsigned<std::underlying_type<ScrollbarHideType>::type>::type>(SCROLLBAR_HIDE_NONE);
    if (getCheckbox("cbHideHorizontalScrollbar")) {
        scrollbarHideType |= SCROLLBAR_HIDE_HORIZONTAL;
    }
    if (getCheckbox("cbHideVerticalScrollbar")) {
        scrollbarHideType |= SCROLLBAR_HIDE_VERTICAL;
    }
    settings->setScrollbarHideType(static_cast<ScrollbarHideType>(scrollbarHideType));

    auto getButtonColor = [&](const char* id) -> Color {
        const GdkRGBA* c = gtk_color_dialog_button_get_rgba(GTK_COLOR_DIALOG_BUTTON(builder.get(id)));
        return c ? Util::GdkRGBA_to_argb(*c) : Colors::black;
    };

    settings->setBorderColor(getButtonColor("colorBorder"));
    settings->setBackgroundColor(getButtonColor("colorBackground"));
    settings->setSelectionColor(getButtonColor("colorSelection"));
    settings->setActiveSelectionColor(getButtonColor("colorSelectionActive"));

    {
        settings->setRecolorParameters({getCheckbox("cbRecolorDrawingArea"), getCheckbox("cbRecolorPreviewSidebar"),
                                        Recolor(getButtonColor("recolorLight"), getButtonColor("recolorDark"))});
    }

    settings->setHighlightPosition(getCheckbox("cbHighlightPosition"));
    settings->setCursorHighlightColor(getButtonColor("cursorHighlightColor"));
    settings->setCursorHighlightBorderColor(getButtonColor("cursorHighlightBorderColor"));
    GtkWidget* spCursorHighlightRadius = builder.get("cursorHighlightRadius");
    settings->setCursorHighlightRadius(spinValue(spCursorHighlightRadius));
    GtkWidget* spCursorHighlightBorderWidth = builder.get("cursorHighlightBorderWidth");
    settings->setCursorHighlightBorderWidth(spinValue(spCursorHighlightBorderWidth));

    switch (adw_combo_row_get_selected(ADW_COMBO_ROW(builder.get("cbStylusCursorType")))) {
        case 0:
            settings->setStylusCursorType(STYLUS_CURSOR_NONE);
            break;
        case 2:
            settings->setStylusCursorType(STYLUS_CURSOR_BIG);
            break;
        case 3:
            settings->setStylusCursorType(STYLUS_CURSOR_ARROW);
            break;
        case 1:
        default:
            settings->setStylusCursorType(STYLUS_CURSOR_DOT);
            break;
    }

    switch (adw_combo_row_get_selected(ADW_COMBO_ROW(builder.get("cbEraserVisibility")))) {
        case 0:
            settings->setEraserVisibility(ERASER_VISIBILITY_NEVER);
            break;
        case 2:
            settings->setEraserVisibility(ERASER_VISIBILITY_HOVER);
            break;
        case 3:
            settings->setEraserVisibility(ERASER_VISIBILITY_TOUCH);
            break;
        case 1:
        default:
            settings->setEraserVisibility(ERASER_VISIBILITY_ALWAYS);
            break;
    }

    switch (adw_combo_row_get_selected(ADW_COMBO_ROW(builder.get("cbIconTheme")))) {
        case 1:
            settings->setIconTheme(ICON_THEME_LUCIDE);
            break;
        case 0:
        default:
            settings->setIconTheme(ICON_THEME_COLOR);
            break;
    }

    switch (adw_combo_row_get_selected(ADW_COMBO_ROW(builder.get("cbThemeVariant")))) {
        case 1:
            settings->setThemeVariant(THEME_VARIANT_FORCE_LIGHT);
            break;
        case 2:
            settings->setThemeVariant(THEME_VARIANT_FORCE_DARK);
            break;
        case 0:
        default:
            settings->setThemeVariant(THEME_VARIANT_USE_SYSTEM);
            break;
    }

    ViewMode viewModeFullscreen;
    viewModeFullscreen.goFullscreen = true;
    viewModeFullscreen.showToolbar = getCheckbox("cbShowFullscreenToolbar");
    viewModeFullscreen.showSidebar = getCheckbox("cbShowFullscreenSidebar");
    settings->setViewMode(PresetViewModeIds::VIEW_MODE_FULLSCREEN, viewModeFullscreen);

    ViewMode viewModePresentation;
    viewModePresentation.showToolbar = getCheckbox("cbShowPresentationToolbar");
    viewModePresentation.showSidebar = getCheckbox("cbShowPresentationSidebar");
    viewModePresentation.goFullscreen = getCheckbox("cbPresentationGoFullscreen");
    settings->setViewMode(PresetViewModeIds::VIEW_MODE_PRESENTATION, viewModePresentation);

    settings->setFilepathInTitlebarShown(getCheckbox("cbShowFilepathInTitlebar"));
    settings->setPageNumberInTitlebarShown(getCheckbox("cbShowPageNumberInTitlebar"));

    constexpr auto spinAsUint = [&](GtkWidget* row) {
        int v = spinInt(row);
        return v < 0 ? 0U : static_cast<unsigned int>(v);
    };
    unsigned int preloadPagesBefore = spinAsUint(builder.get("preloadPagesBefore"));
    unsigned int preloadPagesAfter = spinAsUint(builder.get("preloadPagesAfter"));
    settings->setPreloadPagesAfter(preloadPagesAfter);
    settings->setPreloadPagesBefore(preloadPagesBefore);
    settings->setEagerPageCleanup(getCheckbox("cbEagerPageCleanup"));

    settings->setDefaultSaveName(
            xoj::util::utf8(gtk_editable_get_text(GTK_EDITABLE(builder.get("txtDefaultSaveName")))).str());
    settings->setDefaultPdfExportName(
            xoj::util::utf8(gtk_editable_get_text(GTK_EDITABLE(builder.get("txtDefaultPdfName")))).str());

    GtkWidget* spAutosaveTimeout = builder.get("spAutosaveTimeout");
    int autosaveTimeout = static_cast<int>(spinValue(spAutosaveTimeout));
    settings->setAutosaveTimeout(autosaveTimeout);

    if (getCheckbox("cbIgnoreFirstStylusEvents")) {
        GtkWidget* spNumIgnoredStylusEvents = builder.get("spNumIgnoredStylusEvents");
        int numIgnoredStylusEvents =
                static_cast<int>(spinValue(spNumIgnoredStylusEvents));
        settings->setIgnoredStylusEvents(numIgnoredStylusEvents);
    } else {
        settings->setIgnoredStylusEvents(0);  // This means nothing will be ignored
    }

    GtkWidget* spPairsOffset = builder.get("spPairsOffset");
    int numPairsOffset = static_cast<int>(spinValue(spPairsOffset));
    settings->setPairsOffset(numPairsOffset);

    switch (adw_combo_row_get_selected(ADW_COMBO_ROW(builder.get("cbLastPageAppend")))) {
        case 0:
            settings->setEmptyLastPageAppend(EmptyLastPageAppendType::OnDrawOfLastPage);
            break;
        case 1:
            settings->setEmptyLastPageAppend(EmptyLastPageAppendType::OnScrollToEndOfLastPage);
            break;
        case 2:
        default:
            settings->setEmptyLastPageAppend(EmptyLastPageAppendType::Disabled);
            break;
    }

    settings->setEdgePanSpeed(spinValue(builder.get("edgePanSpeed")));
    settings->setEdgePanMaxMult(spinValue(builder.get("edgePanMaxMult")));

    GtkWidget* spZoomStep = builder.get("spZoomStep");
    double zoomStep = spinValue(spZoomStep);
    settings->setZoomStep(zoomStep);

    GtkWidget* spZoomStepScroll = builder.get("spZoomStepScroll");
    double zoomStepScroll = spinValue(spZoomStepScroll);
    settings->setZoomStepScroll(zoomStepScroll);

    settings->setForceZoomToFitOnLoad(getCheckbox("cbForceZoomToFitOnLoad"));

    GtkWidget* spAddHorizontalSpaceRight = builder.get("spAddHorizontalSpaceRight");
    const int addHorizontalSpaceAmountRight =
            static_cast<int>(spinValue(spAddHorizontalSpaceRight));
    settings->setAddHorizontalSpaceAmountRight(addHorizontalSpaceAmountRight);

    GtkWidget* spAddVerticalSpaceAbove = builder.get("spAddVerticalSpaceAbove");
    const int addVerticalSpaceAmountAbove =
            static_cast<int>(spinValue(spAddVerticalSpaceAbove));
    settings->setAddVerticalSpaceAmountAbove(addVerticalSpaceAmountAbove);

    GtkWidget* spAddHorizontalSpaceLeft = builder.get("spAddHorizontalSpaceLeft");
    const int addHorizontalSpaceAmountLeft =
            static_cast<int>(spinValue(spAddHorizontalSpaceLeft));
    settings->setAddHorizontalSpaceAmountLeft(addHorizontalSpaceAmountLeft);

    GtkWidget* spAddVerticalSpaceBelow = builder.get("spAddVerticalSpaceBelow");
    const int addVerticalSpaceAmountBelow =
            static_cast<int>(spinValue(spAddVerticalSpaceBelow));
    settings->setAddVerticalSpaceAmountBelow(addVerticalSpaceAmountBelow);


    GtkWidget* spDrawDirModsRadius = builder.get("spDrawDirModsRadius");
    int drawDirModsRadius = static_cast<int>(spinValue(spDrawDirModsRadius));
    settings->setDrawDirModsRadius(drawDirModsRadius);

    GtkWidget* spStrokeIgnoreTime = builder.get("spStrokeIgnoreTime");
    int strokeIgnoreTime = static_cast<int>(spinValue(spStrokeIgnoreTime));
    GtkWidget* spStrokeIgnoreLength = builder.get("spStrokeIgnoreLength");
    double strokeIgnoreLength = spinValue(spStrokeIgnoreLength);
    GtkWidget* spStrokeSuccessiveTime = builder.get("spStrokeSuccessiveTime");
    int strokeSuccessiveTime = static_cast<int>(spinValue(spStrokeSuccessiveTime));
    settings->setStrokeFilter(strokeIgnoreTime, strokeIgnoreLength, strokeSuccessiveTime);

    GtkWidget* spTouchZoomStartThreshold = builder.get("spTouchZoomStartThreshold");
    double zoomStartThreshold = spinValue(spTouchZoomStartThreshold);
    settings->setTouchZoomStartThreshold(zoomStartThreshold);

    GtkWidget* spReRenderThreshold = builder.get("spReRenderThreshold");
    double rerenderThreshold = spinValue(spReRenderThreshold);
    settings->setPDFPageRerenderThreshold(rerenderThreshold);

    settings->setDisplayDpi(getCheckbox("zoomCallibAutomaticCb") ? -1 : dpi);

    for (auto&& bcg: this->buttonConfigs) {
        bcg->saveSettings();
    }

    languageConfig.saveSettings();

    SElement& touch = settings->getCustomElement("touch");
    touch.setBool("disableTouch", getCheckbox("cbDisableTouchOnPenNear"));
    guint touchMethod = adw_combo_row_get_selected(ADW_COMBO_ROW(builder.get("cbTouchDisableMethod")));

    switch (touchMethod) {
        case 1:
            touch.setString("method", "X11");
            break;
        case 2:
            touch.setString("method", "custom");
            break;
        case 0:
        default:
            touch.setString("method", "auto");
    }
    touch.setString("cmdEnable", gtk_editable_get_text(GTK_EDITABLE(builder.get("txtEnableTouchCommand"))));
    touch.setString("cmdDisable", gtk_editable_get_text(GTK_EDITABLE(builder.get("txtDisableTouchCommand"))));

    touch.setInt(
            "timeout",
            static_cast<int>(spinValue(builder.get("spTouchDisableTimeout")) * 1000));

    settings->setSnapRotationTolerance(
            static_cast<double>(spinValue(builder.get("spSnapRotationTolerance"))));
    settings->setSnapGridTolerance(
            static_cast<double>(spinValue(builder.get("spSnapGridTolerance"))));
    settings->setSnapGridSize(static_cast<double>(
            spinValue(builder.get("spSnapGridSize")) * DEFAULT_GRID_SIZE));

    settings->setStrokeRecognizerMinSize(
            static_cast<double>(spinValue(builder.get("spStrokeRecognizerMinSize"))));

#ifdef ENABLE_AUDIO
    settings->setAudioFolder(audioRecordingsFolder);

    guint selectedInputDeviceIndex = adw_combo_row_get_selected(ADW_COMBO_ROW(builder.get("cbAudioInputDevice")));
    if (selectedInputDeviceIndex == 0 || selectedInputDeviceIndex == GTK_INVALID_LIST_POSITION) {
        settings->setAudioInputDevice(Settings::AUDIO_INPUT_SYSTEM_DEFAULT);
    } else if (selectedInputDeviceIndex - 1 < this->audioInputDevices.size()) {
        settings->setAudioInputDevice(this->audioInputDevices[selectedInputDeviceIndex - 1].getIndex());
    }

    guint selectedOutputDeviceIndex = adw_combo_row_get_selected(ADW_COMBO_ROW(builder.get("cbAudioOutputDevice")));
    if (selectedOutputDeviceIndex == 0 || selectedOutputDeviceIndex == GTK_INVALID_LIST_POSITION) {
        settings->setAudioOutputDevice(Settings::AUDIO_OUTPUT_SYSTEM_DEFAULT);
    } else if (selectedOutputDeviceIndex - 1 < this->audioOutputDevices.size()) {
        settings->setAudioOutputDevice(this->audioOutputDevices[selectedOutputDeviceIndex - 1].getIndex());
    }

    switch (adw_combo_row_get_selected(ADW_COMBO_ROW(builder.get("cbAudioSampleRate")))) {
        case 0:
            settings->setAudioSampleRate(16000.0);
            break;
        case 2:
            settings->setAudioSampleRate(96000.0);
            break;
        case 3:
            settings->setAudioSampleRate(192000.0);
            break;
        case 1:
        default:
            settings->setAudioSampleRate(44100.0);
            break;
    }

    settings->setAudioGain(static_cast<double>(spinValue(builder.get("spAudioGain"))));
    settings->setDefaultSeekTime(
            static_cast<unsigned int>(spinValue(builder.get("spDefaultSeekTime"))));
#endif

    const std::optional<std::filesystem::path> selectedPalette = paletteTab.getSelectedPalette();
    if (selectedPalette.has_value()) {
        settings->setColorPaletteSetting(selectedPalette.value());
    }

    this->deviceTestingArea->saveSettings();

    this->latexPanel.save(settings->latexSettings);

    settings->transactionEnd();

    this->control->getWindow()->setGtkTouchscreenScrollingForDeviceMapping();

    this->control->getToolHandler()->loadButtonSettings();
    this->control->getWindow()->getXournal()->onSettingsChanged();
}

#ifdef ENABLE_AUDIO
void SettingsDialog::setAudioRecordingFolder(fs::path folder) {
    auto* row = ADW_ACTION_ROW(builder.get("fcAudioPath"));
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), false);
    if (folder.empty()) {
        adw_action_row_set_subtitle(row, _("Folder not set - Select a folder to enable recording"));
        audioRecordingsFolder.clear();
    } else {
        if (!fs::is_directory(folder)) {
            g_warning("SettingsDialog::setAudioRecordingFolder(): provided path is not a directory: %s",
                      char_cast(folder.u8string().c_str()));
            return;
        }
        adw_action_row_set_subtitle(row, char_cast(folder.u8string().c_str()));
        audioRecordingsFolder = std::move(folder);
    }
}
#endif
