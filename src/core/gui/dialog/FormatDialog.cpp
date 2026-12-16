#include "FormatDialog.h"

#include <algorithm>  // for min, max
#include <cmath>      // for round
#include <cstdio>     // for snprintf
#include <string>     // for operator==, string, basic_string

#include <glib-object.h>  // for G_CALLBACK, g_signal_connect
#include <glib.h>         // for g_list_free, GList

#include "control/settings/Settings.h"  // for Settings
#include "gui/PaperFormatUtils.h"       // for PaperFormatUtils
#include "model/FormatDefinitions.h"    // for FormatUnits, XOJ_UNITS, XOJ_U...
#include "util/Assert.h"                // for xoj_assert
#include "util/GListView.h"             // for GListView, GListView<>::GList...
#include "util/StringUtils.h"           // for StringUtils
#include "util/i18n.h"                  // for _
#include "util/raii/GObjectSPtr.h"      // for GObjectSPtr

class GladeSearchpath;

constexpr auto UI_FILE = "pageFormat.ui";
constexpr auto UI_DIALOG_NAME = "pageFormatDialog";

using namespace xoj::popup;
using xoj::util::GtkPaperSizeUPtr;

FormatDialog::FormatDialog(GladeSearchpath* gladeSearchPath, Settings* settings, double width, double height,
                           std::function<void(double, double)> callback):
        settings(settings),
        selectedScale(settings->getSizeUnitIndex()),
        scale(XOJ_UNITS[selectedScale].scale),
        origWidth(width),
        origHeight(height),
        callbackFun(callback) {

    Builder builder(gladeSearchPath, UI_FILE);
    window.reset(GTK_WINDOW(builder.get(UI_DIALOG_NAME)));

    paperTemplatesDropDown = ADW_COMBO_ROW(builder.get("cbTemplate"));
    landscapeButton = GTK_TOGGLE_BUTTON(builder.get("btLandscape"));
    portraitButton = GTK_TOGGLE_BUTTON(builder.get("btPortrait"));
    widthSpin = ADW_SPIN_ROW(builder.get("spinWidth"));
    heightSpin = ADW_SPIN_ROW(builder.get("spinHeight"));
    previewArea = builder.get("pagePreview");
    summaryLabel = GTK_LABEL(builder.get("lbPageSummary"));

    AdwComboRow* cbUnit = ADW_COMBO_ROW(builder.get("cbUnit"));
    {
        xoj::util::GObjectSPtr<GtkStringList> unitModel(gtk_string_list_new(nullptr), xoj::util::adopt);
        for (int i = 0; i < XOJ_UNIT_COUNT; i++) {
            gtk_string_list_append(unitModel.get(), XOJ_UNITS[i].name);
        }
        adw_combo_row_set_model(cbUnit, G_LIST_MODEL(unitModel.get()));
    }
    adw_combo_row_set_selected(cbUnit, static_cast<guint>(this->selectedScale));

    PaperFormatUtils::loadDefaultPaperSizes(paperSizes);
    paperSizes.emplace_back(_("Custom"));
    adw_combo_row_set_model(paperTemplatesDropDown, PaperFormatUtils::createPaperFormatModel(paperSizes).get());
    paperSizes.pop_back();  // Remove the custom option to prevent it from being matched in the
                            // spinValueChangedCb function, as its presence would lead to errors

    gtk_drawing_area_set_draw_func(
            GTK_DRAWING_AREA(previewArea),
            +[](GtkDrawingArea* area, cairo_t* cr, int w, int h, gpointer data) {
                auto* self = static_cast<FormatDialog*>(data);
                double width = adw_spin_row_get_value(self->widthSpin);
                double height = adw_spin_row_get_value(self->heightSpin);
                if (width <= 0 || height <= 0) {
                    return;
                }
                // Fit the page into the area, leaving room for the border
                const double margin = 4;
                double s = std::min((w - 2 * margin) / width, (h - 2 * margin) / height);
                double pw = std::max(1.0, std::round(width * s));
                double ph = std::max(1.0, std::round(height * s));
                double x = std::round((w - pw) / 2);
                double y = std::round((h - ph) / 2);

                GdkRGBA fg;
                gtk_widget_get_color(GTK_WIDGET(area), &fg);
                // Soft shadow, white paper, thin outline
                cairo_set_source_rgba(cr, 0, 0, 0, 0.18);
                cairo_rectangle(cr, x + 1, y + 2, pw, ph);
                cairo_fill(cr);
                cairo_set_source_rgb(cr, 1, 1, 1);
                cairo_rectangle(cr, x, y, pw, ph);
                cairo_fill(cr);
                cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.35);
                cairo_set_line_width(cr, 1);
                cairo_rectangle(cr, x + 0.5, y + 0.5, pw - 1, ph - 1);
                cairo_stroke(cr);
            },
            this, nullptr);

    reset(this);

    g_signal_connect(landscapeButton, "toggled", G_CALLBACK(landscapeSelectedCb), this);
    g_signal_connect(portraitButton, "toggled", G_CALLBACK(portraitSelectedCb), this);
    g_signal_connect(paperTemplatesDropDown, "notify::selected", G_CALLBACK(cbFormatChangedCb), this);
    g_signal_connect(cbUnit, "notify::selected", G_CALLBACK(cbUnitChanged), this);

    g_signal_connect(widthSpin, "notify::value", G_CALLBACK(spinValueChangedCb), this);
    g_signal_connect(heightSpin, "notify::value", G_CALLBACK(spinValueChangedCb), this);

    g_signal_connect_swapped(builder.get("btReset"), "clicked", G_CALLBACK(reset), this);

    GtkWidget* okButton = builder.get("btOk");
    g_signal_connect_swapped(okButton, "clicked", G_CALLBACK(+[](FormatDialog* self) {
                                 adw_spin_row_update(self->widthSpin);
                                 adw_spin_row_update(self->heightSpin);
                                 self->settings->setSizeUnitIndex(self->selectedScale);
                                 self->callbackFun(adw_spin_row_get_value(self->widthSpin) * self->scale,
                                                   adw_spin_row_get_value(self->heightSpin) * self->scale);
                                 gtk_window_close(self->window.get());
                             }),
                             this);

    // Enter in a number field applies, like everywhere else in the dialog
    for (auto* row: {widthSpin, heightSpin}) {
        auto* keys = gtk_event_controller_key_new();
        gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
        g_signal_connect(keys, "key-pressed",
                         G_CALLBACK(+[](GtkEventControllerKey*, guint key, guint, GdkModifierType state,
                                        gpointer ok) -> gboolean {
                             if ((state & gtk_accelerator_get_default_mod_mask()) == 0 &&
                                 (key == GDK_KEY_Return || key == GDK_KEY_KP_Enter || key == GDK_KEY_ISO_Enter)) {
                                 gtk_widget_activate(GTK_WIDGET(ok));
                                 return true;
                             }
                             return false;
                         }),
                         okButton);
        gtk_widget_add_controller(GTK_WIDGET(row), keys);
    }

    gtk_window_set_focus(window.get(), GTK_WIDGET(paperTemplatesDropDown));
}

void FormatDialog::setOrientation(Orientation orientation) {
    if (this->orientation == orientation) {
        return;
    }
    this->orientation = orientation;

    gtk_toggle_button_set_active(portraitButton, orientation == ORIENTATION_PORTRAIT);
    gtk_toggle_button_set_active(landscapeButton, orientation == ORIENTATION_LANDSCAPE);
}

void FormatDialog::spinValueChangedCb(GObject*, GParamSpec*, FormatDialog* dlg) {
    if (dlg->ignoreSpinChange) {
        return;
    }
    dlg->syncWithSize();
}

void FormatDialog::syncWithSize() {
    double width = adw_spin_row_get_value(widthSpin) * scale;
    double height = adw_spin_row_get_value(heightSpin) * scale;

    if (width < height) {
        setOrientation(ORIENTATION_PORTRAIT);
    } else if (width > height) {
        setOrientation(ORIENTATION_LANDSCAPE);
    } else {
        setOrientation(ORIENTATION_NOT_DEFINED);
    }

    guint i = 0;
    for (auto& size: paperSizes) {
        xoj_assert(std::holds_alternative<GtkPaperSizeUPtr>(size));
        double w = gtk_paper_size_get_width(std::get<GtkPaperSizeUPtr>(size).get(), GTK_UNIT_POINTS);
        double h = gtk_paper_size_get_height(std::get<GtkPaperSizeUPtr>(size).get(), GTK_UNIT_POINTS);

        if ((std::abs(w - width) < 0.5 && std::abs(h - height) < 0.5) ||
            (std::abs(h - width) < 0.5 && std::abs(w - height) < 0.5)) {
            break;
        }
        i++;
    }

    adw_combo_row_set_selected(paperTemplatesDropDown, i);
    updatePreview();
}

void FormatDialog::updatePreview() {
    std::string summary = PaperFormatUtils::formatDimension(adw_spin_row_get_value(widthSpin)) + " \u00d7 " +
                          PaperFormatUtils::formatDimension(adw_spin_row_get_value(heightSpin)) + " " +
                          XOJ_UNITS[selectedScale].name;
    guint selected = adw_combo_row_get_selected(paperTemplatesDropDown);
    if (selected < paperSizes.size()) {
        // A known paper size: lead with its name ("A4 \u00b7 210 \u00d7 297 mm")
        if (auto* item = GTK_STRING_OBJECT(adw_combo_row_get_selected_item(paperTemplatesDropDown))) {
            summary = std::string(gtk_string_object_get_string(item)) + " \u00b7 " + summary;
        }
    }
    gtk_label_set_text(summaryLabel, summary.c_str());
    gtk_widget_queue_draw(previewArea);
}

void FormatDialog::cbUnitChanged(GObject* widget, GParamSpec*, FormatDialog* dlg) {
    guint selected = adw_combo_row_get_selected(ADW_COMBO_ROW(widget));
    if (selected == GTK_INVALID_LIST_POSITION || selected >= static_cast<guint>(XOJ_UNIT_COUNT)) {
        return;
    }
    int selectd = static_cast<int>(selected);
    if (dlg->selectedScale == selectd) {
        return;
    }

    double width = adw_spin_row_get_value(dlg->widthSpin) * dlg->scale;
    double height = adw_spin_row_get_value(dlg->heightSpin) * dlg->scale;

    dlg->selectedScale = selectd;
    dlg->scale = XOJ_UNITS[dlg->selectedScale].scale;

    dlg->setSpinValues(width / dlg->scale, height / dlg->scale);
}

void FormatDialog::cbFormatChangedCb(GObject* widget, GParamSpec*, FormatDialog* dlg) {
    guint selected = adw_combo_row_get_selected(ADW_COMBO_ROW(widget));
    if (selected == GTK_INVALID_LIST_POSITION || selected >= dlg->paperSizes.size()) {
        return;
    }

    xoj_assert(std::holds_alternative<GtkPaperSizeUPtr>(dlg->paperSizes[selected]));
    GtkPaperSize* s = std::get<GtkPaperSizeUPtr>(dlg->paperSizes[selected]).get();
    if (s == nullptr) {
        return;
    }

    double width = gtk_paper_size_get_width(s, GTK_UNIT_POINTS) / dlg->scale;
    double height = gtk_paper_size_get_height(s, GTK_UNIT_POINTS) / dlg->scale;

    if (dlg->orientation == ORIENTATION_LANDSCAPE) {
        if (width < height) {
            std::swap(width, height);
        }
    } else {
        if (width > height) {
            std::swap(width, height);
        }

        dlg->setOrientation(ORIENTATION_PORTRAIT);
    }

    dlg->setSpinValues(width, height);
}

void FormatDialog::portraitSelectedCb(GtkToggleButton* bt, FormatDialog* dlg) {
    bool activated = gtk_toggle_button_get_active(bt);

    if (activated) {
        gtk_toggle_button_set_active(dlg->landscapeButton, false);
        dlg->orientation = ORIENTATION_PORTRAIT;

        double width = adw_spin_row_get_value(dlg->widthSpin);
        double height = adw_spin_row_get_value(dlg->heightSpin);

        if (width > height) {
            // Exchange width and height
            dlg->setSpinValues(height, width);
        }
    }
}

void FormatDialog::landscapeSelectedCb(GtkToggleButton* bt, FormatDialog* dlg) {
    bool activated = gtk_toggle_button_get_active(bt);

    if (activated) {
        gtk_toggle_button_set_active(dlg->portraitButton, false);
        dlg->orientation = ORIENTATION_LANDSCAPE;

        double width = adw_spin_row_get_value(dlg->widthSpin);
        double height = adw_spin_row_get_value(dlg->heightSpin);

        if (width < height) {
            // Exchange width and height
            dlg->setSpinValues(height, width);
        }
    }
}

void FormatDialog::reset(FormatDialog* self) {
    self->setSpinValues(self->origWidth / self->scale, self->origHeight / self->scale);
    self->syncWithSize();
}

void FormatDialog::setSpinValues(double width, double height) {
    ignoreSpinChange = true;
    adw_spin_row_set_value(widthSpin, width);
    adw_spin_row_set_value(heightSpin, height);
    ignoreSpinChange = false;
    updatePreview();
}
