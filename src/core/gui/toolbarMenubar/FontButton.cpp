#include "FontButton.h"

#include <utility>  // for move

#include <glib-object.h>  // for g_object_unref, g_signal_connect
#include <pango/pango.h>  // for PangoFontDescription

#include "control/actions/ActionDatabase.h"       // for ActionDatabase
#include "gui/toolbarMenubar/AbstractToolItem.h"  // for AbstractToolItem
#include "gui/toolbarMenubar/ToolbarIcon.h"
#include "util/GtkUtil.h"  // for setWidgetFollowActionEnabled
#include "util/i18n.h"     // for _
#include "util/raii/GVariantSPtr.h"

static constexpr const char* ICON_NAME = "xopp-font-button";

namespace {

void fontDescChangedCallback(GObject* obj, GParamSpec*, gpointer actionPtr) {
    const PangoFontDescription* desc = gtk_font_dialog_button_get_font_desc(GTK_FONT_DIALOG_BUTTON(obj));
    if (!desc) {
        return;
    }
    gchar* str = pango_font_description_to_string(desc);
    g_action_change_state(G_ACTION(actionPtr), g_variant_new_string(str));
    g_free(str);
}

}  // namespace

FontButton::FontButton(std::string id, ActionDatabase& db):
        AbstractToolItem(std::move(id), Category::TOOLS), gAction(db.getAction(Action::FONT)) {}

auto FontButton::createItem(bool horizontal) -> xoj::util::WidgetSPtr {
    if (horizontal) {
        GtkFontDialog* dialog = gtk_font_dialog_new();
        gtk_font_dialog_set_title(dialog, _("Select Font"));
        // gtk_font_dialog_button_new() takes ownership of dialog (transfer full)
        GtkWidget* btn = gtk_font_dialog_button_new(dialog);

        gtk_widget_set_tooltip_text(btn, getToolDisplayName().c_str());
        xoj::util::gtk::setWidgetFollowActionEnabled(btn, G_ACTION(gAction.get()));

        xoj::util::GVariantSPtr font(g_action_get_state(G_ACTION(gAction.get())), xoj::util::adopt);
        const char* descStr = font ? g_variant_get_string(font.get(), nullptr) : nullptr;
        if (descStr && *descStr) {
            PangoFontDescription* desc = pango_font_description_from_string(descStr);
            gtk_font_dialog_button_set_font_desc(GTK_FONT_DIALOG_BUTTON(btn), desc);
            pango_font_description_free(desc);
        }

        g_signal_connect(btn, "notify::font-desc", G_CALLBACK(fontDescChangedCallback), gAction.get());

        g_signal_connect_object(
                gAction.get(), "notify::state", G_CALLBACK(+[](GObject* action, GParamSpec*, gpointer btnPtr) {
                    xoj::util::GVariantSPtr state(g_action_get_state(G_ACTION(action)), xoj::util::adopt);
                    const char* str = state ? g_variant_get_string(state.get(), nullptr) : nullptr;
                    if (!str || !*str) {
                        return;
                    }
                    PangoFontDescription* desc = pango_font_description_from_string(str);
                    g_signal_handlers_block_by_func(btnPtr, reinterpret_cast<gpointer>(fontDescChangedCallback),
                                                    action);
                    gtk_font_dialog_button_set_font_desc(GTK_FONT_DIALOG_BUTTON(btnPtr), desc);
                    g_signal_handlers_unblock_by_func(btnPtr, reinterpret_cast<gpointer>(fontDescChangedCallback),
                                                      action);
                    pango_font_description_free(desc);
                }),
                btn, GConnectFlags(0));

        return xoj::util::WidgetSPtr(btn, xoj::util::adopt);
    }

    // In a vertical toolbar, we do not have the space to describe the font in the button
    GtkWidget* btn = gtk_button_new();
    xoj::toolbar::setToolbarButtonIcon(GTK_BUTTON(btn), ICON_NAME);
    gtk_widget_set_tooltip_text(btn, getToolDisplayName().c_str());
    gtk_actionable_set_action_name(GTK_ACTIONABLE(btn),
                                   (std::string("win.") + Action_toString(Action::SELECT_FONT)).c_str());
    return xoj::util::WidgetSPtr(btn, xoj::util::adopt);
}

auto FontButton::getToolDisplayName() const -> std::string { return _("Font"); }

auto FontButton::getNewToolIcon() const -> GtkWidget* { return xoj::toolbar::newToolbarIcon(ICON_NAME); }
