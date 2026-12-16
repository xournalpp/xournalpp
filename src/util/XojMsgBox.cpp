#include "util/XojMsgBox.h"

#include <charconv>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <utility>  // for move

#include <adwaita.h>
#include <glib-object.h>
#include <glib.h>

#include "util/PopupWindowWrapper.h"
#include "util/Util.h"
#include "util/i18n.h"  // for _, FS, _F
#include "util/raii/CStringWrapper.h"
#include "util/raii/GObjectSPtr.h"

#ifdef _WIN32
// Needed for help dialog workaround on Windows; see XojMsgBox::showHelp
#include <windows.h>
// <windows.h> must be included first
#include <shellapi.h>  // for ShellExecute
#endif

namespace {

struct ErrorDialogHandlerRegistrar {
    ErrorDialogHandlerRegistrar() {
        Util::setErrorDialogHandler(+[](const std::string& msg) { XojMsgBox::showErrorToUser(nullptr, msg); });
    }
} errorDialogHandlerRegistrar;

GtkWindow* defaultWindow = nullptr;  ///< Cleared automatically when the window is destroyed (weak pointer)

int parseResponseId(const char* response) {
    if (!response) {
        return GTK_RESPONSE_DELETE_EVENT;
    }
    std::string_view sv(response);
    if (sv == "ok") {
        return GTK_RESPONSE_OK;
    }
    if (sv == "cancel") {
        return GTK_RESPONSE_CANCEL;
    }
    int val = GTK_RESPONSE_DELETE_EVENT;
    auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), val);
    if (ec == std::errc{} && ptr == sv.data() + sv.size()) {
        return val;
    }
    return GTK_RESPONSE_DELETE_EVENT;
}

}  // namespace

XojMsgBox::XojMsgBox(AdwMessageDialog* dialog, xoj::util::move_only_function<void(int)> callback, CallbackPolicy pol):
        window(GTK_WINDOW(dialog)), callback(std::move(callback)), policy(pol) {
    this->signalId = g_signal_connect(
            dialog, "response", G_CALLBACK(+[](AdwMessageDialog* dialog, const char* response, gpointer data) {
                auto* self = static_cast<XojMsgBox*>(data);
                const int responseId = parseResponseId(response);

                // Closing/destroying the window may trigger another signal, which we want to ignore
                if (self->signalId != 0) {
                    g_signal_handler_disconnect(dialog, self->signalId);
                    self->signalId = 0;
                }

                auto cb = std::move(self->callback);
                self->callback = nullptr;
                const CallbackPolicy policy = self->policy;

                // Keep a ref across an IMMEDIATE callback in case it destroys the dialog or parent
                g_object_ref(dialog);

                if (cb) {
                    if (policy == IMMEDIATE) {
                        cb(responseId);
                    } else {  // POSTPONED
                        // Defer invoking the callback until after the dialog has been closed,
                        // because the callback may pop up another modal dialog (e.g. Save As...).
                        Util::execInUiThread([cb = std::move(cb), r = responseId]() mutable { cb(r); });
                    }
                }

                // Ensure the dialog is destroyed (triggering "destroy" -> delete *self) even if
                // "response" was emitted programmatically via adw_message_dialog_response().
                gtk_window_destroy(GTK_WINDOW(dialog));
                g_object_unref(dialog);
            }),
            this);
}

void XojMsgBox::show(GtkWindow* parent) {
    if (parent != nullptr) {
        gtk_window_set_transient_for(this->window.get(), parent);
    }
    gtk_window_set_modal(this->window.get(), true);

    // AdwMessageDialog calls gtk_window_close() (emitting "close-request") BEFORE emitting "response"
    // when a response button is clicked. Do NOT intercept "close-request" to delete *this; instead
    // delete *this on "destroy", which runs after AdwMessageDialog emits "response" (or if the dialog
    // or its parent is destroyed externally).
    this->destroySignalId = g_signal_connect(this->window.get(), "destroy", G_CALLBACK(+[](GtkWidget*, gpointer data) {
                                                 auto* self = static_cast<XojMsgBox*>(data);
                                                 self->destroySignalId = 0;
                                                 self->signalId = 0;
                                                 // Already being destroyed by GTK; release ownership so
                                                 // ~GtkWindowUPtr() won't re-destroy it.
                                                 self->window.release();
                                                 delete self;
                                             }),
                                             this);

    gtk_window_present(this->window.get());
}

XojMsgBox::~XojMsgBox() {
    if (this->window) {
        if (this->signalId != 0) {
            g_signal_handler_disconnect(this->window.get(), this->signalId);
            this->signalId = 0;
        }
        if (this->destroySignalId != 0) {
            g_signal_handler_disconnect(this->window.get(), this->destroySignalId);
            this->destroySignalId = 0;
        }
    }
    if (this->callback) {
        auto cb = std::move(this->callback);
        this->callback = nullptr;
        if (this->policy == IMMEDIATE) {
            cb(GTK_RESPONSE_DELETE_EVENT);
        } else {
            Util::execInUiThread([cb = std::move(cb)]() mutable { cb(GTK_RESPONSE_DELETE_EVENT); });
        }
    }
}

/**
 * Set window for messages without window
 */
void XojMsgBox::setDefaultWindow(GtkWindow* win) {
    Util::setErrorDialogHandler(+[](const std::string& msg) { XojMsgBox::showErrorToUser(nullptr, msg); });
    if (defaultWindow) {
        g_object_remove_weak_pointer(G_OBJECT(defaultWindow), reinterpret_cast<gpointer*>(&defaultWindow));
    }
    defaultWindow = win;
    if (defaultWindow) {
        // Avoid a dangling pointer once the main window is destroyed
        g_object_add_weak_pointer(G_OBJECT(defaultWindow), reinterpret_cast<gpointer*>(&defaultWindow));
    }
}

void XojMsgBox::showMarkupMessageToUser(GtkWindow* win, const std::string_view& markupTitle, const std::string& msg,
                                        GtkMessageType type) {
    if (win == nullptr) {
        win = defaultWindow;
    }

    GtkWidget* dialog = adw_message_dialog_new(win, nullptr, nullptr);
    auto* msgDialog = ADW_MESSAGE_DIALOG(dialog);

    adw_message_dialog_set_heading_use_markup(msgDialog, true);
    adw_message_dialog_set_heading(msgDialog, std::string(markupTitle).c_str());

    if (!msg.empty()) {
        adw_message_dialog_set_body(msgDialog, msg.c_str());
    }

    adw_message_dialog_add_response(msgDialog, "ok", _("OK"));
    adw_message_dialog_set_default_response(msgDialog, "ok");
    adw_message_dialog_set_close_response(msgDialog, "ok");

    // Reflect the message type: icon below the message + a style class that themes can hook on
    const char* icon = nullptr;
    const char* styleClass = nullptr;
    switch (type) {
        case GTK_MESSAGE_ERROR:
            icon = "dialog-error-symbolic";
            styleClass = "error";
            break;
        case GTK_MESSAGE_WARNING:
            icon = "dialog-warning-symbolic";
            styleClass = "warning";
            break;
        case GTK_MESSAGE_INFO:
            icon = "dialog-information-symbolic";
            break;
        default:
            break;
    }
    if (icon) {
        GtkWidget* image = gtk_image_new_from_icon_name(icon);
        gtk_image_set_pixel_size(GTK_IMAGE(image), 32);
        if (styleClass) {
            gtk_widget_add_css_class(image, styleClass);
        }
        adw_message_dialog_set_extra_child(msgDialog, image);
    }
    if (styleClass) {
        gtk_widget_add_css_class(dialog, styleClass);
    }

    xoj::popup::PopupWindowWrapper<XojMsgBox> popup(msgDialog);
    popup.show(win);
}

void XojMsgBox::showMessageToUser(GtkWindow* win, const std::string& title, const std::string& msg,
                                  GtkMessageType type) {
    auto escapedTitle = xoj::util::OwnedCString::assumeOwnership(g_markup_escape_text(title.c_str(), -1));
    showMarkupMessageToUser(win, escapedTitle.get(), msg, type);
}

void XojMsgBox::showMessageToUser(GtkWindow* win, const std::string& msg, GtkMessageType type) {
    showMessageToUser(win, msg, std::string(), type);
}

void XojMsgBox::showErrorToUser(GtkWindow* win, const std::string& msg) {
    showMessageToUser(win, msg, GTK_MESSAGE_ERROR);
    g_warning("%s", msg.c_str());
}

void XojMsgBox::askQuestion(GtkWindow* win, const std::string& maintext, const std::string& secondarytext,
                            const std::vector<Button>& buttons, xoj::util::move_only_function<void(int)> callback,
                            int defaultResponse) {

    auto formattedMsg = xoj::util::OwnedCString::assumeOwnership(g_markup_escape_text(maintext.c_str(), -1));
    askQuestionWithMarkup(win, std::string_view(formattedMsg), secondarytext, buttons, std::move(callback),
                          defaultResponse);
}

void XojMsgBox::askQuestionWithMarkup(GtkWindow* win, std::string_view maintext, const std::string& secondarytext,
                                      const std::vector<Button>& buttons,
                                      xoj::util::move_only_function<void(int)> callback, int defaultResponse) {
    if (win == nullptr) {
        win = defaultWindow;
    }

    GtkWidget* dialog = adw_message_dialog_new(win, nullptr, nullptr);
    auto* msgDialog = ADW_MESSAGE_DIALOG(dialog);

    adw_message_dialog_set_heading_use_markup(msgDialog, true);
    adw_message_dialog_set_heading(msgDialog, std::string(maintext).c_str());

    if (!secondarytext.empty()) {
        adw_message_dialog_set_body(msgDialog, secondarytext.c_str());
    }

    for (const auto& b: buttons) {
        std::string id = std::to_string(b.response);
        adw_message_dialog_add_response(msgDialog, id.c_str(), b.label.c_str());
        if (b.response == GTK_RESPONSE_CANCEL) {
            adw_message_dialog_set_close_response(msgDialog, id.c_str());
        }
        if (defaultResponse != GTK_RESPONSE_NONE && b.response == defaultResponse) {
            // Let Enter activate the (safe) default choice
            adw_message_dialog_set_default_response(msgDialog, id.c_str());
        }
    }

    xoj::popup::PopupWindowWrapper<XojMsgBox> popup(msgDialog, std::move(callback));
    popup.show(win);
}

namespace {
[[noreturn]] void showErrorAndQuitImpl(const char* body, bool useMarkup, int exitCode) {
    GtkWidget* dialog = adw_message_dialog_new(defaultWindow, _("Error"), nullptr);
    auto* msgDialog = ADW_MESSAGE_DIALOG(dialog);

    adw_message_dialog_set_body_use_markup(msgDialog, useMarkup);
    adw_message_dialog_set_body(msgDialog, body ? body : "");
    adw_message_dialog_add_response(msgDialog, "ok", _("OK"));
    adw_message_dialog_set_default_response(msgDialog, "ok");
    adw_message_dialog_set_close_response(msgDialog, "ok");

    // We use a hack to ensure the app does not exit until the user has read the error message and closed the popup
    bool done = false;

    xoj::popup::PopupWindowWrapper<XojMsgBox> popup(msgDialog, [&done](int) { done = true; }, XojMsgBox::IMMEDIATE);

    popup.show(defaultWindow);

    while (!done) {
        // Let the main loop run so the popup pops up and can be interacted with
        g_main_context_iteration(g_main_context_default(), true);
    }

    exit(exitCode);
}
}  // namespace

void XojMsgBox::showErrorAndQuit(const std::string& msg, int exitCode) {
    showErrorAndQuitImpl(msg.c_str(), false, exitCode);
}

void XojMsgBox::showMarkupErrorAndQuit(std::string_view markupMsg, int exitCode) {
    const std::string body(markupMsg);
    showErrorAndQuitImpl(body.c_str(), true, exitCode);
}

void XojMsgBox::showPluginMessage(const std::string& pluginName, const std::string& msg, bool error) {
    auto header = std::string("Xournal++ Plugin «") + pluginName + "»";
    auto escapedHeader = xoj::util::OwnedCString::assumeOwnership(g_markup_escape_text(header.c_str(), -1));
    header = (error ? std::string("<b>Error in </b>") : "") + escapedHeader.get();

    showMarkupMessageToUser(nullptr, header, msg, error ? GTK_MESSAGE_ERROR : GTK_MESSAGE_INFO);
}

void XojMsgBox::replaceFileQuestion(GtkWindow* win, fs::path file,
                                    xoj::util::move_only_function<void(const fs::path&)> writeTofile) {
    if (!fs::exists(file)) {
        writeTofile(file);
        return;
    }

    if (win == nullptr) {
        win = defaultWindow;
    }

    std::string heading =
            FS(_F("The file {1} already exists! Do you want to replace it?") % file.filename().u8string());
    GtkWidget* dialog = adw_message_dialog_new(win, heading.c_str(), nullptr);
    auto* msgDialog = ADW_MESSAGE_DIALOG(dialog);

    adw_message_dialog_add_response(msgDialog, "cancel", _("Select another name"));
    adw_message_dialog_add_response(msgDialog, "ok", _("Replace"));
    adw_message_dialog_set_response_appearance(msgDialog, "ok", ADW_RESPONSE_DESTRUCTIVE);
    adw_message_dialog_set_close_response(msgDialog, "cancel");

    xoj::popup::PopupWindowWrapper<XojMsgBox> popup(
            msgDialog, [overwrite = std::move(writeTofile), file = std::move(file)](int response) mutable {
                if (response == GTK_RESPONSE_OK) {
                    overwrite(file);
                }
            });
    popup.show(win);
}

constexpr auto* XOJ_HELP = "https://xournalpp.github.io/community/help/";

void XojMsgBox::showHelp(GtkWindow* win) { openURL(win, XOJ_HELP); }

XojMsgBox::UriTrust XojMsgBox::classifyURI(std::string_view uri) {
    // g_uri_peek_scheme() needs a NUL-terminated string and returns the lower-cased scheme (nullptr if none/invalid)
    const std::string str(uri);
    const char* scheme = g_uri_peek_scheme(str.c_str());  // static string: not to be freed
    if (scheme) {
        const std::string_view sv(scheme);
        if (sv == "http" || sv == "https" || sv == "mailto") {
            return UriTrust::SAFE;
        }
    }
    return UriTrust::NEEDS_CONFIRMATION;
}

void XojMsgBox::openURL(GtkWindow* win, const char* url) {
    if (!url) {
        return;
    }
    if (classifyURI(url) == UriTrust::SAFE) {
        openTrustedURL(win, url);
        return;
    }

    if (win == nullptr) {
        win = defaultWindow;
    }
    // The dialog may outlive win: only keep a weak reference
    auto* winRef = new GWeakRef;
    g_weak_ref_init(winRef, win);
    enum { CANCEL = GTK_RESPONSE_CANCEL, OPEN = GTK_RESPONSE_OK };
    askQuestion(
            win, _("Open this link?"),
            FS(_F("This link is not a web address. Opening it may launch another application or access local files:"
                  "\n\n{1}") %
               url),
            {{_("Cancel"), CANCEL}, {_("Open"), OPEN}},
            [winRef, url = std::string(url)](int response) {
                xoj::util::GObjectSPtr<GtkWindow> parent(static_cast<GtkWindow*>(g_weak_ref_get(winRef)),
                                                         xoj::util::adopt);
                g_weak_ref_clear(winRef);
                delete winRef;
                if (response == OPEN) {
                    openTrustedURL(parent.get(), url.c_str());
                }
            },
            CANCEL);
}

void XojMsgBox::openTrustedURL(GtkWindow* win, const char* url) {
#ifdef _WIN32
    // gvfs is not in MSYS repositories, so we can't use GtkUriLauncher reliably on all MSYS setups.
    // Instead, we use the native API.
    // Callers must have checked the URL (see openURL)
    ShellExecute(nullptr, "open", url, nullptr, nullptr, SW_SHOW);
#else
    if (win == nullptr) {
        win = defaultWindow;
    }

    struct LaunchData {
        GWeakRef winRef;
        std::string url;
        LaunchData(GtkWindow* w, const char* u): url(u ? u : "") { g_weak_ref_init(&winRef, w); }
        ~LaunchData() { g_weak_ref_clear(&winRef); }
    };

    xoj::util::GObjectSPtr<GtkUriLauncher> launcher(gtk_uri_launcher_new(url), xoj::util::adopt);
    auto* data = new LaunchData(win, url);
    gtk_uri_launcher_launch(
            launcher.get(), win, nullptr,
            +[](GObject* source, GAsyncResult* res, gpointer userData) {
                std::unique_ptr<LaunchData> data(static_cast<LaunchData*>(userData));
                GError* error = nullptr;
                if (!gtk_uri_launcher_launch_finish(GTK_URI_LAUNCHER(source), res, &error)) {
                    if (error) {
                        if (!g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED)) {
                            xoj::util::GObjectSPtr<GtkWindow> parent(
                                    static_cast<GtkWindow*>(g_weak_ref_get(&data->winRef)), xoj::util::adopt);
                            std::string msg = FS(_F("Unable to open the link: {1}\n{2}") % data->url % error->message);
                            XojMsgBox::showErrorToUser(parent.get(), msg);
                        }
                        g_error_free(error);
                    }
                }
            },
            data);
#endif
}
