#include "XojOpenDlg.h"

#include <memory>
#include <utility>

#include <gio/gio.h>

#include "control/settings/Settings.h"  // for Settings
#include "util/PathUtil.h"              // for fromGFile, toGFile
#include "util/XojMsgBox.h"             // for XojMsgBox
#include "util/i18n.h"                  // for _
#include "util/raii/GLibGuards.h"       // for GErrorGuard
#include "util/raii/GObjectSPtr.h"      // for GObjectSPtr

#include "FileChooserFiltersHelper.h"

namespace {

void setInitialFolderToLastOpenPath(GtkFileDialog* dialog, Settings* settings) {
    xoj::util::GObjectSPtr<GFile> currentFolder;
    if (settings && !settings->getLastOpenPath().empty()) {
        currentFolder = Util::toGFile(settings->getLastOpenPath());
    } else {
        currentFolder.reset(g_file_new_for_path(g_get_home_dir()), xoj::util::adopt);
    }
    gtk_file_dialog_set_initial_folder(dialog, currentFolder.get());
}

void attachFilters(GtkFileDialog* dialog, GListStore* filters) {
    if (g_list_model_get_n_items(G_LIST_MODEL(filters)) > 0) {
        gtk_file_dialog_set_filters(dialog, G_LIST_MODEL(filters));
        xoj::util::GObjectSPtr<GtkFileFilter> defaultFilter(
                GTK_FILE_FILTER(g_list_model_get_item(G_LIST_MODEL(filters), 0)), xoj::util::adopt);
        gtk_file_dialog_set_default_filter(dialog, defaultFilter.get());
    }
}

template <class... Args>
std::function<void(fs::path, Args...)> addSetLastOpenPathToCallback(std::function<void(fs::path, Args...)> callback,
                                                                    Settings* settings) {
    return [cb = std::move(callback), settings](fs::path path, Args... args) {
        if (settings && !path.empty()) {
            settings->setLastOpenPath(path.parent_path());
        }
        cb(std::move(path), std::forward<Args>(args)...);
    };
}

struct OpenCallbackData {
    OpenCallbackData(std::function<void(fs::path, bool)> callback, GtkWindow* parent, bool askAttach):
            callback(std::move(callback)), cancellable(g_cancellable_new(), xoj::util::adopt), askAttach(askAttach) {
        g_weak_ref_init(&parentRef, parent);
        if (parent) {
            destroyHandlerId = g_signal_connect(parent, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer data) {
                                                    auto* self = static_cast<OpenCallbackData*>(data);
                                                    self->destroyHandlerId = 0;
                                                    if (self->cancellable) {
                                                        g_cancellable_cancel(self->cancellable.get());
                                                    }
                                                }),
                                                this);
        }
    }
    OpenCallbackData(const OpenCallbackData&) = delete;
    OpenCallbackData& operator=(const OpenCallbackData&) = delete;
    ~OpenCallbackData() {
        if (destroyHandlerId != 0) {
            xoj::util::GObjectSPtr<GtkWindow> parent(static_cast<GtkWindow*>(g_weak_ref_get(&parentRef)),
                                                     xoj::util::adopt);
            if (parent && g_signal_handler_is_connected(parent.get(), destroyHandlerId)) {
                g_signal_handler_disconnect(parent.get(), destroyHandlerId);
            }
            destroyHandlerId = 0;
        }
        g_weak_ref_clear(&parentRef);
    }

    std::function<void(fs::path, bool)> callback;
    /// The parent may be destroyed while the (asynchronous) file chooser is open
    GWeakRef parentRef{};
    xoj::util::GObjectSPtr<GCancellable> cancellable;
    gulong destroyHandlerId = 0;
    bool askAttach = false;
};

void handleSelectedPath(std::unique_ptr<OpenCallbackData> cbData, fs::path path) {
    if (cbData->askAttach) {
        enum { NO_ATTACH = 0, ATTACH = 1 };
        std::vector<XojMsgBox::Button> buttons = {
                {_("Do not attach"), NO_ATTACH},
                {_("Attach"), ATTACH},
        };
        // Null if the parent window got destroyed in the meantime: XojMsgBox then falls back to its default window
        xoj::util::GObjectSPtr<GtkWindow> parent(static_cast<GtkWindow*>(g_weak_ref_get(&cbData->parentRef)),
                                                 xoj::util::adopt);
        XojMsgBox::askQuestion(
                parent.get(), _("Attach file to the journal?"),
                _("Attaching copies the file into the journal so it remains available even if the original file is "
                  "moved or deleted."),
                buttons, [cb = std::move(cbData->callback), p = std::move(path)](int response) mutable {
                    cb(std::move(p), response == ATTACH);
                });
    } else {
        cbData->callback(std::move(path), false);
    }
}

void onOpenFileFinish(GObject* source, GAsyncResult* result, gpointer userData) {
    std::unique_ptr<OpenCallbackData> cbData(static_cast<OpenCallbackData*>(userData));
    xoj::util::GErrorGuard err{};
    xoj::util::GObjectSPtr<GFile> file(
            gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, xoj::util::out_ptr(err)), xoj::util::adopt);
    if (!file) {
        if (err && !g_error_matches(err.get(), GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
            !g_error_matches(err.get(), G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
            g_warning("Open file dialog error: %s", err->message);
        }
        return;
    }
    handleSelectedPath(std::move(cbData), Util::fromGFile(file.get()));
}

void onSelectFolderFinish(GObject* source, GAsyncResult* result, gpointer userData) {
    std::unique_ptr<OpenCallbackData> cbData(static_cast<OpenCallbackData*>(userData));
    xoj::util::GErrorGuard err{};
    xoj::util::GObjectSPtr<GFile> folder(
            gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(source), result, xoj::util::out_ptr(err)),
            xoj::util::adopt);
    if (!folder) {
        if (err && !g_error_matches(err.get(), GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
            !g_error_matches(err.get(), G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
            g_warning("Select folder dialog error: %s", err->message);
        }
        return;
    }
    cbData->callback(Util::fromGFile(folder.get()), false);
}

xoj::util::GObjectSPtr<GtkFileDialog> makeFileDialog(const char* title, const char* acceptLabel) {
    xoj::util::GObjectSPtr<GtkFileDialog> dialog(gtk_file_dialog_new(), xoj::util::adopt);
    gtk_file_dialog_set_title(dialog.get(), title);
    gtk_file_dialog_set_modal(dialog.get(), true);
    if (acceptLabel) {
        gtk_file_dialog_set_accept_label(dialog.get(), acceptLabel);
    }
    return dialog;
}

GtkWindow* realizedParentOrNull(GtkWindow* parent) {
    return (parent && gtk_widget_get_realized(GTK_WIDGET(parent))) ? parent : nullptr;
}

}  // namespace

void xoj::OpenDlg::showOpenTemplateDialog(GtkWindow* parent, Settings* settings,
                                          std::function<void(fs::path)> callback) {
    auto dialog = makeFileDialog(_("Open template file"), _("_Open"));
    xoj::util::GObjectSPtr<GListStore> filters(g_list_store_new(GTK_TYPE_FILE_FILTER), xoj::util::adopt);
    xoj::addFilterXopt(filters.get());
    xoj::addFilterAllFiles(filters.get());
    attachFilters(dialog.get(), filters.get());
    setInitialFolderToLastOpenPath(dialog.get(), settings);

    auto wrapped = addSetLastOpenPathToCallback(std::move(callback), settings);
    auto* cbData =
            new OpenCallbackData{[cb = std::move(wrapped)](fs::path p, bool) { cb(std::move(p)); }, parent, false};
    gtk_file_dialog_open(dialog.get(), realizedParentOrNull(parent), cbData->cancellable.get(), onOpenFileFinish,
                         cbData);
}

void xoj::OpenDlg::showOpenFileDialog(GtkWindow* parent, Settings* settings, std::function<void(fs::path)> callback) {
    auto dialog = makeFileDialog(_("Open file"), _("_Open"));
    xoj::util::GObjectSPtr<GListStore> filters(g_list_store_new(GTK_TYPE_FILE_FILTER), xoj::util::adopt);
    xoj::addFilterSupported(filters.get());
    xoj::addFilterXoj(filters.get());
    xoj::addFilterXopt(filters.get());
    xoj::addFilterXopp(filters.get());
    xoj::addFilterPdf(filters.get());
    xoj::addFilterAllFiles(filters.get());
    attachFilters(dialog.get(), filters.get());
    setInitialFolderToLastOpenPath(dialog.get(), settings);

    auto wrapped = addSetLastOpenPathToCallback(std::move(callback), settings);
    auto* cbData =
            new OpenCallbackData{[cb = std::move(wrapped)](fs::path p, bool) { cb(std::move(p)); }, parent, false};
    gtk_file_dialog_open(dialog.get(), realizedParentOrNull(parent), cbData->cancellable.get(), onOpenFileFinish,
                         cbData);
}

void xoj::OpenDlg::showAnnotatePdfDialog(GtkWindow* parent, Settings* settings,
                                         std::function<void(fs::path, bool)> callback) {
    auto dialog = makeFileDialog(_("Annotate Pdf file"), _("_Open"));
    xoj::util::GObjectSPtr<GListStore> filters(g_list_store_new(GTK_TYPE_FILE_FILTER), xoj::util::adopt);
    xoj::addFilterPdf(filters.get());
    xoj::addFilterAllFiles(filters.get());
    attachFilters(dialog.get(), filters.get());
    setInitialFolderToLastOpenPath(dialog.get(), settings);

    auto wrapped = addSetLastOpenPathToCallback(std::move(callback), settings);
    auto* cbData = new OpenCallbackData{std::move(wrapped), parent, true};
    gtk_file_dialog_open(dialog.get(), realizedParentOrNull(parent), cbData->cancellable.get(), onOpenFileFinish,
                         cbData);
}

void xoj::OpenDlg::showOpenImageDialog(GtkWindow* parent, Settings* settings, bool addAttachQuestion,
                                       std::function<void(fs::path, bool)> callback) {
    auto dialog = makeFileDialog(_("Choose image file"), _("_Open"));
    xoj::util::GObjectSPtr<GListStore> filters(g_list_store_new(GTK_TYPE_FILE_FILTER), xoj::util::adopt);
    xoj::addFilterImages(filters.get());
    xoj::addFilterAllFiles(filters.get());
    attachFilters(dialog.get(), filters.get());

    if (settings && !settings->getLastImagePath().empty()) {
        gtk_file_dialog_set_initial_folder(dialog.get(), Util::toGFile(settings->getLastImagePath()).get());
    }

    auto wrapped = [cb = std::move(callback), settings](fs::path p, bool attach) {
        if (settings) {
            if (auto folder = p.parent_path(); !folder.empty()) {
                settings->setLastImagePath(folder);
            }
        }
        cb(std::move(p), attach);
    };
    auto* cbData = new OpenCallbackData{std::move(wrapped), parent, addAttachQuestion};
    gtk_file_dialog_open(dialog.get(), realizedParentOrNull(parent), cbData->cancellable.get(), onOpenFileFinish,
                         cbData);
}

void xoj::OpenDlg::showMultiFormatDialog(GtkWindow* parent, std::vector<std::string> formats,
                                         std::function<void(fs::path)> callback) {
    auto dialog = makeFileDialog(_("Open file"), _("_Open"));
    if (!formats.empty()) {
        xoj::util::GObjectSPtr<GListStore> filters(g_list_store_new(GTK_TYPE_FILE_FILTER), xoj::util::adopt);
        xoj::util::GObjectSPtr<GtkFileFilter> filterSupported(gtk_file_filter_new(), xoj::util::adopt);
        gtk_file_filter_set_name(filterSupported.get(), _("Supported files"));
        for (const std::string& format: formats) {
            gtk_file_filter_add_pattern(filterSupported.get(), format.c_str());
        }
        g_list_store_append(filters.get(), filterSupported.get());
        attachFilters(dialog.get(), filters.get());
    }

    auto* cbData =
            new OpenCallbackData{[cb = std::move(callback)](fs::path p, bool) { cb(std::move(p)); }, parent, false};
    gtk_file_dialog_open(dialog.get(), realizedParentOrNull(parent), cbData->cancellable.get(), onOpenFileFinish,
                         cbData);
}

void xoj::OpenDlg::showOpenTexDialog(GtkWindow* parent, const fs::path& preset,
                                     std::function<void(fs::path)> callback) {
    auto dialog = makeFileDialog(_("Choose Latex template file"), _("_Open"));
    xoj::util::GObjectSPtr<GListStore> filters(g_list_store_new(GTK_TYPE_FILE_FILTER), xoj::util::adopt);
    xoj::addFilterTex(filters.get());
    xoj::addFilterAllFiles(filters.get());
    attachFilters(dialog.get(), filters.get());
    if (!preset.empty() && preset.has_parent_path()) {
        gtk_file_dialog_set_initial_folder(dialog.get(), Util::toGFile(preset.parent_path()).get());
    }

    auto* cbData =
            new OpenCallbackData{[cb = std::move(callback)](fs::path p, bool) { cb(std::move(p)); }, parent, false};
    gtk_file_dialog_open(dialog.get(), realizedParentOrNull(parent), cbData->cancellable.get(), onOpenFileFinish,
                         cbData);
}

void xoj::OpenDlg::showSelectFolderDialog(GtkWindow* parent, const char* title, const fs::path& preset,
                                          std::function<void(fs::path)> callback) {
    auto dialog = makeFileDialog(title, _("Select folder"));
    if (!preset.empty()) {
        gtk_file_dialog_set_initial_folder(dialog.get(), Util::toGFile(preset).get());
    }

    auto* cbData =
            new OpenCallbackData{[cb = std::move(callback)](fs::path p, bool) { cb(std::move(p)); }, parent, false};
    gtk_file_dialog_select_folder(dialog.get(), realizedParentOrNull(parent), cbData->cancellable.get(),
                                  onSelectFolderFinish, cbData);
}
