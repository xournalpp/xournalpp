#include "PageBackgroundChangedUndoAction.h"

#include <memory>   // for __shared_ptr_access, allocator
#include <utility>  // for move

#include "control/Control.h"  // for Control
#include "model/Document.h"   // for Document
#include "model/XojPage.h"    // for XojPage
#include "undo/UndoAction.h"  // for UndoAction
#include "util/Util.h"        // for npos
#include "util/i18n.h"        // for _

PageBackgroundChangedUndoAction::PageBackgroundChangedUndoAction(const PageRef& page, const PageType& origType,
                                                                 size_t origPdfPage,
                                                                 BackgroundImage origBackgroundImage, double origW,
                                                                 double origH, BackgroundOrientation origBgOrient):
        UndoAction("PageBackgroundChangedUndoAction") {
    this->page = page;
    this->origType = origType;
    this->origPdfPage = origPdfPage;
    this->origBackgroundImage = std::move(origBackgroundImage);
    this->origW = origW;
    this->origH = origH;
    this->origBgOrient = origBgOrient;
    this->newType.format = PageTypeFormat::Plain;
}

PageBackgroundChangedUndoAction::~PageBackgroundChangedUndoAction() = default;

auto PageBackgroundChangedUndoAction::undo(Control* control) -> bool {
    Document* doc = control->getDocument();
    doc->lock();
    this->newType = this->page->getBackgroundType();
    this->newPdfPage = this->page->getPdfPageNr();
    this->newBackgroundImage = this->page->getBackgroundImage();
    this->newW = this->page->getWidth();
    this->newH = this->page->getHeight();
    this->newBgOrient = this->page->getBackgroundOrientation();

    auto pageNr = doc->indexOf(this->page);
    if (pageNr == npos) {
        doc->unlock();
        g_warning("PageBackgroundChangedUndoAction::undo: Page is no longer in the document!");
        return false;
    }

    bool pageSizeChanged = this->newW != this->origW || this->newH != this->origH;
    if (pageSizeChanged) {
        this->page->setSize(this->origW, this->origH);
    }

    this->page->setBackgroundOrientation(this->origBgOrient);
    this->page->setBackgroundType(this->origType);
    if (this->origType.isPdfPage()) {
        this->page->setBackgroundPdfPageNr(this->origPdfPage);
    } else if (this->origType.isImagePage()) {
        this->page->setBackgroundImage(this->origBackgroundImage);
    }

    doc->unlock();
    if (pageSizeChanged) {
        control->firePageSizeChanged(pageNr);
    }
    control->firePageChanged(pageNr);

    return true;
}

auto PageBackgroundChangedUndoAction::redo(Control* control) -> bool {
    Document* doc = control->getDocument();
    doc->lock();

    auto pageNr = doc->indexOf(this->page);

    if (pageNr == npos) {
        doc->unlock();
        g_warning("PageBackgroundChangedUndoAction::redo: Page is no longer in the document!");
        return false;
    }

    bool pageSizeChanged = this->newW != this->origW || this->newH != this->origH;
    if (pageSizeChanged) {
        this->page->setSize(this->newW, this->newH);
    }

    this->page->setBackgroundOrientation(this->newBgOrient);
    this->page->setBackgroundType(this->newType);
    if (this->newType.isPdfPage()) {
        this->page->setBackgroundPdfPageNr(this->newPdfPage);
    } else if (this->newType.isImagePage()) {
        this->page->setBackgroundImage(this->newBackgroundImage);
    }

    doc->unlock();
    if (pageSizeChanged) {
        control->firePageSizeChanged(pageNr);
    }
    control->firePageChanged(pageNr);

    return true;
}

auto PageBackgroundChangedUndoAction::getText() -> std::string { return _("Page background changed"); }
