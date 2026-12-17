#include "ColorSelectorToolItem.h"

#include <gtk/gtk.h>

#include "control/actions/ActionDatabase.h"
#include "gui/toolbarMenubar/icon/ColorIcon.h"  // for ColorIcon
#include "util/Color.h"
#include "util/GVariantTemplate.h"
#include "util/GtkUtil.h"  // for setWidgetFollowActionEnabled
#include "util/i18n.h"     // for _

constexpr int ICON_SIZE = 22;

ColorSelectorToolItem::ColorSelectorToolItem(ActionDatabase& db):
        AbstractToolItem("COLOR_SELECT", Category::COLORS), gAction(db.getAction(Action::TOOL_COLOR)) {}

auto ColorSelectorToolItem::createItem(bool) -> xoj::util::WidgetSPtr {
    GtkWidget* btn = gtk_button_new();
    gtk_widget_set_focus_on_click(btn, false);
    xoj::util::GVariantSPtr v(g_action_get_state(G_ACTION(gAction.get())), xoj::util::adopt);
    Color initialColor = getGVariantValue<Color>(v.get());
    gtk_button_set_child(GTK_BUTTON(btn), ColorIcon::newGtkImage(initialColor, ICON_SIZE, false));

    gtk_widget_set_tooltip_text(btn, this->getToolDisplayName().c_str());
    xoj::util::gtk::setWidgetFollowActionEnabled(btn, G_ACTION(gAction.get()));

    // Open GTK 4.10+ GtkColorDialog asynchronously on click
    g_signal_connect(btn, "clicked", G_CALLBACK(+[](GtkButton* button, gpointer actionPtr) {
                         auto* action = G_ACTION(actionPtr);
                         xoj::util::GVariantSPtr state(g_action_get_state(action), xoj::util::adopt);
                         GdkRGBA initial = Util::rgb_to_GdkRGBA(getGVariantValue<Color>(state.get()));

                         GtkColorDialog* dialog = gtk_color_dialog_new();
                         gtk_color_dialog_set_title(dialog, _("Select color"));
                         gtk_color_dialog_set_with_alpha(dialog, FALSE);

                         GtkRoot* root = gtk_widget_get_root(GTK_WIDGET(button));
                         GtkWindow* parentWin = GTK_IS_WINDOW(root) ? GTK_WINDOW(root) : nullptr;

                         g_object_ref(action);
                         gtk_color_dialog_choose_rgba(
                                 dialog, parentWin, &initial, nullptr,
                                 +[](GObject* source, GAsyncResult* res, gpointer userData) {
                                     auto* act = G_ACTION(userData);
                                     GError* err = nullptr;
                                     GdkRGBA* rgba =
                                             gtk_color_dialog_choose_rgba_finish(GTK_COLOR_DIALOG(source), res, &err);
                                     if (rgba) {
                                         g_action_change_state(act, makeGVariant(Util::GdkRGBA_to_rgb(*rgba)));
                                         gdk_rgba_free(rgba);
                                     } else {
                                         g_clear_error(&err);
                                     }
                                     g_object_unref(act);
                                 },
                                 action);
                         g_object_unref(dialog);
                     }),
                     gAction.get());

    // The color follows the value of the GAction state
    // NB: we use the notify::state signal because "change-state" is not raised by g_simple_action_set_state()
    g_signal_connect_object(gAction.get(), "notify::state", G_CALLBACK(+[](GObject* a, GParamSpec*, gpointer btn) {
                                xoj::util::GVariantSPtr state(g_action_get_state(G_ACTION(a)), xoj::util::adopt);
                                auto c = getGVariantValue<Color>(state.get());
                                gtk_button_set_child(GTK_BUTTON(btn), ColorIcon::newGtkImage(c, ICON_SIZE, false));
                            }),
                            btn, GConnectFlags(0));

    return xoj::util::WidgetSPtr(btn, xoj::util::adopt);
}

auto ColorSelectorToolItem::getToolDisplayName() const -> std::string { return _("Select color"); }

auto ColorSelectorToolItem::getNewToolIcon() const -> GtkWidget* {
    return ColorIcon::newGtkImage(Colors::gray, ICON_SIZE, false);
}
