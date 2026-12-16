#include "SettingsDialogPaletteTab.h"

#include <adwaita.h>

#include "gui/toolbarMenubar/icon/ColorIcon.h"
#include "util/PathUtil.h"
#include "util/StringUtils.h"
#include "util/XojMsgBox.h"
#include <gtk/gtk.h>
#include "util/i18n.h"

static const char* const G_OBJECT_PALETTE_PATH = "xournalpp.palettePath";


////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// HELPER
////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

void setGObjectPalettePath(GObject* gObject, const fs::path& path) {
    g_object_set_data(gObject, G_OBJECT_PALETTE_PATH, (gpointer)&path);
}

auto getGObjectPalettePath(GObject* gObject) -> fs::path {
    auto* pathPointer = (fs::path*)g_object_get_data(gObject, G_OBJECT_PALETTE_PATH);
    return *pathPointer;
}

/// Plain text, e.g. "Built-in palettes / xournalpp.gpl"
auto getDisplayPalettePath(const fs::path& path) -> std::string {
    if (path.parent_path() == Util::getBuiltInPaletteDirectoryPath()) {
        return FS(_F("Built-in palettes")) + " / " + char_cast(path.filename().u8string().c_str());
    } else if (path.parent_path() == Util::getCustomPaletteDirectoryPath()) {
        return FS(_F("User palettes")) + " / " + char_cast(path.filename().u8string().c_str());
    } else {
        g_warning("Unexpected type of palette path encountered %s", char_cast(path.parent_path().u8string().c_str()));
        return char_cast(path.u8string().c_str());
    }
}

/// Palette names and file names are arbitrary text: rows must not interpret them as Pango markup
static GtkWidget* newPlainRow(const std::string& title, const std::string& subtitle) {
    GtkWidget* row = adw_action_row_new();
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), false);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title.c_str());
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle.c_str());
    adw_action_row_set_title_lines(ADW_ACTION_ROW(row), 1);
    adw_action_row_set_subtitle_lines(ADW_ACTION_ROW(row), 1);
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), true);
    return row;
}

/// A check mark that is only visible on the selected row
static GtkWidget* newSelectionMark() {
    GtkWidget* mark = gtk_image_new_from_icon_name("object-select-symbolic");
    gtk_widget_set_valign(mark, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(mark, "accent");
    gtk_widget_set_visible(mark, false);
    return mark;
}


////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Public Methods
////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

constexpr auto UI_FILE = "paletteSettings.ui";
constexpr auto UI_PANEL_NAME = "paletteSettingsPanel";

SettingsDialogPaletteTab::SettingsDialogPaletteTab(GladeSearchpath* gladeSearchPath,
                                                   const std::vector<fs::path>& paletteDirectories):
        builder(gladeSearchPath, UI_FILE) {
    colorPaletteExplainLabel = GTK_LABEL(builder.get("colorPaletteExplainLabel"));
    paletteListBox = GTK_LIST_BOX(builder.get("paletteListBox"));
    panel = builder.get(UI_PANEL_NAME);
    renderColorPaletteExplainLabel();
    setAllPaletteFilePaths(paletteDirectories);

    // Show the check mark on the selected row only
    g_signal_connect(paletteListBox, "selected-rows-changed", G_CALLBACK(+[](GtkListBox* lb, gpointer) {
                         for (GtkWidget* row = gtk_widget_get_first_child(GTK_WIDGET(lb)); row;
                              row = gtk_widget_get_next_sibling(row)) {
                             if (auto* mark = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(row), "selectionMark"))) {
                                 gtk_widget_set_visible(mark, gtk_list_box_row_is_selected(GTK_LIST_BOX_ROW(row)));
                             }
                         }
                     }),
                     nullptr);
}

void SettingsDialogPaletteTab::renderPaletteTab(const fs::path& currentlySetPalettePath) {
    GtkListBox* lb = paletteListBox;
    if (allPaletteFilePaths.empty()) {
        renderNoPaletteFoundDisclaimer(lb);
        return;
    }

    for (const fs::path& p: allPaletteFilePaths) {
        GtkWidget* listBoxRow = renderPaletteListBoxRow(lb, p);

        if (p == currentlySetPalettePath) {
            gtk_list_box_select_row(GTK_LIST_BOX(lb), GTK_LIST_BOX_ROW(listBoxRow));
        }
    }
}


////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Private Methods
////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

auto SettingsDialogPaletteTab::renderPaletteListBoxRow(GtkListBox* lb, const fs::path& p) -> GtkWidget* {
    Palette palette{p};
    GtkWidget* listBoxRow = nullptr;

    try {
        palette.load();
        listBoxRow = newPaletteListBoxRow(palette);
    } catch (const std::exception& e) {
        listBoxRow = newErrorListBoxRow(p, e.what());
    }
    setGObjectPalettePath(G_OBJECT(listBoxRow), p);

    gtk_list_box_append(lb, listBoxRow);
    return listBoxRow;
}

void SettingsDialogPaletteTab::renderColorPaletteExplainLabel() const {
    const auto builtInDir = Util::getBuiltInPaletteDirectoryPath();
    const auto customDir = Util::getCustomPaletteDirectoryPath();
    const auto builtInUri = Util::toUri(builtInDir);
    const auto customUri = Util::toUri(customDir);

    if (builtInUri && customUri) {
        gtk_label_set_label(colorPaletteExplainLabel,
                            FS(_F("The palettes shown below are obtained from the "
                                  "<a href=\"{1}\">Built-in palettes</a> and "
                                  "<a href=\"{2}\">User palettes</a> directories:") %
                               StringUtils::markup_escape(*builtInUri) % StringUtils::markup_escape(*customUri))
                                    .c_str());
        gtk_label_set_use_markup(colorPaletteExplainLabel, true);
    } else {
        gtk_label_set_label(colorPaletteExplainLabel,
                            FS(_F("The palettes shown below are obtained from \"{1}\" and \"{2}\":") %
                               char_cast(builtInDir.u8string()) % char_cast(customDir.u8string()))
                                    .c_str());
        gtk_label_set_use_markup(colorPaletteExplainLabel, false);
    }
    gtk_label_set_wrap(colorPaletteExplainLabel, true);
    g_signal_connect(colorPaletteExplainLabel, "activate-link", G_CALLBACK(+[](GtkLabel*, gchar* uri, gpointer) {
                         XojMsgBox::openTrustedURL(nullptr, uri);
                         return true;  // default handler does not work on Windows
                     }),
                     nullptr);
}

void SettingsDialogPaletteTab::renderNoPaletteFoundDisclaimer(GtkListBox* lb) {
    GtkWidget* row = newPlainRow(FS(_F("No palette files (i.e. with extension .gpl) could be found.")),
                                 FS(_F("Using the default until another palette is configured.")));
    gtk_widget_add_css_class(row, "error");
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), false);
    gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(row), false);
    gtk_list_box_append(lb, row);
}

// use list of fs::path as input
void SettingsDialogPaletteTab::setAllPaletteFilePaths(const std::vector<fs::path>& paletteDirectories) {
    for (const fs::path& paletteDirectory: paletteDirectories) {
        std::vector<fs::path> const files = Util::listFilesSorted(paletteDirectory);
        for (const fs::path& paletteFile: files) {
            if (paletteFile.extension() == ".gpl") {
                allPaletteFilePaths.push_back(paletteFile);
            }
        }
    }
}

auto SettingsDialogPaletteTab::getSelectedPalette() const -> std::optional<fs::path> {
    GtkListBoxRow* selected_listbox_row = gtk_list_box_get_selected_row(paletteListBox);
    if (allPaletteFilePaths.empty()) {
        return std::nullopt;
    }
    if (!G_IS_OBJECT(selected_listbox_row)) {
        return std::nullopt;
    }

    return getGObjectPalettePath(G_OBJECT(selected_listbox_row));
}

auto SettingsDialogPaletteTab::newErrorListBoxRow(const fs::path& palettePath, const std::string& error) -> GtkWidget* {
    GtkWidget* row = newPlainRow(FS(_F("Error")) + ": " + error, getDisplayPalettePath(palettePath));
    gtk_widget_add_css_class(row, "error");
    return row;
}

auto SettingsDialogPaletteTab::newPaletteListBoxRow(Palette& palette) -> GtkWidget* {
    std::string const paletteName = palette.getHeader(std::string{FS(_F("Name"))});
    GtkWidget* row = newPlainRow(paletteName.empty() ? FS(_F("Palette has no Name")) : paletteName,
                                 getDisplayPalettePath(palette.getFilePath()));
    if (paletteName.empty()) {
        gtk_widget_add_css_class(row, "dim-label");
    }

    GtkWidget* colorIcons = newPaletteColorIconsBox(palette);
    gtk_widget_set_valign(colorIcons, GTK_ALIGN_CENTER);
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), colorIcons);
    GtkWidget* mark = newSelectionMark();
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), mark);
    g_object_set_data(G_OBJECT(row), "selectionMark", mark);
    return row;
}

auto SettingsDialogPaletteTab::newPaletteColorIconsBox(const Palette& palette) -> GtkWidget* {
    GtkWidget* colors = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);
    for (unsigned long i = 0; i < palette.size(); i++) {
        const NamedColor& namedColor = palette.getColorAt(i);
        const Color c = namedColor.getColor();
        GtkWidget* icon = ColorIcon::newGtkImage(c, 16, true);
        gtk_box_append(GTK_BOX(colors), icon);
    }
    gtk_widget_set_halign(colors, GTK_ALIGN_END);
    return colors;
}
