#include "PdfElementView.h"

#include <memory>   // for __shared_pt...
#include <utility>  // for move

#include <gtk/gtk.h>  // for gtk_widget_...

#include "pdf/base/XojPdfPage.h"  // for XojPdfPageSPtr
#include "util/i18n.h"            // for _, FS

#include "PdfPagesDialog.h"  // for PdfPagesDialog

PdfElementView::PdfElementView(size_t id, XojPdfPageSPtr page, PdfPagesDialog* dlg):
        BaseElementView(id, dlg), page(std::move(page)) {}

PdfElementView::~PdfElementView() = default;

auto PdfElementView::isUsed() const -> bool { return this->used; }

void PdfElementView::setUsed(bool used) { this->used = used; }

void PdfElementView::paintContents(cairo_t* cr) {
    // PDF pages are transparent by themselves: put them on paper
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_paint(cr);
    page->render(cr);
}

auto PdfElementView::getContentWidth() -> double { return page->getWidth(); }

auto PdfElementView::getContentHeight() -> double { return page->getHeight(); }

auto PdfElementView::getTitle() -> std::string { return FS(_F("Page {1}") % (getId() + 1)); }

auto PdfElementView::getSubtitle() -> std::string { return used ? _("Already used") : std::string(); }
