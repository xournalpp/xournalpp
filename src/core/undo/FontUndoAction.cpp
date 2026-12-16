#include "FontUndoAction.h"

#include <algorithm>  // for max, min
#include <memory>     // for __shared_ptr_access, __shared_ptr_acces...
#include <mutex>      // for unique_lock
#include <optional>   // for optional
#include <vector>     // for vector

#include "control/Control.h"
#include "model/Document.h"
#include "model/Font.h"       // for XojFont
#include "model/Text.h"       // for Text, Text::StyleRun
#include "model/XojPage.h"    // for XojPage
#include "undo/UndoAction.h"  // for UndoAction
#include "util/Rectangle.h"   // for Rectangle
#include "util/i18n.h"        // for _

using xoj::util::Rectangle;

class FontUndoActionEntry {
public:
    FontUndoActionEntry(Text* e, const XojFont& oldFont, const XojFont& newFont):
            e(e), oldFont(oldFont), newFont(newFont), oldStyleRuns(e->getStyleRuns()) {}

    Text* e;
    XojFont oldFont;
    XojFont newFont;
    std::vector<Text::StyleRun> oldStyleRuns;
    std::optional<std::vector<Text::StyleRun>> newStyleRuns;
};

FontUndoAction::FontUndoAction(const PageRef& page, Layer* layer): UndoAction("FontUndoAction") {
    this->page = page;
    this->layer = layer;
}

FontUndoAction::~FontUndoAction() {
    for (FontUndoActionEntry* e: this->data) { delete e; }
    this->data.clear();
}

void FontUndoAction::addStroke(Text* e, const XojFont& oldFont, const XojFont& newFont) {
    this->data.push_back(new FontUndoActionEntry(e, oldFont, newFont));
}

auto FontUndoAction::undo(Control* control) -> bool {
    if (this->data.empty()) {
        return true;
    }

    Range r;
    Document* doc = control->getDocument();
    {
        std::unique_lock<Document> lock(*doc);

        for (FontUndoActionEntry* e: this->data) {
            r = r.unite(Range(e->e->getBoundingBox()));
            if (!e->newStyleRuns) {
                e->newStyleRuns = e->e->getStyleRuns();
            }
            e->e->setFont(e->oldFont);
            e->e->setStyleRuns(e->oldStyleRuns);
            r = r.unite(Range(e->e->getBoundingBox()));
        }
    }

    xoj_assert(!r.empty());
    this->page->fireRangeChanged(r);
    this->undone = true;

    return true;
}

auto FontUndoAction::redo(Control* control) -> bool {
    if (this->data.empty()) {
        return true;
    }

    Range r;
    Document* doc = control->getDocument();
    {
        std::unique_lock<Document> lock(*doc);

        for (FontUndoActionEntry* e: this->data) {
            r = r.unite(Range(e->e->getBoundingBox()));
            e->e->setFont(e->newFont);
            if (e->newStyleRuns) {
                e->e->setStyleRuns(*e->newStyleRuns);
            }
            r = r.unite(Range(e->e->getBoundingBox()));
        }
    }

    xoj_assert(!r.empty());
    this->page->fireRangeChanged(r);
    this->undone = false;

    return true;
}

auto FontUndoAction::getText() -> std::string { return _("Change font"); }
