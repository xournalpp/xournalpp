/*
 * Xournal++
 *
 * PopupWindow base class
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <memory>
#include <utility>

#include <gtk/gtk.h>

#include "util/Assert.h"

namespace xoj::popup {

/**
 * @brief The class PopupWindowWrapper allows a safe non-blocking creation and display of a popup window.
 * It shows the popup (upon a call to show()) and tasks a callback function to actually delete the popup once it has
 * been closed by the user.
 */
template <class PopupType>
class PopupWindowWrapper {
public:
    PopupWindowWrapper() = delete;
    PopupWindowWrapper(const PopupWindowWrapper&) = delete;
    PopupWindowWrapper(PopupWindowWrapper&&) = delete;

    template <class... Args>
    PopupWindowWrapper(Args&&... args) {
        popup = new PopupType(std::forward<Args>(args)...);
    }
    ~PopupWindowWrapper() { delete popup; }

    void show(GtkWindow* parent) {
        if constexpr (requires { popup->show(parent); }) {
            popup->show(parent);
            popup = nullptr;
            return;
        } else {
            GtkWindow* win = popup->getWindow();
            gtk_window_set_transient_for(win, parent);
            gtk_window_set_modal(win, true);

            // Bind C++ lifetime to GTK "destroy" rather than "close-request" so destroy-with-parent
            // dialogs are also freed cleanly without double-destroy.
            g_signal_connect(win, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer popupPtr) {
                                 delete static_cast<PopupType*>(popupPtr);
                             }),
                             popup);
            gtk_window_present(win);

            /*
             * The actual popup must outlive this wrapper (so the main loop can go on).
             * As a consequence, once the popup is shown, this wrapper does not own the popup anymore.
             * The popup will get destroyed by the signal connected above.
             */
            popup = nullptr;
        }
    }
    void showNative(GtkWindow* parent, bool modal = true) {
        if constexpr (requires { popup->show(parent, modal); }) {
            popup->show(parent, modal);
            popup = nullptr;
            return;
        } else {
            GtkNativeDialog* native = popup->getNativeDialog();
            gtk_native_dialog_set_transient_for(native, parent);
            gtk_native_dialog_set_modal(native, modal);

            g_signal_connect(native, "response", G_CALLBACK(+[](GtkNativeDialog* dlg, gint, gpointer popupPtr) {
                                 g_object_ref(dlg);
                                 delete static_cast<PopupType*>(popupPtr);
                                 g_object_unref(dlg);
                             }),
                             popup);
            gtk_native_dialog_show(native);
            /*
             * The actual popup must outlive this wrapper (so the main loop can go on).
             * As a consequence, once the popup is shown, this wrapper does not own the popup anymore.
             * The popup will get destroyed by the signal connected above.
             */
            popup = nullptr;
        }
    }

    PopupType* getPopup() const {
        xoj_assert_message(popup, "Do not call getPopup() after show()!");
        return popup;
    }

private:
    PopupType* popup = nullptr;
};
};  // namespace xoj::popup
