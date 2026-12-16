#include "ScaleUndoAction.h"

#include <cmath>   // for isfinite
#include <memory>  // for allocator, __shared_ptr_access, __share...
#include <mutex>   // for unique_lock

#include "control/Control.h"
#include "model/Document.h"
#include "model/Element.h"    // for Element
#include "model/PageRef.h"    // for PageRef
#include "model/XojPage.h"    // for XojPage
#include "undo/UndoAction.h"  // for UndoAction
#include "util/Range.h"       // for Range
#include "util/i18n.h"        // for _

ScaleUndoAction::ScaleUndoAction(const PageRef& page, std::vector<Element*>* elements, double x0, double y0, double fx,
                                 double fy, double rotation, bool restoreLineWidth):
        UndoAction("ScaleUndoAction") {
    this->page = page;
    this->elements = *elements;
    this->x0 = x0;
    this->y0 = y0;
    this->fx = (std::isfinite(fx) && fx != 0.0) ? fx : 1.0;
    this->fy = (std::isfinite(fy) && fy != 0.0) ? fy : 1.0;
    this->rotation = rotation;
    this->restoreLineWidth = restoreLineWidth;
}

ScaleUndoAction::~ScaleUndoAction() { this->page = nullptr; }

auto ScaleUndoAction::undo(Control* control) -> bool {
    if (this->fx == 0.0 || this->fy == 0.0) {
        return false;
    }
    applyScale(1.0 / this->fx, 1.0 / this->fy, restoreLineWidth, control->getDocument());
    this->undone = true;
    return true;
}

auto ScaleUndoAction::redo(Control* control) -> bool {
    if (this->fx == 0.0 || this->fy == 0.0) {
        return false;
    }
    applyScale(this->fx, this->fy, restoreLineWidth, control->getDocument());
    this->undone = false;
    return true;
}

void ScaleUndoAction::applyScale(double fx, double fy, bool restoreLineWidth, Document* doc) {
    if (this->elements.empty()) {
        return;
    }

    Range r;
    {
        std::unique_lock<Document> lock(*doc);

        for (Element* e: this->elements) {
            r = r.unite(Range(e->getBoundingBox()));
            e->scale(this->x0, this->y0, fx, fy, this->rotation, restoreLineWidth);
            r = r.unite(Range(e->getBoundingBox()));
        }
    }

    this->page->fireRangeChanged(r);
}

auto ScaleUndoAction::getText() -> std::string { return _("Scale"); }
