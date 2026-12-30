#include "FillUndoAction.h"

#include <memory>  // for allocator, __shared_ptr_access, __share...

#include "control/DocumentControl.h"
#include "model/Document.h"
#include "model/Stroke.h"     // for Stroke
#include "model/XojPage.h"    // for XojPage
#include "undo/UndoAction.h"  // for UndoAction
#include "util/Range.h"       // for Range
#include "util/i18n.h"        // for _


class FillUndoActionEntry {
public:
    FillUndoActionEntry(Stroke* s, int originalFill, int newFill) {
        this->s = s;
        this->originalFill = originalFill;
        this->newFill = newFill;
    }

    ~FillUndoActionEntry() = default;
    Stroke* s;
    int originalFill;
    int newFill;
};

FillUndoAction::FillUndoAction(const PageRef& page, Layer* layer): UndoAction("FillUndoAction") {
    this->page = page;
    this->layer = layer;
}

FillUndoAction::~FillUndoAction() {
    for (FillUndoActionEntry* e: this->data) { delete e; }
    this->data.clear();
}

void FillUndoAction::addStroke(Stroke* s, int originalFill, int newFill) {
    this->data.push_back(new FillUndoActionEntry(s, originalFill, newFill));
}

auto FillUndoAction::undo(DocumentControl* control) -> bool {
    if (this->data.empty()) {
        return true;
    }

    Range range;
    Document* doc = control->getDocument();
    doc->lock();

    for (FillUndoActionEntry* e: this->data) {
        e->s->setFill(e->originalFill);
        range = range.unite(Range(e->s->getBoundingBox()));
    }

    doc->unlock();

    xoj_assert(!range.empty());
    this->page->fireRangeChanged(range);

    return true;
}

auto FillUndoAction::redo(DocumentControl* control) -> bool {
    if (this->data.empty()) {
        return true;
    }

    Range range;
    Document* doc = control->getDocument();
    doc->lock();

    for (FillUndoActionEntry* e: this->data) {
        e->s->setFill(e->newFill);
        range = range.unite(Range(e->s->getBoundingBox()));
    }

    doc->unlock();

    xoj_assert(!range.empty());
    this->page->fireRangeChanged(range);

    return true;
}

auto FillUndoAction::getText() -> std::string { return _("Change stroke fill"); }
