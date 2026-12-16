#include "ColorUndoAction.h"

#include <algorithm>  // for max, min
#include <memory>     // for __shared_ptr_access, __shared_ptr_acces...
#include <mutex>      // for unique_lock
#include <optional>   // for optional
#include <utility>    // for move
#include <vector>     // for vector

#include "control/Control.h"
#include "model/Document.h"
#include "model/Element.h"    // for Element
#include "model/Text.h"       // for Text, Text::StyleRun
#include "model/XojPage.h"    // for XojPage
#include "undo/UndoAction.h"  // for UndoAction
#include "util/Rectangle.h"   // for Rectangle
#include "util/i18n.h"        // for _

using xoj::util::Rectangle;

class ColorUndoActionEntry {
public:
    ColorUndoActionEntry(Element* e, Color oldColor, Color newColor): e(e), oldColor(oldColor), newColor(newColor) {
        if (const auto* text = dynamic_cast<const Text*>(e)) {
            this->oldStyleRuns = text->getStyleRuns();
        }
    }
    Element* e;
    Color oldColor;
    Color newColor;
    std::optional<std::vector<Text::StyleRun>> oldStyleRuns;
    std::optional<std::vector<Text::StyleRun>> newStyleRuns;
};

ColorUndoAction::ColorUndoAction(const PageRef& page, Layer* layer): UndoAction("ColorUndoAction") {
    this->page = page;
    this->layer = layer;
}

ColorUndoAction::~ColorUndoAction() {
    for (ColorUndoActionEntry* e: this->data) { delete e; }
}

void ColorUndoAction::addStroke(Element* e, Color originalColor, Color newColor) {
    this->data.push_back(new ColorUndoActionEntry(e, originalColor, newColor));
}

auto ColorUndoAction::undo(Control* control) -> bool {
    if (this->data.empty()) {
        return true;
    }

    Range range;
    Document* doc = control->getDocument();
    {
        std::unique_lock<Document> lock(*doc);

        for (ColorUndoActionEntry* e: this->data) {
            auto* text = dynamic_cast<Text*>(e->e);
            if (text && !e->newStyleRuns) {
                e->newStyleRuns = text->getStyleRuns();
            }
            e->e->setColor(e->oldColor);
            if (text && e->oldStyleRuns) {
                text->setStyleRuns(*e->oldStyleRuns);
            }
            range = range.unite(Range(e->e->getBoundingBox()));
        }
    }

    xoj_assert(!range.empty());
    this->page->fireRangeChanged(range);
    this->undone = true;

    return true;
}

auto ColorUndoAction::redo(Control* control) -> bool {
    if (this->data.empty()) {
        return true;
    }

    Range range;
    Document* doc = control->getDocument();
    {
        std::unique_lock<Document> lock(*doc);

        for (ColorUndoActionEntry* e: this->data) {
            e->e->setColor(e->newColor);
            if (auto* text = dynamic_cast<Text*>(e->e); text && e->newStyleRuns) {
                text->setStyleRuns(*e->newStyleRuns);
            }
            range = range.unite(Range(e->e->getBoundingBox()));
        }
    }

    xoj_assert(!range.empty());
    this->page->fireRangeChanged(range);
    this->undone = false;

    return true;
}

auto ColorUndoAction::getText() -> std::string { return _("Change color"); }
