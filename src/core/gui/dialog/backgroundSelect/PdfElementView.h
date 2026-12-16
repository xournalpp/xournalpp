/*
 * Xournal++
 *
 * PDF view
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <string>  // for string

#include <cairo.h>  // for cairo_t

#include "pdf/base/XojPdfPage.h"  // for XojPdfPageSPtr

#include "BaseElementView.h"  // for BaseElementView

class PdfPagesDialog;

class PdfElementView: public BaseElementView {
public:
    PdfElementView(size_t id, XojPdfPageSPtr page, PdfPagesDialog* dlg);
    ~PdfElementView() override;

protected:
    void paintContents(cairo_t* cr) override;
    double getContentWidth() override;
    double getContentHeight() override;
    std::string getTitle() override;
    std::string getSubtitle() override;

public:
    bool isUsed() const;
    void setUsed(bool used);

private:
    XojPdfPageSPtr page;

    /**
     * This page is already used as background
     */
    bool used = false;
};
