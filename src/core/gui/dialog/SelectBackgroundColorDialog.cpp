#include "SelectBackgroundColorDialog.h"

#include <algorithm>  // for any_of
#include <cctype>     // for isxdigit
#include <cmath>      // for M_PI
#include <cstdint>    // for uint32_t
#include <cstdio>     // for snprintf
#include <string>     // for string
#include <utility>    // for move

#include <glib.h>  // for g_free, g_strdup_printf

#include "control/Control.h"            // for Control
#include "control/settings/Settings.h"  // for SElement, Settings
#include "gui/Builder.h"
#include "model/Document.h"
#include "model/PageRef.h"
#include "model/XojPage.h"
#include "util/Color.h"
#include "util/i18n.h"             // for _
#include "util/raii/GLibGuards.h"  // for GErrorGuard
#include "util/safe_casts.h"       // for as_unsigned

constexpr auto UI_FILE = "selectBackgroundColor.ui";
constexpr auto UI_DIALOG_NAME = "colorDialog";

constexpr int SWATCH_SIZE = 36;

namespace {
struct Preset {
    const char* name;
    uint32_t rgb;
};

// Paper colors: light tints that stay readable under ink, then a few dark pages. Names are translated when shown.
const Preset PRESETS[] = {
        {N_("White"), 0xFFFFFF},    {N_("Cream"), 0xFAF3DC},     {N_("Yellow"), 0xFFF8B8}, {N_("Peach"), 0xFFE1C0},
        {N_("Rose"), 0xFFD0D6},     {N_("Lilac"), 0xEAD9F5},     {N_("Sky"), 0xD6E6FF},    {N_("Mint"), 0xD2F1E4},
        {N_("Lime"), 0xE0F2C8},     {N_("Light gray"), 0xECECEC}, {N_("Silver"), 0xC0BFBC}, {N_("Slate"), 0x5E5C64},
        {N_("Charcoal"), 0x333333}, {N_("Black"), 0x000000},     {N_("Night blue"), 0x1C2333}, {N_("Dark green"), 0x1E2A22},
};

GdkRGBA fromRgb(uint32_t rgb) {
    return GdkRGBA{static_cast<float>((rgb >> 16) & 0xFF) / 255.f, static_cast<float>((rgb >> 8) & 0xFF) / 255.f,
                   static_cast<float>(rgb & 0xFF) / 255.f, 1.f};
}

std::string toHex(const GdkRGBA& c) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", static_cast<unsigned>(c.red * 255.f + .5f),
                  static_cast<unsigned>(c.green * 255.f + .5f), static_cast<unsigned>(c.blue * 255.f + .5f));
    return buf;
}

bool sameColor(const GdkRGBA& a, const GdkRGBA& b) { return toHex(a) == toHex(b); }

/// Black or white, whichever reads better on top of the given color
GdkRGBA contrastingColor(const GdkRGBA& c, double alpha = 1.0) {
    double luminance = 0.2126 * c.red + 0.7152 * c.green + 0.0722 * c.blue;
    float v = luminance > 0.55 ? 0.f : 1.f;
    return GdkRGBA{v, v, v, static_cast<float>(alpha)};
}

void roundedRect(cairo_t* cr, double x, double y, double w, double h, double r) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
}
}  // namespace

SelectBackgroundColorDialog::SelectBackgroundColorDialog(Control* control, std::function<void(Color)> callback):
        control(control),
        callback(std::move(callback)),
        systemDialog(gtk_color_dialog_new(), xoj::util::adopt),
        cancellable(g_cancellable_new(), xoj::util::adopt) {
    Builder builder(control->getGladeSearchPath(), UI_FILE);
    window.reset(GTK_WINDOW(builder.get(UI_DIALOG_NAME)));

    preview = builder.get("preview");
    presetBox = GTK_FLOW_BOX(builder.get("presetBox"));
    recentBox = GTK_FLOW_BOX(builder.get("recentBox"));
    recentGroup = builder.get("recentGroup");
    hexRow = builder.get("hexRow");

    gtk_color_dialog_set_title(systemDialog.get(), _("Select background color"));
    gtk_color_dialog_set_modal(systemDialog.get(), true);
    gtk_color_dialog_set_with_alpha(systemDialog.get(), false);

    // Start from the color the page has now
    current = fromRgb(0xFFFFFF);
    {
        Document* doc = control->getDocument();
        doc->lock_shared();
        PageRef page = doc->getPage(control->getCurrentPageNo());
        doc->unlock_shared();
        if (page) {
            current = Util::rgb_to_GdkRGBA(page->getBackgroundColor());
        }
    }

    loadLastUsedValuesFromSettings();

    for (const Preset& p: PRESETS) { addSwatch(presetBox, fromRgb(p.rgb), _(p.name)); }

    // Recent colors that are not paper colors anyway
    bool anyRecent = false;
    for (const GdkRGBA& c: lastBackgroundColors) {
        bool isPreset = std::any_of(std::begin(PRESETS), std::end(PRESETS),
                                    [&](const Preset& p) { return sameColor(c, fromRgb(p.rgb)); });
        if (!isPreset) {
            addSwatch(recentBox, c, toHex(c).c_str());
            anyRecent = true;
        }
    }
    gtk_widget_set_visible(recentGroup, anyRecent);

    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(preview),
                                   +[](GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer d) {
                                       static_cast<SelectBackgroundColorDialog*>(d)->drawPreview(cr, w, h);
                                   },
                                   this, nullptr);

    for (GtkFlowBox* box: {presetBox, recentBox}) {
        g_signal_connect(box, "selected-children-changed", G_CALLBACK(+[](GtkFlowBox* box, gpointer d) {
                             auto* self = static_cast<SelectBackgroundColorDialog*>(d);
                             if (self->syncing) {
                                 return;
                             }
                             GtkFlowBoxChild* sel = nullptr;
                             gtk_flow_box_selected_foreach(
                                     box,
                                     +[](GtkFlowBox*, GtkFlowBoxChild* c, gpointer out) {
                                         *static_cast<GtkFlowBoxChild**>(out) = c;
                                     },
                                     &sel);
                             if (!sel) {
                                 return;
                             }
                             for (const Swatch& s: self->swatches) {
                                 if (s.child == GTK_WIDGET(sel)) {
                                     self->setCurrent(s.color);
                                     break;
                                 }
                             }
                         }),
                         this);
        // One tab stop per group of swatches (arrow keys move inside): Tab / Shift+Tab go on to the next group
        auto* keys = gtk_event_controller_key_new();
        gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
        g_signal_connect(keys, "key-pressed",
                         G_CALLBACK(+[](GtkEventControllerKey* c, guint keyval, guint, GdkModifierType state,
                                        gpointer d) -> gboolean {
                             auto* self = static_cast<SelectBackgroundColorDialog*>(d);
                             if (state & (GDK_CONTROL_MASK | GDK_ALT_MASK)) {
                                 return false;
                             }
                             bool forward = keyval == GDK_KEY_Tab;
                             if (!forward && keyval != GDK_KEY_ISO_Left_Tab) {
                                 return false;
                             }
                             GtkWidget* here = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(c));
                             bool recents = gtk_widget_get_visible(self->recentGroup);
                             GtkWidget* target = nullptr;
                             if (here == GTK_WIDGET(self->presetBox)) {
                                 target = forward ? (recents ? GTK_WIDGET(self->recentBox) : self->hexRow) : nullptr;
                             } else {
                                 target = forward ? self->hexRow : GTK_WIDGET(self->presetBox);
                             }
                             if (target && GTK_IS_FLOW_BOX(target)) {
                                 gtk_widget_child_focus(target, GTK_DIR_TAB_FORWARD);
                             } else if (target) {
                                 gtk_widget_grab_focus(target);
                             } else {
                                 // Backwards out of the first group: the header bar buttons
                                 gtk_widget_child_focus(GTK_WIDGET(self->window.get()), GTK_DIR_TAB_BACKWARD);
                             }
                             return true;
                         }),
                         this);
        gtk_widget_add_controller(GTK_WIDGET(box), keys);

        // Double click / Enter on a swatch: take it
        g_signal_connect(box, "child-activated", G_CALLBACK(+[](GtkFlowBox*, GtkFlowBoxChild*, gpointer d) {
                             static_cast<SelectBackgroundColorDialog*>(d)->apply();
                         }),
                         this);
    }

    g_signal_connect(hexRow, "changed", G_CALLBACK(+[](GtkEditable*, gpointer d) {
                         static_cast<SelectBackgroundColorDialog*>(d)->onHexChanged();
                     }),
                     this);
    g_signal_connect(hexRow, "entry-activated", G_CALLBACK(+[](AdwEntryRow*, gpointer d) {
                         auto* self = static_cast<SelectBackgroundColorDialog*>(d);
                         if (!gtk_widget_has_css_class(self->hexRow, "error")) {
                             self->apply();
                         }
                     }),
                     this);
    g_signal_connect_swapped(builder.get("btPick"), "clicked", G_CALLBACK(+[](SelectBackgroundColorDialog* self) {
                                 self->chooseWithSystemDialog();
                             }),
                             this);

    g_signal_connect_swapped(builder.get("btCancel"), "clicked", G_CALLBACK(gtk_window_close), window.get());
    g_signal_connect_swapped(builder.get("btOk"), "clicked", G_CALLBACK(+[](SelectBackgroundColorDialog* self) {
                                 self->apply();
                             }),
                             this);

    setCurrent(current);

    // Focus the swatch that is in use; with a custom color, the first paper color
    GtkWidget* focus = GTK_WIDGET(gtk_flow_box_get_child_at_index(presetBox, 0));
    for (const Swatch& s: swatches) {
        if (sameColor(s.color, current)) {
            focus = s.child;
            break;
        }
    }
    gtk_window_set_focus(window.get(), focus);
    // The flow box only starts its arrow key navigation once it was entered through its own focus handling, which
    // needs the window on screen: do it when it is mapped
    GtkWidget* box = gtk_widget_get_parent(focus);
    g_signal_connect(window.get(), "map", G_CALLBACK(+[](GtkWidget* w, gpointer b) {
                         gtk_widget_child_focus(GTK_WIDGET(b), GTK_DIR_TAB_FORWARD);
                         g_signal_handlers_disconnect_by_data(w, b);
                     }),
                     box);
}

SelectBackgroundColorDialog::~SelectBackgroundColorDialog() {
    aliveFlag.invalidate();
    if (cancellable) {
        g_cancellable_cancel(cancellable.get());  // the chooser's answer would find nobody home
    }
    // The draw functions point into this object
    for (Swatch& s: swatches) { gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(s.area), nullptr, nullptr, nullptr); }
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(preview), nullptr, nullptr, nullptr);
}

void SelectBackgroundColorDialog::addSwatch(GtkFlowBox* box, const GdkRGBA& color, const char* name) {
    GtkWidget* area = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(area), SWATCH_SIZE);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(area), SWATCH_SIZE);

    gtk_flow_box_append(box, area);
    GtkWidget* child = gtk_widget_get_parent(area);
    swatches.push_back(Swatch{this, color, area, child, box});
    Swatch& s = swatches.back();

    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area),
                                   +[](GtkDrawingArea* a, cairo_t* cr, int w, int h, gpointer d) {
                                       auto* swatch = static_cast<Swatch*>(d);
                                       drawSwatch(cr, w, h, *swatch, sameColor(swatch->color, swatch->dlg->current),
                                                  GTK_WIDGET(a));
                                   },
                                   &s, nullptr);

    std::string label = std::string(name) + " " + toHex(color);
    gtk_widget_set_tooltip_text(child, label.c_str());
    gtk_accessible_update_property(GTK_ACCESSIBLE(child), GTK_ACCESSIBLE_PROPERTY_LABEL, label.c_str(), -1);
}

void SelectBackgroundColorDialog::drawSwatch(cairo_t* cr, int width, int height, const Swatch& swatch, bool selected,
                                             GtkWidget* area) {
    double cx = width / 2.0;
    double cy = height / 2.0;
    double r = std::min(width, height) / 2.0 - 3;
    const GdkRGBA& c = swatch.color;

    cairo_arc(cr, cx, cy, r, 0, 2 * M_PI);
    cairo_set_source_rgb(cr, c.red, c.green, c.blue);
    cairo_fill_preserve(cr);
    // Thin outline so that white and black swatches do not melt into the window
    GdkRGBA fg;
    gtk_widget_get_color(area, &fg);
    cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, .28);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);

    if (selected) {
        GdkRGBA mark = contrastingColor(c);
        cairo_set_source_rgba(cr, mark.red, mark.green, mark.blue, 1);
        cairo_set_line_width(cr, 2.4);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        cairo_move_to(cr, cx - 6.5, cy + .5);
        cairo_line_to(cr, cx - 2, cy + 5);
        cairo_line_to(cr, cx + 6.5, cy - 4.5);
        cairo_stroke(cr);
    }
}

void SelectBackgroundColorDialog::drawPreview(cairo_t* cr, int width, int height) {
    const double radius = 12;
    // The page
    roundedRect(cr, .5, .5, width - 1, height - 1, radius);
    cairo_set_source_rgb(cr, current.red, current.green, current.blue);
    cairo_fill_preserve(cr);
    GdkRGBA fg;
    gtk_widget_get_color(preview, &fg);
    cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, .22);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);

    // A few ruled lines to read the color as paper
    GdkRGBA ink = contrastingColor(current, .09);
    cairo_set_source_rgba(cr, ink.red, ink.green, ink.blue, ink.alpha);
    cairo_set_line_width(cr, 1);
    for (int i = 1; i <= 3; i++) {
        double y = std::floor(height * i / 4.0) + .5;
        cairo_move_to(cr, 16, y);
        cairo_line_to(cr, width - 16, y);
    }
    cairo_stroke(cr);

    // Hex code, centered
    GdkRGBA text = contrastingColor(current, .85);
    PangoLayout* layout = gtk_widget_create_pango_layout(preview, toHex(current).c_str());
    PangoAttrList* attrs = pango_attr_list_new();
    pango_attr_list_insert(attrs, pango_attr_weight_new(PANGO_WEIGHT_BOLD));
    pango_attr_list_insert(attrs, pango_attr_scale_new(1.4));
    pango_layout_set_attributes(layout, attrs);
    pango_attr_list_unref(attrs);
    int tw = 0;
    int th = 0;
    pango_layout_get_pixel_size(layout, &tw, &th);
    // The text sits on a patch of paper so that the ruled lines do not run through it
    roundedRect(cr, (width - tw) / 2.0 - 14, (height - th) / 2.0 - 4, tw + 28, th + 8, 8);
    cairo_set_source_rgb(cr, current.red, current.green, current.blue);
    cairo_fill(cr);
    cairo_set_source_rgba(cr, text.red, text.green, text.blue, text.alpha);
    cairo_move_to(cr, (width - tw) / 2.0, (height - th) / 2.0);
    pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);
}

void SelectBackgroundColorDialog::setCurrent(const GdkRGBA& color, bool updateHexField) {
    current = color;
    current.alpha = 1.f;

    syncSelection();

    if (updateHexField) {
        syncing = true;
        gtk_editable_set_text(GTK_EDITABLE(hexRow), toHex(current).c_str());
        syncing = false;
        gtk_widget_remove_css_class(hexRow, "error");
    }
    for (Swatch& s: swatches) { gtk_widget_queue_draw(s.area); }
    gtk_widget_queue_draw(preview);
}

void SelectBackgroundColorDialog::syncSelection() {
    syncing = true;
    for (GtkFlowBox* box: {presetBox, recentBox}) {
        GtkFlowBoxChild* match = nullptr;
        for (const Swatch& s: swatches) {
            if (s.box == box && sameColor(s.color, current)) {
                match = GTK_FLOW_BOX_CHILD(s.child);
                break;
            }
        }
        if (match) {
            gtk_flow_box_select_child(box, match);
        } else {
            gtk_flow_box_unselect_all(box);
        }
    }
    syncing = false;
}

void SelectBackgroundColorDialog::onHexChanged() {
    if (syncing) {
        return;
    }
    std::string text = gtk_editable_get_text(GTK_EDITABLE(hexRow));
    // Accept "ffcc00" and "fc0" as well as "#ffcc00"
    auto isHex = [](const std::string& s) {
        return (s.size() == 3 || s.size() == 6) && std::all_of(s.begin(), s.end(), [](unsigned char ch) {
                   return std::isxdigit(ch);
               });
    };
    if (isHex(text)) {
        text = "#" + text;
    }
    GdkRGBA parsed;
    if (!text.empty() && gdk_rgba_parse(&parsed, text.c_str())) {
        gtk_widget_remove_css_class(hexRow, "error");
        setCurrent(parsed, false);
    } else if (!text.empty()) {
        gtk_widget_add_css_class(hexRow, "error");
    } else {
        gtk_widget_remove_css_class(hexRow, "error");
    }
}

void SelectBackgroundColorDialog::chooseWithSystemDialog() {
    struct ColorDialogState {
        xoj::util::AliveToken alive;
        SelectBackgroundColorDialog* self;
    };
    gtk_color_dialog_choose_rgba(
            systemDialog.get(), window.get(), &current, cancellable.get(),
            +[](GObject* source, GAsyncResult* res, gpointer data) {
                std::unique_ptr<ColorDialogState> state(static_cast<ColorDialogState*>(data));
                xoj::util::GErrorGuard err{};
                GdkRGBA* rgba =
                        gtk_color_dialog_choose_rgba_finish(GTK_COLOR_DIALOG(source), res, xoj::util::out_ptr(err));
                if (!state->alive) {
                    if (rgba) {
                        gdk_rgba_free(rgba);
                    }
                    return;
                }
                auto* self = state->self;
                if (rgba) {
                    self->setCurrent(*rgba);
                    gdk_rgba_free(rgba);
                } else if (err && !g_error_matches(err.get(), GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
                           !g_error_matches(err.get(), G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
                    g_warning("Select background color dialog error: %s", err->message);
                }
            },
            new ColorDialogState{aliveFlag.token(), this});
}

void SelectBackgroundColorDialog::apply() {
    storeLastUsedValuesInSettings(current);
    callback(Util::GdkRGBA_to_argb(current));
    gtk_window_close(window.get());
}

void SelectBackgroundColorDialog::loadLastUsedValuesFromSettings() {
    Settings* settings = control->getSettings();
    SElement& el = settings->getCustomElement("lastUsedPageBgColor");

    int count = 0;
    el.getInt("count", count);

    for (int i = 0; i < count && lastBackgroundColors.size() < LAST_BACKGROUND_COLOR_COUNT; i++) {
        int iColor{};
        char* settingName = g_strdup_printf("color%02i", i);
        bool read = el.getInt(settingName, iColor);
        g_free(settingName);

        if (!read) {
            continue;
        }

        GdkRGBA c = Util::rgb_to_GdkRGBA(Color(as_unsigned(iColor)));
        if (std::none_of(lastBackgroundColors.begin(), lastBackgroundColors.end(),
                         [&](const GdkRGBA& o) { return sameColor(o, c); })) {
            lastBackgroundColors.push_back(c);
        }
    }
}

void SelectBackgroundColorDialog::storeLastUsedValuesInSettings(const GdkRGBA& color) {
    // The newest color goes first; one that was used before moves up instead of being listed twice
    std::erase_if(lastBackgroundColors, [&](const GdkRGBA& o) { return sameColor(o, color); });
    lastBackgroundColors.insert(lastBackgroundColors.begin(), color);
    if (lastBackgroundColors.size() > LAST_BACKGROUND_COLOR_COUNT) {
        lastBackgroundColors.resize(LAST_BACKGROUND_COLOR_COUNT);
    }

    Settings* settings = control->getSettings();
    SElement& el = settings->getCustomElement("lastUsedPageBgColor");

    el.setInt("count", static_cast<int>(lastBackgroundColors.size()));
    for (size_t i = 0; i < lastBackgroundColors.size(); i++) {
        char* settingName = g_strdup_printf("color%02zu", i);
        el.setIntHex(settingName, int(uint32_t(Util::GdkRGBA_to_argb(lastBackgroundColors[i]))));
        g_free(settingName);
    }

    settings->customSettingsChanged();
}
