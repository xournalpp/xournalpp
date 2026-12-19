#include "BackgroundRotationUndoAction.h"

#include <memory>  // for __shared_ptr_access, allocator

#include "control/Control.h"  // for Control
#include "model/Document.h"   // for Document
#include "model/XojPage.h"    // for XojPage
#include "undo/UndoAction.h"  // for UndoAction
#include "util/Util.h"        // for npos
#include "util/i18n.h"        // for _

BackgroundRotationUndoAction::BackgroundRotationUndoAction(const PageRef& page, BackgroundOrientation oldBgOrient,
                                                           BackgroundOrientation newBgOrient):
        UndoAction("BackgroundRotationUndoAction"), oldBgOrient(oldBgOrient), newBgOrient(newBgOrient) {
    this->page = page;
}

BackgroundRotationUndoAction::~BackgroundRotationUndoAction() = default;

auto BackgroundRotationUndoAction::applyRotation(Control* control, BackgroundOrientation bgOrient) -> bool {
    Document* doc = control->getDocument();

    doc->lock();
    auto pageNr = doc->indexOf(this->page);
    if (pageNr == npos) {
        doc->unlock();
        return false;
    }

    double w = this->page->getWidth();
    double h = this->page->getHeight();

    this->page->setSize(h, w);
    this->page->setBackgroundOrientation(bgOrient);
    doc->unlock();

    control->firePageSizeChanged(pageNr);

    return true;
}

auto BackgroundRotationUndoAction::undo(Control* control) -> bool { return applyRotation(control, oldBgOrient); }
auto BackgroundRotationUndoAction::redo(Control* control) -> bool { return applyRotation(control, newBgOrient); }

auto BackgroundRotationUndoAction::getText() -> std::string { return _("Page rotation"); }
