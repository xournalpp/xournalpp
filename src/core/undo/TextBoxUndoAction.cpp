#include "TextBoxUndoAction.h"

#include <algorithm>  // for max, min
#include <memory>     // for allocator, __shared_ptr_access, __share...
#include <mutex>      // for unique_lock
#include <utility>

#include "control/Control.h"
#include "model/Document.h"
#include "model/Element.h"    // for Element
#include "model/Layer.h"      // for Layer
#include "model/PageRef.h"    // for PageRef
#include "model/XojPage.h"    // for XojPage
#include "undo/UndoAction.h"  // for UndoAction
#include "util/Rectangle.h"   // for Rectangle
#include "util/i18n.h"        // for _

using xoj::util::Rectangle;

TextBoxUndoAction::TextBoxUndoAction(const PageRef& page, Layer* layer, Element* element, ElementPtr oldelement):
        UndoAction("TextBoxUndoAction"), layer(layer), element(element), oldelement(std::move(oldelement)) {
    this->page = page;
}

TextBoxUndoAction::~TextBoxUndoAction() = default;

auto TextBoxUndoAction::getText() -> std::string { return _("Edit text"); }

auto TextBoxUndoAction::undo(Control* control) -> bool {
    Document* doc = control->getDocument();
    Rectangle<double> rect;
    {
        std::unique_lock<Document> lock(*doc);
        rect = element->getBoundingBox();
        rect.unite(oldelement->getBoundingBox());

        // swap them to be memory safe
        auto elementPtr = this->layer->removeElement(std::exchange(this->element, this->oldelement.get())).e;
        this->layer->addElement(std::exchange(this->oldelement, std::move(elementPtr)));
    }
    this->page->fireRectChanged(rect);

    this->undone = true;
    return true;
}

auto TextBoxUndoAction::redo(Control* control) -> bool {
    undo(control);
    this->undone = false;
    return true;
}
