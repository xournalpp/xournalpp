/*
 * Xournal++
 *
 * The main application
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2
 */

#include <iostream>
#include <memory>
#include <regex>
#include <sstream>
#include <string>

#include <adwaita.h>
#include <gio/gio.h>
#include <gtk/gtk.h>

#ifdef _WIN32
// clang-format off
#include <windows.h>
#include <shellapi.h>
// clang-format on
#endif

#include "util/PathUtil.h"
#include "util/VersionInfo.h"
#include "util/XojMsgBox.h"
#include "util/glib_casts.h"
#include "util/i18n.h"
#include "util/raii/CStringWrapper.h"
#include "util/raii/GObjectSPtr.h"

#include "config.h"
#include "filesystem.h"

static constexpr const char* UI_RESOURCE = "/org/xournalpp/wrapper/ui/crashDialog.ui";

// See CrashHandler::emergencySave()
static constexpr const char* EMERGENCY_SAVE_MSG_REGEX = "Successfully saved document to \"(.*)\"";

static auto escape(const std::string& str) {
    return xoj::util::OwnedCString::assumeOwnership(g_uri_escape_string(str.c_str(), nullptr, true));
}

/// Create a URL which opens a crash report on github, pre-filled with the data we can get
static std::string makeCrashReportURL() {
    // See .github/ISSUE_TEMPLATE/crash_report.yml for the keywords (id)
    std::stringstream str;
    str.imbue(std::locale::classic());

    str << PROJECT_CRASHREPORT;
    str << "&os=" << escape(xoj::util::getOsInfo()).get();

#ifdef __linux__
    auto getEnvTruncated = [](const char* var) {
        if (auto* value = std::getenv(var); value) {
            auto d = std::string(value);
            if (d.length() > 20) {
                // No control over the environment variable: limit the length
                d.resize(20);
            }
            return d;
        } else {
            return std::string("unknown");
        }
    };
    str << "&desktop=" << escape(getEnvTruncated("DESKTOP_SESSION") + " " + getEnvTruncated("XDG_SESSION_TYPE")).get();
    const char* backend = xoj::util::getGdkBackend();
    str << "&displayserver=" << escape(backend ? backend : "unknown").get();
#endif

    str << "&version=" << escape(xoj::util::getXournalppVersion()).get();
    str << "&gtk=" << gtk_get_major_version() << "." << gtk_get_minor_version() << "." << gtk_get_micro_version();

    return str.str();
}

static void activate(GtkApplication* app, std::string* str) {
    // The builder finds these through the type system, which only knows them once they were used
    g_type_ensure(ADW_TYPE_APPLICATION_WINDOW);
    g_type_ensure(ADW_TYPE_TOOLBAR_VIEW);
    g_type_ensure(ADW_TYPE_HEADER_BAR);
    g_type_ensure(ADW_TYPE_WINDOW_TITLE);
    g_type_ensure(ADW_TYPE_CLAMP);
    g_type_ensure(ADW_TYPE_PREFERENCES_GROUP);
    g_type_ensure(ADW_TYPE_ACTION_ROW);

    xoj::util::GObjectSPtr<GtkBuilder> builder(gtk_builder_new_from_resource(UI_RESOURCE), xoj::util::adopt);
    auto* window = GTK_WIDGET(gtk_builder_get_object(builder.get(), "crashDialog"));
    gtk_application_add_window(app, GTK_WINDOW(window));
    auto* view = GTK_TEXT_VIEW(gtk_builder_get_object(builder.get(), "textViewLog"));
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(view), str->data(), -1);

    // The first thing a user wants to know after a crash: is my work gone?
    auto* row = ADW_ACTION_ROW(gtk_builder_get_object(builder.get(), "rowSaved"));
    auto* icon = GTK_WIDGET(gtk_builder_get_object(builder.get(), "iconSaved"));
    auto* copyPathBtn = GTK_WIDGET(gtk_builder_get_object(builder.get(), "copyPathBtn"));
    auto* showFolderBtn = GTK_WIDGET(gtk_builder_get_object(builder.get(), "showFolderBtn"));
    std::smatch res;
    std::regex_search(*str, res, std::regex(EMERGENCY_SAVE_MSG_REGEX));
    if (res.empty()) {
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), _("Your document could not be saved"));
        adw_action_row_set_subtitle(row, _("No emergency copy was written. The log below may tell why."));
        gtk_image_set_from_icon_name(GTK_IMAGE(icon), "dialog-error-symbolic");
        gtk_widget_add_css_class(icon, "error");
        gtk_widget_set_visible(copyPathBtn, false);
        gtk_widget_set_visible(showFolderBtn, false);
    } else {
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), _("Your document was saved"));
        adw_action_row_set_subtitle(row, res[1].str().c_str());
        gtk_widget_add_css_class(icon, "success");

        g_signal_connect_data(copyPathBtn, "clicked", G_CALLBACK(+[](GtkButton* btn, gpointer path) {
                                  gdk_clipboard_set_text(gtk_widget_get_clipboard(GTK_WIDGET(btn)),
                                                         static_cast<std::string*>(path)->c_str());
                              }),
                              new std::string(res[1].str()), xoj::util::closure_notify_cb<std::string>,
                              GConnectFlags(0));
        g_signal_connect_data(
                showFolderBtn, "clicked", G_CALLBACK(+[](GtkButton* btn, gpointer path) {
                    // Show the folder; the file manager of the system decides how
                    auto folder = fs::path(static_cast<std::string*>(path)->c_str()).parent_path();
                    if (auto uri = Util::toUri(folder); uri) {
                        XojMsgBox::openTrustedURL(GTK_WINDOW(gtk_widget_get_root(GTK_WIDGET(btn))), uri->c_str());
                    }
                }),
                new std::string(res[1].str()), xoj::util::closure_notify_cb<std::string>, GConnectFlags(0));
    }

    g_signal_connect_data(gtk_builder_get_object(builder.get(), "copyLogBtn"), "clicked",
                          G_CALLBACK(+[](GtkButton* btn, gpointer log) {
                              gdk_clipboard_set_text(gtk_widget_get_clipboard(GTK_WIDGET(btn)),
                                                     static_cast<std::string*>(log)->c_str());
                          }),
                          new std::string(*str), xoj::util::closure_notify_cb<std::string>, GConnectFlags(0));
    g_signal_connect_object(gtk_builder_get_object(builder.get(), "reportBtn"), "clicked",
                            G_CALLBACK(+[](GtkButton* btn, gpointer w) {
                                XojMsgBox::openURL(GTK_WINDOW(w), makeCrashReportURL().c_str());
                            }),
                            window, GConnectFlags(0));
    gtk_window_present(GTK_WINDOW(window));
    gtk_window_set_focus(GTK_WINDOW(window), GTK_WIDGET(gtk_builder_get_object(builder.get(), "reportBtn")));
}

auto main(int argc, char* argv[]) -> int {
    GError* err = nullptr;
    std::stringstream errorlog;
    errorlog.imbue(std::locale::classic());

    auto p = [&]() {
        static constexpr auto FLAGS = GSubprocessFlags(G_SUBPROCESS_FLAGS_STDOUT_PIPE
#ifdef _WIN32  // On Windows, STDERR_MERGE does not work. See https://gitlab.gnome.org/GNOME/glib/-/issues/3723
                                                       | G_SUBPROCESS_FLAGS_STDERR_PIPE
#else
                                                       | G_SUBPROCESS_FLAGS_STDERR_MERGE
#endif
        );

        std::vector<const char*> subargv;

        const std::u8string path = (Util::getExePath() / "xournalpp").u8string();
        subargv.emplace_back(char_cast(path.c_str()));  // Data is owned by `path` - Do not delete it
        errorlog << "Executing \"" << char_cast(path);

#ifdef _WIN32
        std::vector<std::string> utf8_args;

        LPWSTR* szArglist;
        int nArgs;
        szArglist = CommandLineToArgvW(GetCommandLineW(), &nArgs);

        if (szArglist != nullptr) {
            // Start from 1 to skip program name
            for (int i = 1; i < nArgs; i++) {
                // Calculate required buffer size for UTF-8
                int size_needed = WideCharToMultiByte(CP_UTF8, 0, szArglist[i], -1, nullptr, 0, nullptr, nullptr);
                if (size_needed > 0) {
                    std::string utf8_arg(size_needed - 1, 0);  // -1 to exclude null terminator
                    WideCharToMultiByte(CP_UTF8, 0, szArglist[i], -1, &utf8_arg[0], size_needed, nullptr, nullptr);
                    utf8_args.push_back(std::move(utf8_arg));
                }
            }
            LocalFree(szArglist);

            // Add UTF-8 encoded arguments
            for (const auto& arg: utf8_args) {
                subargv.emplace_back(arg.c_str());
                errorlog << " " << arg;
            }
        } else {
            // Fallback to original argv if CommandLineToArgvW fails
            for (int i = 1; i < argc; i++) {
                subargv.emplace_back(argv[i]);
                errorlog << " " << argv[i];
            }
        }
#else
        for (int i = 1; i < argc; i++) {
            subargv.emplace_back(argv[i]);
            errorlog << " " << argv[i];
        }
#endif
        subargv.emplace_back(nullptr);
        errorlog << "\"" << std::endl;

        xoj::util::GObjectSPtr<GSubprocessLauncher> launcher(g_subprocess_launcher_new(FLAGS), xoj::util::adopt);
        g_subprocess_launcher_set_environ(launcher.get(), nullptr);  // Copies the host's environment
        g_subprocess_launcher_setenv(launcher.get(), "G_MESSAGES_DEBUG", G_LOG_DOMAIN, false);  // Print xopp debug

        return xoj::util::GObjectSPtr<GSubprocess>(g_subprocess_launcher_spawnv(launcher.get(), subargv.data(), &err),
                                                   xoj::util::adopt);
    }();

    int exitstatus = -1;

    if (err) {
        printf("Failed to start\n");
        errorlog << "Failed to start: " << err->message << std::endl;
        g_error_free(err);
        err = nullptr;
    } else {
        GBytes* rawStdout = nullptr;
#ifdef _WIN32  // On Windows, STDERR_MERGE does not work. See https://gitlab.gnome.org/GNOME/glib/-/issues/3723
        GBytes* rawStderr = nullptr;
#endif

        std::cout << "Xournal++ started with PID: " << g_subprocess_get_identifier(p.get()) << std::endl;
        errorlog << "Xournal++ started with PID: " << g_subprocess_get_identifier(p.get()) << std::endl;

        g_subprocess_communicate(p.get(), nullptr, nullptr, &rawStdout,
#ifdef _WIN32  // On Windows, STDERR_MERGE does not work. See https://gitlab.gnome.org/GNOME/glib/-/issues/3723
                                 &rawStderr,
#else
                                 nullptr,
#endif
                                 &err);

        std::unique_ptr<GBytes, decltype(&g_bytes_unref)> stdoutBytes(rawStdout, g_bytes_unref);
#ifdef _WIN32
        std::unique_ptr<GBytes, decltype(&g_bytes_unref)> stderrBytes(rawStderr, g_bytes_unref);
#endif

        if (g_subprocess_get_if_exited(p.get())) {
            exitstatus = g_subprocess_get_exit_status(p.get());
            if (exitstatus == 0) [[likely]] {
                std::cout << "Execution completed normally" << std::endl;
                return 0;
            } else {
                std::cout << "Exited with error status: " << exitstatus << std::endl;
                errorlog << "Exited with error status: " << exitstatus << std::endl;
            }
        }
        if (g_subprocess_get_if_signaled(p.get())) {
            auto sig = g_subprocess_get_term_sig(p.get());
            std::cout << "Crashed with signal: " << sig << std::endl;
            errorlog << "Crashed with signal: " << sig << std::endl;
        }

        if (err) {
            errorlog << "    Error: " << err->message << std::endl;
            g_error_free(err);
            err = nullptr;
        }

        time_t lt = time(nullptr);
        errorlog << "    Date: " << ctime(&lt) << std::endl;

        errorlog << xoj::util::getVersionInfo();
        errorlog << "  (The GDK backend is probably printed out below)\n";

        auto bytesToValidUtf8 = [](GBytes* bytes) -> std::string {
            if (!bytes) {
                return {};
            }
            gsize size = 0;
            const char* raw = static_cast<const char*>(g_bytes_get_data(bytes, &size));
            if (!raw || size == 0) {
                return {};
            }
            auto valid = xoj::util::OwnedCString::assumeOwnership(g_utf8_make_valid(raw, static_cast<gssize>(size)));
            return valid ? std::string(valid.get()) : std::string{};
        };

        errorlog << "\n*** Output: ***\n\n" << bytesToValidUtf8(stdoutBytes.get());

#ifdef _WIN32
        errorlog << "\n\n*** Cerr: ***\n\n" << bytesToValidUtf8(stderrBytes.get());
#endif
    }

    GtkApplication* app =
            GTK_APPLICATION(adw_application_new("com.github.xournalpp.xournalpp", G_APPLICATION_NON_UNIQUE));
    g_signal_connect_data(app, "activate", xoj::util::wrap_for_g_callback_v<activate>, new std::string(errorlog.str()),
                          xoj::util::closure_notify_cb<std::string>, GConnectFlags(0));

    g_application_run(G_APPLICATION(app), 0, nullptr);
    g_object_unref(app);

    return exitstatus;
}
