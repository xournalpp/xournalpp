/*
 * Xournal++
 *
 * Handle page background change and all other PageBackground stuff
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <cstddef>  // for size_t
#include <functional>
#include <memory>  // for unique_ptr
#include <optional>
#include <variant>

#include "model/BackgroundImage.h"
#include "model/PageRef.h"             // for PageRef
#include "model/PageType.h"            // for PageType
#include "model/PaperSize.h"

#include "filesystem.h"  // for path

class DocumentControl;
class UndoAction;
class Document;
class MainControl;
class PageTypeHandler;

class PageBackgroundChangeController final {
public:
    PageBackgroundChangeController(DocumentControl* control);
    ~PageBackgroundChangeController() = default;

public:
    void changeCurrentPageBackground(const PageType& pageType);
    void changeCurrentPageSize(const PaperSize& pageSize);
    void applyCurrentPageBackgroundToAll();
    void applyBackgroundToAllPages(const PageType& pt);
    void applyPageSizeToAllPages(const PaperSize& paperSize);
    void applyCurrentPageSizeToAll();
    void applyCurrentPageSizeAndBackgroundToAll();
    void insertNewPage(size_t position, bool automatedInsertion = false);

    /// @param ctrl is only used to display putative errors
    static std::unique_ptr<UndoAction> changeDocumentPdfBackground(Document* doc, const fs::path& newPdf, bool attach,
                                                                   MainControl* ctrl);

private:
    /// Asks the user to choose a pdf page, and calls callback
    void askForPdfBackground(std::function<void(size_t)> callback);

    /// Asks the user to choose an image background, and calls callback
    void askForImageBackground(std::function<void(BackgroundImage)> callback);

    /**
     * Perform page size change.
     * @param pageNum Index of the page whose size will be changed
     * @param pageSize New page size
     * @return Undo action of the page size change
     */
    auto commitPageSizeChange(size_t pageNum, const PaperSize& pageSize) -> std::unique_ptr<UndoAction>;

private:
    DocumentControl* control = nullptr;
    PageTypeHandler& pageTypes;
};
