/*
 * Xournal++
 *
 * RAII wrappers for C library classes
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <cstddef>
#include <memory>
#include <utility>

#include <gtk/gtk.h>


namespace xoj::util {

inline namespace raii {

/**
 * RAII owner for a GtkWindow* that automatically clears its pointer if GTK destroys the window
 * externally (e.g. via destroy-with-parent or user close) so ~GtkWindowUPtr() never double-destroys.
 */
class GtkWindowUPtr final {
public:
    GtkWindowUPtr() noexcept = default;
    GtkWindowUPtr(std::nullptr_t) noexcept {}
    explicit GtkWindowUPtr(GtkWindow* w) noexcept { reset(w); }

    GtkWindowUPtr(const GtkWindowUPtr&) = delete;
    GtkWindowUPtr& operator=(const GtkWindowUPtr&) = delete;

    GtkWindowUPtr(GtkWindowUPtr&& other) noexcept { *this = std::move(other); }
    GtkWindowUPtr& operator=(GtkWindowUPtr&& other) noexcept {
        if (this != &other) {
            reset(other.release());
        }
        return *this;
    }

    ~GtkWindowUPtr() { reset(); }

    [[nodiscard]] GtkWindow* get() const noexcept { return window; }
    explicit operator bool() const noexcept { return window != nullptr; }
    [[nodiscard]] bool operator==(std::nullptr_t) const noexcept { return window == nullptr; }

    GtkWindow* release() noexcept {
        disconnectDestroy();
        GtkWindow* w = window;
        window = nullptr;
        return w;
    }

    void reset(GtkWindow* w = nullptr) noexcept {
        if (w == window) {
            return;
        }
        GtkWindow* old = release();
        if (old) {
            gtk_window_destroy(old);
        }
        if (w) {
            window = w;
            destroyHandlerId = g_signal_connect(w, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer data) {
                                                    auto* self = static_cast<GtkWindowUPtr*>(data);
                                                    self->window = nullptr;
                                                    self->destroyHandlerId = 0;
                                                }),
                                                this);
        }
    }

private:
    void disconnectDestroy() noexcept {
        if (window && destroyHandlerId != 0) {
            g_signal_handler_disconnect(window, destroyHandlerId);
            destroyHandlerId = 0;
        }
    }

    GtkWindow* window = nullptr;
    gulong destroyHandlerId = 0;
};

namespace specialization {
struct GtkNativeDialogDeleter {
    void operator()(GtkNativeDialog* w) {
        if (w) {
            gtk_native_dialog_destroy(w);
        }
    }
};
};  // namespace specialization
using GtkNativeDialogUPtr = std::unique_ptr<GtkNativeDialog, specialization::GtkNativeDialogDeleter>;


};  // namespace raii
};  // namespace xoj::util
