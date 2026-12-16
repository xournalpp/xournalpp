#include "BackgroundSelectDialogBase.h"

#include <algorithm>  // for any_of
#include <utility>    // for move

#include <glib-object.h>  // for G_CALLBACK, g_signal_connect

#include "gui/Builder.h"

#include "BaseElementView.h"  // for BaseElementView

class GladeSearchpath;


constexpr auto UI_FILE = "backgroundSelection.ui";
constexpr auto UI_DIALOG_NAME = "Dialog";

BackgroundSelectDialogBase::BackgroundSelectDialogBase(GladeSearchpath* gladeSearchPath, Document* doc,
                                                       Settings* settings, const char* title):
        settings(settings), doc(doc) {
    Builder builder(gladeSearchPath, UI_FILE);
    this->window.reset(GTK_WINDOW(builder.get(UI_DIALOG_NAME)));
    gtk_window_set_title(window.get(), title);
    adw_window_title_set_title(ADW_WINDOW_TITLE(builder.get("windowTitle")), title);

    this->okButton = builder.get("btOk");
    this->optionsBox = GTK_BOX(builder.get("optionsBox"));
    this->flowBox = GTK_FLOW_BOX(builder.get("flowBox"));
    this->contentStack = GTK_STACK(builder.get("contentStack"));
    this->emptyPage = ADW_STATUS_PAGE(builder.get("emptyPage"));

    g_signal_connect_swapped(builder.get("btCancel"), "clicked", G_CALLBACK(gtk_window_close), this->window.get());

    g_signal_connect(flowBox, "selected-children-changed", G_CALLBACK(+[](GtkFlowBox* box, gpointer d) {
                         auto* self = static_cast<BackgroundSelectDialogBase*>(d);
                         if (self->updatingSelection) {
                             return;
                         }
                         GtkFlowBoxChild* child = nullptr;
                         // Single selection mode: at most one child
                         gtk_flow_box_selected_foreach(
                                 box,
                                 +[](GtkFlowBox*, GtkFlowBoxChild* c, gpointer out) {
                                     *static_cast<GtkFlowBoxChild**>(out) = c;
                                 },
                                 &child);
                         self->selected = child ? static_cast<size_t>(gtk_flow_box_child_get_index(child)) : npos;
                         self->updateOkButton();
                     }),
                     this);

    // Double click / Enter on a thumbnail picks it
    g_signal_connect(flowBox, "child-activated", G_CALLBACK(+[](GtkFlowBox*, GtkFlowBoxChild* child, gpointer d) {
                         auto* self = static_cast<BackgroundSelectDialogBase*>(d);
                         self->setSelected(static_cast<size_t>(gtk_flow_box_child_get_index(child)));
                         self->ok();
                     }),
                     this);

    gtk_flow_box_set_filter_func(
            flowBox,
            +[](GtkFlowBoxChild* child, gpointer d) -> gboolean {
                return static_cast<BackgroundSelectDialogBase*>(d)->isEntryVisible(
                        static_cast<size_t>(gtk_flow_box_child_get_index(child)));
            },
            this, nullptr);

    // One tab stop for the whole grid (the arrow keys, Home and End move inside it), not one per thumbnail:
    // Tab goes on to the Select button, Shift+Tab back to the controls above the grid
    auto* keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed",
                     G_CALLBACK(+[](GtkEventControllerKey*, guint keyval, guint, GdkModifierType state,
                                    gpointer d) -> gboolean {
                         auto* self = static_cast<BackgroundSelectDialogBase*>(d);
                         if (state & (GDK_CONTROL_MASK | GDK_ALT_MASK)) {
                             return false;
                         }
                         if (keyval == GDK_KEY_Tab) {
                             gtk_widget_grab_focus(self->okButton);
                             return true;
                         }
                         if (keyval == GDK_KEY_ISO_Left_Tab) {
                             if (!gtk_widget_child_focus(GTK_WIDGET(self->optionsBox), GTK_DIR_TAB_BACKWARD)) {
                                 gtk_widget_child_focus(GTK_WIDGET(self->window.get()), GTK_DIR_TAB_BACKWARD);
                             }
                             return true;
                         }
                         return false;
                     }),
                     this);
    gtk_widget_add_controller(GTK_WIDGET(flowBox), keys);

    gtk_widget_set_sensitive(this->okButton, false);
}

BackgroundSelectDialogBase::~BackgroundSelectDialogBase() = default;

auto BackgroundSelectDialogBase::getSettings() -> Settings* { return this->settings; }

auto BackgroundSelectDialogBase::isEntryVisible(size_t) const -> bool { return true; }

void BackgroundSelectDialogBase::setEmptyState(const char* iconName, const char* title, const char* description) {
    adw_status_page_set_icon_name(emptyPage, iconName);
    adw_status_page_set_title(emptyPage, title);
    adw_status_page_set_description(emptyPage, description);
}

void BackgroundSelectDialogBase::populate() {
    for (const auto& e: entries) {
        gtk_flow_box_append(flowBox, e->getWidget());
    }

    refilter();
    selectFirstVisible();
    if (this->selected < entries.size()) {
        selectAndFocus(selected);
    }
}

void BackgroundSelectDialogBase::selectAndFocus(size_t index) {
    setSelected(index);
    if (index >= entries.size()) {
        return;
    }
    GtkWidget* child = entries[index]->getWidget();
    gtk_window_set_focus(window.get(), child);
    // The flow box only starts its arrow key navigation once it was entered through its own focus handling, which
    // needs the window on screen: do it when it is mapped
    struct Focus {
        GtkWidget* box;
        GtkWidget* child;
    };
    g_signal_connect_data(
            window.get(), "map",
            G_CALLBACK(+[](GtkWidget* w, gpointer d) {
                auto* f = static_cast<Focus*>(d);
                gtk_widget_child_focus(f->box, GTK_DIR_TAB_FORWARD);
            }),
            new Focus{GTK_WIDGET(flowBox), child}, +[](gpointer d, GClosure*) { delete static_cast<Focus*>(d); },
            GConnectFlags(0));
}

void BackgroundSelectDialogBase::selectFirstVisible() {
    for (size_t i = 0; i < entries.size(); i++) {
        if (isEntryVisible(i)) {
            setSelected(i);
            return;
        }
    }
}

void BackgroundSelectDialogBase::refilter() {
    gtk_flow_box_invalidate_filter(flowBox);

    bool anyVisible = false;
    for (size_t i = 0; i < entries.size(); i++) { anyVisible = anyVisible || isEntryVisible(i); }
    gtk_stack_set_visible_child_name(contentStack, anyVisible ? "grid" : "empty");

    if (anyVisible && !(selected < entries.size() && isEntryVisible(selected))) {
        // The selection went away with the filter: keep Enter useful by moving it to the first thumbnail left
        selectFirstVisible();
    }
    updateOkButton();
}

void BackgroundSelectDialogBase::updateOkButton() {
    gtk_widget_set_sensitive(okButton, selected < entries.size() && isEntryVisible(selected));
}

void BackgroundSelectDialogBase::setSelected(size_t selected) {
    if (selected >= entries.size()) {
        return;
    }
    this->updatingSelection = true;
    gtk_flow_box_select_child(flowBox, GTK_FLOW_BOX_CHILD(entries[selected]->getWidget()));
    this->updatingSelection = false;
    this->selected = selected;
    updateOkButton();
}

void BackgroundSelectDialogBase::ok() {
    if (gtk_widget_get_sensitive(okButton)) {
        gtk_widget_activate(okButton);
    }
}
