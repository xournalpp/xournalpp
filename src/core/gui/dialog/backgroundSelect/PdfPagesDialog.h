/*
 * Xournal++
 *
 * Dialog to select a PDF page (to insert as background)
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <functional>  // for function

#include <gtk/gtk.h>

#include "BackgroundSelectDialogBase.h"  // for BackgroundSelectDialogBase

class Document;
class GladeSearchpath;
class Settings;


class PdfPagesDialog final: public BackgroundSelectDialogBase {
public:
    PdfPagesDialog(GladeSearchpath* gladeSearchPath, Document* doc, Settings* settings,
                   std::function<void(size_t)> callback);
    ~PdfPagesDialog();

protected:
    bool isEntryVisible(size_t index) const override;

private:
    /// Hide the pages that already are the background of some page
    bool hideUsed = false;

    /// Takes parameter the pdf page number
    std::function<void(size_t)> callback;
};
