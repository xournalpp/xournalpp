#include "XojSaveDlg.h"

#include <memory>
#include <optional>
#include <utility>

#include "control/settings/Settings.h"
#include "util/PathUtil.h"            // for fromGFile, toGFile
#include "util/PopupWindowWrapper.h"  // for PopupWindowWrapper
#include "util/i18n.h"                // for _
#include "util/raii/GLibGuards.h"     // for GErrorGuard
#include "util/raii/GObjectSPtr.h"    // for GObjectSPtr

#include "FileChooserFiltersHelper.h"

static xoj::util::GObjectSPtr<GtkFileDialog> makeFileDialog(Settings* settings, const fs::path& suggestedPath,
                                                            const char* windowTitle, const char* buttonLabel) {
    xoj::util::GObjectSPtr<GtkFileDialog> dialog(gtk_file_dialog_new(), xoj::util::adopt);
    gtk_file_dialog_set_title(dialog.get(), windowTitle);
    if (buttonLabel) {
        gtk_file_dialog_set_accept_label(dialog.get(), buttonLabel);
    }

    if (!suggestedPath.empty()) {
        if (suggestedPath.has_parent_path()) {
            gtk_file_dialog_set_initial_folder(dialog.get(), Util::toGFile(suggestedPath.parent_path()).get());
        } else if (settings && !settings->getLastSavePath().empty()) {
            gtk_file_dialog_set_initial_folder(dialog.get(), Util::toGFile(settings->getLastSavePath()).get());
        }
        gtk_file_dialog_set_initial_name(dialog.get(), Util::toGFilename(suggestedPath.filename()).c_str());
    } else if (settings && !settings->getLastSavePath().empty()) {
        gtk_file_dialog_set_initial_folder(dialog.get(), Util::toGFile(settings->getLastSavePath()).get());
    }

    return dialog;
}

xoj::SaveExportDialog::SaveExportDialog(Settings* settings, fs::path suggestedPath, const char* windowTitle,
                                        const char* buttonLabel,
                                        xoj::util::move_only_function<void(std::optional<fs::path>)> callback):
        dialog(makeFileDialog(settings, suggestedPath, windowTitle, buttonLabel)),
        filters(g_list_store_new(GTK_TYPE_FILE_FILTER), xoj::util::adopt),
        callback(std::move(callback)) {}

xoj::SaveExportDialog::SaveExportDialog(Settings* settings, fs::path suggestedPath, const char* windowTitle,
                                        const char* buttonLabel, const FileType& filetype,
                                        xoj::util::move_only_function<void(std::optional<fs::path>)> callback):
        SaveExportDialog(settings, suggestedPath.replace_extension(filetype.extension), windowTitle, buttonLabel,
                         std::move(callback)) {
    xoj::addFilterForFile(filters.get(), filetype);
}

void xoj::SaveExportDialog::show(GtkWindow* parent, bool modal) {
    gtk_file_dialog_set_modal(dialog.get(), modal);
    if (g_list_model_get_n_items(G_LIST_MODEL(filters.get())) > 0) {
        gtk_file_dialog_set_filters(dialog.get(), G_LIST_MODEL(filters.get()));
        xoj::util::GObjectSPtr<GtkFileFilter> defaultFilter(
                GTK_FILE_FILTER(g_list_model_get_item(G_LIST_MODEL(filters.get()), 0)), xoj::util::adopt);
        gtk_file_dialog_set_default_filter(dialog.get(), defaultFilter.get());
    }

    gtk_file_dialog_save(
            dialog.get(), parent, nullptr,
            +[](GObject* source, GAsyncResult* res, gpointer data) {
                std::unique_ptr<SaveExportDialog> self(static_cast<SaveExportDialog*>(data));
                xoj::util::GErrorGuard err{};
                xoj::util::GObjectSPtr<GFile> file(
                        gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), res, xoj::util::out_ptr(err)),
                        xoj::util::adopt);
                if (file) {
                    self->callback(Util::fromGFile(file.get()));
                } else {
                    if (err && !g_error_matches(err.get(), GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED)) {
                        g_warning("Save file dialog error: %s", err->message);
                    }
                    self->callback(std::nullopt);
                }
            },
            this);
}

void xoj::SaveExportDialog::showSaveFileDialog(GtkWindow* parent, Settings* settings, fs::path suggestedPath,
                                               xoj::util::move_only_function<void(std::optional<fs::path>)> callback) {
    auto popup = xoj::popup::PopupWindowWrapper<SaveExportDialog>(settings, std::move(suggestedPath), _("Save File"),
                                                                  _("Save"), xoj::FileTypes::XOPP, std::move(callback));
    popup.showNative(parent);
}

void xoj::SaveExportDialog::showExportFileDialog(
        GtkWindow* parent, Settings* settings, fs::path suggestedPath, const FileType& filetype,
        xoj::util::move_only_function<void(std::optional<fs::path>)> callback) {
    auto popup = xoj::popup::PopupWindowWrapper<SaveExportDialog>(settings, std::move(suggestedPath), _("Export File"),
                                                                  _("Export"), filetype, std::move(callback));
    popup.showNative(parent);
}
