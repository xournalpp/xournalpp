#include "GotoDialog.h"

#include <memory>  // for allocator

#include "gui/Builder.h"
#include "util/i18n.h"


class GladeSearchpath;

constexpr auto UI_FILE = "goto.ui";
constexpr auto UI_DIALOG_NAME = "gotoDialog";

using namespace xoj::popup;

GotoDialog::GotoDialog(GladeSearchpath* gladeSearchPath, size_t initialPage, size_t maxPage,
                       std::function<void(size_t)> callback):
        callback(callback) {
    Builder builder(gladeSearchPath, UI_FILE);
    this->window.reset(GTK_WINDOW(builder.get(UI_DIALOG_NAME)));
    this->spinRow = ADW_SPIN_ROW(builder.get("spinPage"));
    adw_spin_row_set_range(this->spinRow, 1, static_cast<double>(maxPage));
    adw_spin_row_set_value(this->spinRow, static_cast<double>(initialPage + 1));
    const std::string spinSubtitle = FS(_F("1 to {1}") % maxPage);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(this->spinRow), spinSubtitle.c_str());

    // Focus the number with its content selected, so typing replaces it
    gtk_window_set_focus(this->window.get(), GTK_WIDGET(this->spinRow));
    gtk_editable_select_region(GTK_EDITABLE(this->spinRow), 0, -1);

    g_signal_connect_swapped(builder.get("btOk"), "clicked", G_CALLBACK(+[](GotoDialog* self) { self->accept(); }),
                             this);

    // Submit from the spin row on the same Enter press that commits the typed number.
    auto* keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed",
                     G_CALLBACK(+[](GtkEventControllerKey*, guint key, guint, GdkModifierType state,
                                    gpointer data) -> gboolean {
                         if ((state & gtk_accelerator_get_default_mod_mask()) == 0 &&
                             (key == GDK_KEY_Return || key == GDK_KEY_KP_Enter || key == GDK_KEY_ISO_Enter)) {
                             static_cast<GotoDialog*>(data)->accept();
                             return true;
                         }
                         return false;
                     }),
                     this);
    gtk_widget_add_controller(GTK_WIDGET(this->spinRow), keys);
}

GotoDialog::~GotoDialog() = default;

void GotoDialog::accept() {
    adw_spin_row_update(this->spinRow);
    this->callback(static_cast<size_t>(adw_spin_row_get_value(this->spinRow)));
    gtk_window_close(this->window.get());
}
