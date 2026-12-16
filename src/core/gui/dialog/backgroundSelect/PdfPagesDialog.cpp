#include "PdfPagesDialog.h"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include <glib-object.h>

#include "gui/dialog/backgroundSelect/BackgroundSelectDialogBase.h"
#include "gui/dialog/backgroundSelect/BaseElementView.h"
#include "model/Document.h"
#include "model/PageRef.h"
#include "model/PageType.h"
#include "model/XojPage.h"
#include "pdf/base/XojPdfPage.h"
#include "util/Assert.h"
#include "util/Util.h"  // for npos
#include "util/i18n.h"  // for FC

#include "PdfElementView.h"

class GladeSearchpath;
class Settings;

PdfPagesDialog::PdfPagesDialog(GladeSearchpath* gladeSearchPath, Document* doc, Settings* settings,
                               std::function<void(size_t)> callback):
        BackgroundSelectDialogBase(gladeSearchPath, doc, settings, _("Select PDF Page")),
        callback(std::move(callback)) {
    doc->lock_shared();
    for (size_t i = 0; i < doc->getPdfPageCount(); i++) {
        XojPdfPageSPtr p = doc->getPdfPage(i);
        entries.emplace_back(std::make_unique<PdfElementView>(entries.size(), p, this));
    }

    size_t used = 0;
    for (size_t i = 0; i < doc->getPageCount(); i++) {
        PageRef p = doc->getPage(i);

        if (p->getBackgroundType().isPdfPage()) {
            auto pdfPage = p->getPdfPageNr();
            if (pdfPage >= 0 && pdfPage < entries.size()) {
                auto* pv = (static_cast<PdfElementView*>(entries[pdfPage].get()));
                if (!pv->isUsed()) {
                    pv->setUsed(true);
                    used++;
                }
            }
        }
    }
    xoj_assert(used <= doc->getPdfPageCount());
    auto unused = doc->getPdfPageCount() - used;
    doc->unlock_shared();

    // Only offered when it makes a difference
    if (used > 0) {
        GtkWidget* list = gtk_list_box_new();
        gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
        gtk_widget_add_css_class(list, "boxed-list");
        GtkWidget* row = adw_switch_row_new();
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), _("Only show unused pages"));
        if (unused == 0) {
            adw_action_row_set_subtitle(ADW_ACTION_ROW(row), _("Every page is already in use"));
            gtk_widget_set_sensitive(row, false);
        } else if (unused == 1) {
            adw_action_row_set_subtitle(ADW_ACTION_ROW(row), _("One page is not used yet"));
        } else {
            const std::string unusedSubtitle = FS(_F("{1} pages are not used yet") % unused);
            adw_action_row_set_subtitle(ADW_ACTION_ROW(row), unusedSubtitle.c_str());
        }
        gtk_list_box_append(GTK_LIST_BOX(list), row);
        gtk_box_append(optionsBox, list);

        g_signal_connect(row, "notify::active", G_CALLBACK(+[](GObject* row, GParamSpec*, gpointer d) {
                             auto* self = static_cast<PdfPagesDialog*>(d);
                             self->hideUsed = adw_switch_row_get_active(ADW_SWITCH_ROW(row));
                             self->refilter();
                         }),
                         this);
    }

    setEmptyState("document-open-symbolic", _("No pages to show"), _("Every page of the PDF is already in use."));

    g_signal_connect_swapped(okButton, "clicked", G_CALLBACK(+[](PdfPagesDialog* self) {
                                 if (self->selected < self->entries.size()) {
                                     self->callback(self->selected);
                                 }
                                 gtk_window_close(self->window.get());
                             }),
                             this);

    populate();

    // Most likely the page to take is one that is not a background yet
    for (size_t i = 0; i < entries.size(); i++) {
        if (!static_cast<PdfElementView*>(entries[i].get())->isUsed()) {
            selectAndFocus(i);
            break;
        }
    }
}

PdfPagesDialog::~PdfPagesDialog() = default;

auto PdfPagesDialog::isEntryVisible(size_t index) const -> bool {
    return !(hideUsed && static_cast<PdfElementView*>(entries[index].get())->isUsed());
}
