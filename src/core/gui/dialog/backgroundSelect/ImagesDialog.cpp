#include "ImagesDialog.h"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include <glib-object.h>

#include "gui/dialog/XojOpenDlg.h"  // for showOpenImageDialog
#include "gui/dialog/backgroundSelect/BackgroundSelectDialogBase.h"
#include "gui/dialog/backgroundSelect/BaseElementView.h"
#include "model/BackgroundImage.h"
#include "model/Document.h"
#include "model/PageRef.h"
#include "model/PageType.h"
#include "model/XojPage.h"
#include "util/PathUtil.h"
#include "util/Util.h"  // for npos
#include "util/XojMsgBox.h"
#include "util/i18n.h"

#include "ImageElementView.h"

class GladeSearchpath;
class Settings;

ImagesDialog::ImagesDialog(GladeSearchpath* gladeSearchPath, Document* doc, Settings* settings,
                           std::function<void(BackgroundImage)> callback):
        BackgroundSelectDialogBase(gladeSearchPath, doc, settings, _("Select Image")), callback(std::move(callback)) {
    loadImagesFromPages();

    // Most of the time a new picture comes from a file: that is the first control, a plain list row
    GtkWidget* fileList = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(fileList), GTK_SELECTION_NONE);
    gtk_widget_add_css_class(fileList, "boxed-list");
    GtkWidget* fileRow = adw_action_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(fileRow), _("Choose image from file…"));
    adw_action_row_set_subtitle(ADW_ACTION_ROW(fileRow), _("Pick a picture from your computer"));
    adw_action_row_add_prefix(ADW_ACTION_ROW(fileRow), gtk_image_new_from_icon_name("document-open-symbolic"));
    adw_action_row_add_suffix(ADW_ACTION_ROW(fileRow), gtk_image_new_from_icon_name("go-next-symbolic"));
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(fileRow), true);
    gtk_list_box_append(GTK_LIST_BOX(fileList), fileRow);
    gtk_box_append(optionsBox, fileList);
    fileChooserRow = fileRow;

    g_signal_connect(fileRow, "activated", G_CALLBACK(+[](AdwActionRow*, gpointer d) {
                         static_cast<ImagesDialog*>(d)->chooseFile();
                     }),
                     this);

    if (!entries.empty()) {
        GtkWidget* lbl = gtk_label_new(_("Used in this document"));
        gtk_widget_add_css_class(lbl, "heading");
        gtk_label_set_xalign(GTK_LABEL(lbl), 0);
        gtk_widget_set_margin_top(lbl, 6);
        gtk_box_append(optionsBox, lbl);
    }

    setEmptyState("image-x-generic-symbolic", _("No images in this document yet"),
                  _("Pictures you use as a page background are listed here so you can reuse them."));

    g_signal_connect_swapped(
            okButton, "clicked", G_CALLBACK(+[](ImagesDialog* self) {
                if (self->selected < self->entries.size()) {
                    auto img = (static_cast<ImageElementView*>(self->entries[self->selected].get()))->backgroundImage;
                    if (!img.isEmpty()) {
                        self->callback(std::move(img));
                    }
                }
                gtk_window_close(self->window.get());
            }),
            this);

    populate();
    if (entries.empty()) {
        gtk_window_set_focus(window.get(), fileChooserRow);
    }
}

ImagesDialog::~ImagesDialog() { aliveFlag.invalidate(); }

void ImagesDialog::loadImagesFromPages() {
    doc->lock_shared();
    for (size_t i = 0; i < doc->getPageCount(); i++) {
        PageRef p = doc->getPage(i);

        if (!p->getBackgroundType().isImagePage()) {
            continue;
        }

        if (p->getBackgroundImage().isEmpty()) {
            continue;
        }

        if (isImageAlreadyInTheList(p->getBackgroundImage())) {
            // Do not display the same image twice
            continue;
        }

        auto* iv = new ImageElementView(this->entries.size(), this);
        iv->backgroundImage = p->getBackgroundImage();
        this->entries.emplace_back(iv);
    }
    doc->unlock_shared();
}

auto ImagesDialog::isImageAlreadyInTheList(BackgroundImage& image) -> bool {
    for (const auto& v: this->entries) {
        auto* iv = static_cast<ImageElementView*>(v.get());
        if (iv->backgroundImage == image) {
            return true;
        }
    }

    return false;
}

void ImagesDialog::chooseFile() {
    auto* dlg = this;
    xoj::OpenDlg::showOpenImageDialog(
            dlg->window.get(), dlg->settings, true,
            [dlg, alive = aliveFlag.token()](fs::path p, bool attach) {
                if (!alive) {
                    return;
                }
                BackgroundImage img;
                GError* err = nullptr;
                img.loadFile(p, &err);
                img.setAttach(attach);
                if (err) {
                    XojMsgBox::showErrorToUser(
                            dlg->window.get(),
                            FS(_F("This image could not be loaded. Error message: {1}") % err->message));
                    g_error_free(err);
                    return;
                }

                if (img.isEmpty()) {
                    XojMsgBox::showErrorToUser(dlg->window.get(), _("This image could not be loaded."));
                    return;
                }

                dlg->callback(std::move(img));
                gtk_window_close(dlg->window.get());
            });
}
