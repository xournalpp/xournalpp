#include "ExtEdLatexDialog.h"

#include <fstream>  // for ofstream
#include <system_error>

#include <gio/gio.h>      // for g_subprocess*
#include <glib-object.h>  // for g_object_unref, g_clear_object
#include <glib.h>
#include <gtk/gtk.h>  // for gtk_widget_set_sensitive

#include "control/Control.h"
#include "control/LatexController.h"
#include "control/settings/LatexSettings.h"
#include "gui/Builder.h"
#include "gui/GladeSearchpath.h"
#include "util/PathUtil.h"         // for readString
#include "util/XojMsgBox.h"        // for XojMsgBox
#include "util/i18n.h"             // for FS, _, _F, N_
#include "util/raii/GLibGuards.h"  // for GErrorGuard, GStrvGuard

#include "AbstractLatexDialog.h"

namespace {
struct EditorWaitState {
    xoj::util::AliveToken alive;
    ExtEdLatexDialog* self;
    xoj::util::GObjectSPtr<GSubprocess> process;
};
}  // namespace

constexpr auto UI_FILE_NAME = "extEdTexDialog.ui";
constexpr auto UI_DIALOG_ID = "extEdTexDialog";

ExtEdLatexDialog::ExtEdLatexDialog(GladeSearchpath* gladeSearchPath, std::unique_ptr<LatexController> ctrl):
        AbstractLatexDialog(std::move(ctrl)) {
    Builder builder(gladeSearchPath, UI_FILE_NAME);
    window.reset(GTK_WINDOW(builder.get(UI_DIALOG_ID)));
    populateStandardWidgetsFromBuilder(builder);
    btContEdit = GTK_BUTTON(builder.get("btContEdit"));
    editorRow = ADW_ACTION_ROW(builder.get("extEditorRow"));
    connectStandardSignals();

    tempf = texCtrl->texTmpDir / "edit.";

    // Append file extension.
    tempf += texCtrl->settings.temporaryFileExt;

    // Write initial content
    std::ofstream os{tempf};
    if (!texCtrl->initialTex.empty()) {
        os << texCtrl->initialTex;
    } else {
        os << texCtrl->settings.defaultText;
    }
    os.close();

    g_signal_connect(getWindow(), "show", G_CALLBACK(+[](GtkWidget*, gpointer d) {
                         auto self = static_cast<ExtEdLatexDialog*>(d);
                         if (!self->texCtrl->temporaryRender) {
                             // Trigger an asynchronous compilation if we are not using a preexisting TexImage
                             // Keep this after popup.show() so that if an error message is to be displayed (e.g.
                             // missing Tex executable), it'll appear on top of the LatexDialog.
                             LatexController::handleTexChanged(self->texCtrl.get());
                         }

                         self->openEditor();
                     }),
                     this);
    g_signal_connect(btContEdit, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
                         auto* self = static_cast<ExtEdLatexDialog*>(d);
                         self->openEditor();
                     }),
                     this);
}

ExtEdLatexDialog::~ExtEdLatexDialog() {
    aliveFlag.invalidate();
    if (editorCancellable) {
        g_cancellable_cancel(editorCancellable.get());
        editorCancellable.reset();
    }
    try {
        std::error_code ec;
        fs::remove(tempf, ec);
    } catch (const std::system_error& e) {
        g_warning("Failed to remove LaTeX edit file: %s", e.what());
    }
};

std::vector<std::string> ExtEdLatexDialog::buildEditorArgv(const std::string& editorCmd, const fs::path& filePath,
                                                           std::string& errorMsg) {
    xoj::util::GErrorGuard err{};
    xoj::util::GStrvGuard parsedArgv{};
    gint argc = 0;

    if (!g_shell_parse_argv(editorCmd.c_str(), &argc, xoj::util::out_ptr(parsedArgv), xoj::util::out_ptr(err))) {
        errorMsg = err ? err->message : _("Unknown error");
        return {};
    }

    std::vector<std::string> result;
    if (parsedArgv) {
        result.reserve(static_cast<size_t>(argc) + 1);
        for (gint i = 0; i < argc && parsedArgv.get()[i] != nullptr; ++i) {
            result.emplace_back(parsedArgv.get()[i]);
        }
    }
    if (result.empty()) {
        errorMsg = _("Empty editor command");
        return {};
    }

    result.emplace_back(Util::GFilename(filePath).c_str());
    return result;
}

void ExtEdLatexDialog::setCompilationStatus(bool isTexValid, bool isCompilationDone,
                                            const std::string& compilationOutput) {
    if (texCtrl->settings.externalEditorAutoConfirm && !editorCancellable && isTexValid && isCompilationDone) {
        texCtrl->insertTexImage();
        gtk_window_close(getWindow());
        return;
    }

    AbstractLatexDialog::setCompilationStatus(isTexValid, isCompilationDone, compilationOutput);
};

void ExtEdLatexDialog::openEditor() {
    if (editorCancellable) {
        return;
    }

    std::string editorCmd = texCtrl->settings.externalEditorCmd;
    if (editorCmd.empty()) {
        auto maybeEditor = g_getenv("EDITOR");
        if (!maybeEditor) {
            XojMsgBox::showErrorToUser(
                    getWindow(),
                    "No external editor configured and no $EDITOR environment variable set. Please configure an "
                    "external editor command or disable the external editor functionality to use a built-in one.");
            return;
        }
        editorCmd = maybeEditor;
    }

    std::string parseError;
    std::vector<std::string> argvStrings = buildEditorArgv(editorCmd, tempf, parseError);
    if (argvStrings.empty()) {
        XojMsgBox::showErrorToUser(getWindow(), FS(_F("Failed to parse external editor command: {1}") % parseError));
        return;
    }

    std::vector<const char*> cArgv;
    cArgv.reserve(argvStrings.size() + 1);
    for (const auto& arg: argvStrings) {
        cArgv.push_back(arg.c_str());
    }
    cArgv.push_back(nullptr);

    xoj::util::GObjectSPtr<GSubprocessLauncher> launcher(g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_NONE),
                                                         xoj::util::adopt);

    Color textColor = texCtrl->control->getToolHandler()->getTool(TOOL_LATEX).getColor();
    std::string colorStr = Util::rgb_to_hex_string(textColor).substr(1);

    g_subprocess_launcher_setenv(launcher.get(), "XPP_TEXT_COLOR", colorStr.c_str(), TRUE);

    xoj::util::GErrorGuard err{};
    xoj::util::GObjectSPtr<GSubprocess> process(
            g_subprocess_launcher_spawnv(launcher.get(), cArgv.data(), xoj::util::out_ptr(err)), xoj::util::adopt);

    if (err) {
        XojMsgBox::showErrorToUser(getWindow(), FS(_F("Could not spawn editor: {1}") % err->message));
        return;
    }

    setEditorRunning(true);

    editorCancellable.reset(g_cancellable_new(), xoj::util::adopt);
    auto* waitState = new EditorWaitState{aliveFlag.token(), this, process};
    g_subprocess_wait_async(process.get(), editorCancellable.get(),
                            reinterpret_cast<GAsyncReadyCallback>(editorWaitCallback), waitState);
}

void ExtEdLatexDialog::setEditorRunning(bool running) {
    gtk_widget_set_sensitive(GTK_WIDGET(btContEdit), !running);
    adw_action_row_set_subtitle(editorRow, running ? _("Close the editor to update the preview") :
                                                     _("Editor closed. Open it again to keep editing"));
}

void ExtEdLatexDialog::editorWaitCallback(GObject* processObj, GAsyncResult* res, gpointer data) {
    std::unique_ptr<EditorWaitState> state(static_cast<EditorWaitState*>(data));
    auto* process = G_SUBPROCESS(processObj);

    xoj::util::GErrorGuard err;
    const bool finished = g_subprocess_wait_finish(process, res, xoj::util::out_ptr(err));
    if (!state->alive) {
        // The dialog has already been destroyed. If wait was cancelled, signal the editor to exit; never touch self.
        if (!finished && err && g_error_matches(err.get(), G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
#ifdef G_OS_UNIX
            g_subprocess_send_signal(process, SIGTERM);
#else
            g_subprocess_force_exit(process);
#endif
        }
        return;
    }

    auto* self = state->self;
    self->editorCancellable.reset();
    self->setEditorRunning(false);

    if (!finished) {
        if (!err || !g_error_matches(err.get(), G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
            XojMsgBox::showErrorToUser(self->getWindow(), FS(_F("Could not wait for editor: {1}") %
                                                             (err ? err->message : _("Unknown error"))));
        }
        return;
    }

    auto status = g_subprocess_get_status(process);
    if (status != 0) {
        XojMsgBox::showErrorToUser(self->getWindow(), FS(_F("Editor exited with bad status {1}") % status));
        return;
    }

    auto content = self->getBufferContents();

    self->texCtrl->triggerImageUpdate(content);
}

std::string ExtEdLatexDialog::getBufferContents() {
    auto content = Util::readString(tempf);
    if (!content) {
        return std::string();
    }

    // Remove a possible trailing newline
    if (!content->empty() && content->back() == '\n') {
        content->pop_back();
    }

    return *content;
}
