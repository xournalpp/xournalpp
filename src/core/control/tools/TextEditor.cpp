#include "TextEditor.h"

#include <algorithm>
#include <cmath>
#include <cstring>  // for strcmp, size_t
#include <memory>   // for allocator, make_unique, __shared_p...
#include <string>   // for std::string()
#include <utility>  // for move
#include <vector>

#include <gdk/gdkkeysyms.h>  // for GDK_KEY_B, GDK_KEY_ISO_Enter, GDK_...
#include <glib-object.h>     // for g_object_get, g_object_unref, G_CA...
#include <gtk/gtk.h>

#include "control/AudioController.h"
#include "control/Control.h"  // for Control
#include "control/actions/ActionDatabase.h"
#include "control/settings/Settings.h"
#include "gui/FlyingClickableIcon.h"
#include "gui/XournalppCursor.h"  // for XournalppCursor
#include "model/Document.h"       // for Document
#include "model/Font.h"           // for XojFont
#include "model/Text.h"           // for Text
#include "model/TextAlignment.h"  // for TextAlignment
#include "model/XojPage.h"        // for XojPage
#include "undo/DeleteUndoAction.h"
#include "undo/InsertUndoAction.h"
#include "undo/TextBoxUndoAction.h"
#include "undo/UndoRedoHandler.h"  // for UndoRedoHandler
#include "util/Assert.h"
#include "util/DispatchPool.h"
#include "util/Range.h"
#include "util/glib_casts.h"  // for wrap_for_once_v
#include "util/matrix/RectangleMultiply.h"
#include "util/raii/CStringWrapper.h"
#include "util/raii/GLibGuards.h"  // for GErrorGuard, out_ptr
#include "util/safe_casts.h"       // for round_cast, as_unsigned
#include "view/overlays/TextEditionView.h"

#include "TextEditorKeyBindings.h"

class UndoAction;

static constexpr auto MOVE_ICON_NAME = "xopp-move";
static constexpr auto EXTEND_ICON_NAME = "xopp-wrap";
static constexpr size_t MAX_TEXT_EDIT_HISTORY = 256;

namespace {
GQuark fontTagQuark() {
    static const GQuark quark = g_quark_from_static_string("xournalpp-font-tag");
    return quark;
}

GQuark colorTagQuark() {
    static const GQuark quark = g_quark_from_static_string("xournalpp-color-tag");
    return quark;
}

GQuark attrTagQuark() {
    static const GQuark quark = g_quark_from_static_string("xournalpp-inline-attributes");
    return quark;
}
}  // namespace

/** GtkTextBuffer helper functions **/
static auto getIteratorAtCursor(GtkTextBuffer* buffer) -> GtkTextIter {
    GtkTextIter cursorIter = {nullptr};
    gtk_text_buffer_get_iter_at_mark(buffer, &cursorIter, gtk_text_buffer_get_insert(buffer));
    return cursorIter;
}

/**
 * @brief Compute the byte offset of an iterator in the GtkTextBuffer
 *
 * NB: This is much faster than relying on g_utf8_offset_to_pointer
 */
static auto getByteOffsetOfIterator(GtkTextIter it) -> int {
    // Bytes from beginning of line to iterator
    int pos = gtk_text_iter_get_line_index(&it);
    gtk_text_iter_set_line_index(&it, 0);
    // Count bytes of previous lines
    while (gtk_text_iter_backward_line(&it)) {
        pos += gtk_text_iter_get_bytes_in_line(&it);
    }
    return pos;
}

static auto getByteOffsetOfCursor(GtkTextBuffer* buffer) -> int {
    return getByteOffsetOfIterator(getIteratorAtCursor(buffer));
}

/**
 * @brief Get an iterator at the prescribed byte index.
 *
 * NB: This is much faster than relying on g_utf8_pointer_to_offset for long texts
 */
static auto getIteratorAtByteOffset(GtkTextBuffer* buf, int byteIndex) {
    xoj_assert(byteIndex >= 0);
    GtkTextIter it = {nullptr};
    gtk_text_buffer_get_start_iter(buf, &it);

    // Fast forward to the beginning of the line containing our target destination
    for (int linelength = gtk_text_iter_get_bytes_in_line(&it);
         linelength <= byteIndex && gtk_text_iter_forward_line(&it);
         byteIndex -= std::exchange(linelength, gtk_text_iter_get_bytes_in_line(&it))) {}

    if (!gtk_text_iter_is_end(&it)) {
        gtk_text_iter_set_line_index(&it, byteIndex);
    }
    // else { // byteIndex was either past-the-end or pointed to the end }

    return it;
}

static auto cloneToCString(GtkTextBuffer* buf) {
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(buf, &start, &end);
    return xoj::util::OwnedCString::assumeOwnership(gtk_text_iter_get_text(&start, &end));
}

/**
 * @brief Clone the buffer's content
 *
 * This is pretty inefficient: the text gets copied twice
 */
static auto cloneToStdString(GtkTextBuffer* buf) -> std::string { return cloneToCString(buf).get(); }

/**
 * @brief Clone the buffer's content and insert a string into the clone
 * This makes one less copy operation over using cloneToStdString followed by insert()
 * (The text is copied "only" twice, and not three times)
 */
static auto cloneWithInsertToStdString(GtkTextBuffer* buf, std::string_view insertedStr) -> std::string {
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(buf, &start, &end);
    GtkTextIter insertionPoint = getIteratorAtCursor(buf);

    auto firstHalf = xoj::util::OwnedCString::assumeOwnership(gtk_text_iter_get_text(&start, &insertionPoint));
    auto secondHalf = xoj::util::OwnedCString::assumeOwnership(gtk_text_iter_get_text(&insertionPoint, &end));

    std::string_view str1(firstHalf);
    std::string_view str2(secondHalf);

    std::string res;
    res.reserve(str1.length() + str2.length() + insertedStr.length());
    res += str1;
    res += insertedStr;
    res += str2;

    return res;
}

TextEditor::TextEditor(Control* control, const PageRef& page, GtkWidget* xournalWidget, double x, double y):
        control(control),
        page(page),
        xournalWidget(xournalWidget),
        imContext(gtk_im_multicontext_new(), xoj::util::adopt),
        buffer(gtk_text_buffer_new(nullptr), xoj::util::adopt),
        viewPool(std::make_shared<xoj::util::DispatchPool<xoj::view::TextEditionView>>()) {
    // Informs the windowing system of the selection -- i.e. for accessibility purposes
    gtk_text_buffer_add_selection_clipboard(buffer.get(), gtk_widget_get_primary_clipboard(this->xournalWidget));

    this->initializeEditionAt(x, y);

    {  // Get cursor blinking settings
        GtkSettings* settings = gtk_widget_get_settings(this->xournalWidget);
        g_object_get(settings, "gtk-cursor-blink", &this->cursorBlink, nullptr);
        if (this->cursorBlink) {
            int tmp = 0;
            g_object_get(settings, "gtk-cursor-blink-time", &tmp, nullptr);
            xoj_assert(tmp >= 0);
            auto cursorBlinkingPeriod = static_cast<unsigned int>(tmp);
            this->cursorBlinkingTimeOn = cursorBlinkingPeriod * CURSOR_ON_MULTIPLIER / CURSOR_DIVIDER;
            this->cursorBlinkingTimeOff = cursorBlinkingPeriod - this->cursorBlinkingTimeOn;
        }
    }

    gtk_im_context_set_client_widget(this->imContext.get(), this->xournalWidget);
    g_signal_connect(this->imContext.get(), "commit", G_CALLBACK(iMCommitCallback), this);
    g_signal_connect(this->imContext.get(), "preedit-changed", G_CALLBACK(iMPreeditChangedCallback), this);
    g_signal_connect(this->imContext.get(), "retrieve-surrounding", G_CALLBACK(iMRetrieveSurroundingCallback), this);
    g_signal_connect(this->imContext.get(), "delete-surrounding", G_CALLBACK(imDeleteSurroundingCallback), this);
    setIMFocus(gtk_widget_has_focus(this->xournalWidget));

    if (this->originalTextElement) {
        // If editing a preexisting text, put the cursor at the right location
        this->mousePressed(x, y);
    } else if (this->cursorBlink) {
        blinkCallback(this);
    } else {
        this->cursorVisible = true;
    }

    this->initializeTextEditHistory();

    this->moveIcon = [&]() {
        auto icon = std::make_unique<FlyingClickableIcon>(control->getWindow(), MOVE_ICON_NAME,
                                                          FlyingClickableIcon::Anchor::SOUTH_EAST);

        GtkWidget* w = icon->getWidget();

        gtk_widget_add_css_class(w, "TL");
        GtkGesture* drag = gtk_gesture_drag_new();
        gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(drag));

        icon->addSignal(G_OBJECT(drag), g_signal_connect(drag, "drag-begin",
                                                         G_CALLBACK(+[](GtkGestureDrag*, gdouble, gdouble, gpointer p) {
                                                             static_cast<TextEditor*>(p)->prepareTextEditHistory();
                                                         }),
                                                         this));
        icon->addSignal(
                G_OBJECT(drag),
                g_signal_connect(drag, "drag-update",
                                 G_CALLBACK(+[](GtkGestureDrag*, gdouble offsetX, gdouble offsetY, gpointer p) {
                                     // Warning: because the icon is moved, the parameters offsetX and offsetY
                                     // are NOT relative to the starting point, but rather to the last update's
                                     // position.
                                     auto* self = static_cast<TextEditor*>(p);
                                     if (!self->viewPool->empty()) {
                                         // We use the first view as the main view
                                         auto* text = self->getTextElement();
                                         const auto zoom = self->viewPool->front().getZoom();
                                         const xoj::util::Point<double> move(offsetX / zoom, offsetY / zoom);
                                         auto newBox = self->previousBoundingBox;
                                         newBox.translate(move.x, move.y);
                                         if (newBox.minX > 0 && newBox.maxX < self->page->getWidth() &&
                                             newBox.minY > 0 && newBox.maxY < self->page->getHeight()) {
                                             // The text stays entirely in the page
                                             text->move(move.x, move.y);
                                             self->repaintEditor(true);
                                         }
                                     }
                                 }),
                                 this));
        icon->addSignal(G_OBJECT(drag), g_signal_connect(drag, "drag-end",
                                                         G_CALLBACK(+[](GtkGestureDrag*, gdouble, gdouble, gpointer p) {
                                                             static_cast<TextEditor*>(p)->recordTextEditHistory();
                                                         }),
                                                         this));
        return icon;
    }();
    this->extendIcon = [&]() {
        auto icon = std::make_unique<FlyingClickableIcon>(control->getWindow(), EXTEND_ICON_NAME,
                                                          FlyingClickableIcon::Anchor::SOUTH_WEST);

        GtkWidget* w = icon->getWidget();

        gtk_widget_add_css_class(w, "TR");
        GtkGesture* drag = gtk_gesture_drag_new();
        gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(drag));

        icon->addSignal(G_OBJECT(drag),
                        g_signal_connect(drag, "drag-begin",
                                         G_CALLBACK(+[](GtkGestureDrag*, gdouble startX, gdouble startY, gpointer p) {
                                             auto* self = static_cast<TextEditor*>(p);
                                             self->prepareTextEditHistory();
                                             if (self->currentWrapWidth == Text::NO_WRAP) {
                                                 self->currentWrapWidth = self->previousBoundingBox.getWidth();
                                             }
                                         }),
                                         this));
        icon->addSignal(G_OBJECT(drag),
                        g_signal_connect(drag, "drag-update",
                                         G_CALLBACK(+[](GtkGestureDrag*, gdouble offsetX, gdouble offsetY, gpointer p) {
                                             // Warning: because the icon is moved, the parameters offsetX and offsetY
                                             // are NOT relative to the starting point, but rather to the last update's
                                             // position.
                                             auto* self = static_cast<TextEditor*>(p);
                                             if (self->viewPool->empty()) {
                                                 // We use the first view as the main view. Return if there is none.
                                                 return;
                                             }
                                             auto o = xoj::util::Point<double>(offsetX, offsetY) /
                                                      self->viewPool->front().getZoom();
                                             auto wrapVector =
                                                     self->getTextElement()->getTransformation().applyToVector(
                                                             {self->currentWrapWidth, 0});
                                             double len = wrapVector.distance({0, 0});
                                             /// signed length of the projection of the offset onto the wrap vector
                                             double ps = (wrapVector.x * o.x + wrapVector.y * o.y) / len;
                                             if (ps <= -len) {
                                                 // This means non-positive wrapping width
                                                 return;
                                             }
                                             double ratio = 1. + ps / len;
                                             auto newWrapPos = wrapVector * ratio + self->getTextElement()->getOrigin();
                                             if (newWrapPos.x < 0 || newWrapPos.x > self->page->getWidth() ||
                                                 newWrapPos.y < 0 || newWrapPos.y > self->page->getHeight()) {
                                                 // The wrapping handle lands out of the page
                                                 return;
                                             }

                                             // The move is valid
                                             self->currentWrapWidth *= ratio;
                                             self->layoutStatus = LayoutStatus::NEEDS_PARAMETERS_UPDATE;
                                             self->repaintEditor(true);
                                         }),
                                         this));
        icon->addSignal(G_OBJECT(drag),
                        g_signal_connect(drag, "drag-end",
                                         G_CALLBACK(+[](GtkGestureDrag*, gdouble offsetX, gdouble offsetY, gpointer p) {
                                             auto* self = static_cast<TextEditor*>(p);
                                             self->textElement->setWrap(self->currentWrapWidth);
                                             self->recordTextEditHistory();
                                         }),
                                         this));
        icon->addSignal(G_OBJECT(drag),
                        g_signal_connect(drag, "cancel", G_CALLBACK(+[](GtkGesture*, GdkEventSequence*, gpointer p) {
                                             auto* self = static_cast<TextEditor*>(p);
                                             self->currentWrapWidth = self->textElement->getWrap();
                                             self->layoutStatus = LayoutStatus::NEEDS_PARAMETERS_UPDATE;
                                             self->repaintEditor(true);
                                         }),
                                         this));
        // Move both icons when scrolling/zooming
        auto cb = G_CALLBACK(+[](GtkAdjustment*, gpointer p) { static_cast<TextEditor*>(p)->updateDraggableIcons(); });
        auto* hadj = G_OBJECT(gtk_scrollable_get_hadjustment(GTK_SCROLLABLE(xournalWidget)));
        icon->addSignal(hadj, g_signal_connect(hadj, "value-changed", cb, this));
        icon->addSignal(hadj, g_signal_connect(hadj, "changed", cb, this));
        auto* vadj = G_OBJECT(gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(xournalWidget)));
        icon->addSignal(vadj, g_signal_connect(vadj, "value-changed", cb, this));
        icon->addSignal(vadj, g_signal_connect(vadj, "changed", cb, this));
        return icon;
    }();
}

TextEditor::~TextEditor() {
    // Any clipboard read still in flight must not touch this editor anymore
    g_cancellable_cancel(this->pasteCancellable.get());

    setIMFocus(false);
    gtk_im_context_set_client_widget(this->imContext.get(), nullptr);

    this->xournalWidget = nullptr;
    control->setCopyCutEnabled(false);

    this->contentsChanged(true);

    finalizeEdition();
    this->control->undoRedoChanged();
}

auto TextEditor::getViewPool() const -> const std::shared_ptr<xoj::util::DispatchPool<xoj::view::TextEditionView>>& {
    return viewPool;
}

void TextEditor::onViewCreation() const {
    this->updateDraggableIcons();  // The icons are placed on the first view. The view must have been created for that
}

auto TextEditor::getTextElement() const -> Text* { return this->textElement.get(); }

bool TextEditor::bufferEmpty() const { return gtk_text_buffer_get_char_count(this->buffer.get()) == 0; }

void TextEditor::replaceBufferContent(const std::string& text) {
    gtk_text_buffer_set_text(this->buffer.get(), text.c_str(), -1);
    this->applyModelStylesToBuffer();
    this->typingFont.reset();
    this->typingColor.reset();
    this->typingAttributes.reset();

    GtkTextIter first = {nullptr};
    gtk_text_buffer_get_iter_at_offset(this->buffer.get(), &first, 0);
    gtk_text_buffer_place_cursor(this->buffer.get(), &first);
    this->layoutStatus = LayoutStatus::NEEDS_COMPLETE_UPDATE;
    this->cursorBox = computeCursorBox();
    this->updateFormattingActions();
}

auto TextEditor::captureTextEditState() const -> TextEditState {
    TextEditState state;
    state.text = this->textElement->getText();
    state.styleRuns = this->textElement->serializeStyleRuns();
    state.font = this->textElement->getFont();
    state.color = this->textElement->getColor();
    state.wrapWidth = this->textElement->getWrap();
    state.alignment = static_cast<int>(static_cast<TextAlignment::Value>(this->textElement->getAlign()));
    state.justify = this->textElement->getJustify();
    state.typingFont = this->typingFont;
    state.typingColor = this->typingColor;
    state.typingAttributes = this->typingAttributes;

    const GtkTextIter cursor = getIteratorAtCursor(this->buffer.get());
    GtkTextIter selectionBound;
    gtk_text_buffer_get_iter_at_mark(this->buffer.get(), &selectionBound,
                                     gtk_text_buffer_get_selection_bound(this->buffer.get()));
    state.cursorOffset = static_cast<size_t>(getByteOffsetOfIterator(cursor));
    state.selectionBoundOffset = static_cast<size_t>(getByteOffsetOfIterator(selectionBound));
    state.origin = this->textElement->getOrigin();
    return state;
}

void TextEditor::restoreTextEditState(const TextEditState& state) {
    this->restoringTextEditHistory = true;

    this->textElement->setText(state.text);
    this->textElement->setFont(state.font);
    if (state.styleRuns.empty()) {
        this->textElement->setStyleRuns({});
    } else {
        this->textElement->deserializeStyleRuns(state.styleRuns);
    }
    this->textElement->setColor(state.color);
    this->textElement->setWrap(state.wrapWidth);
    this->currentWrapWidth = state.wrapWidth;
    this->textElement->setAlignment(TextAlignment(static_cast<TextAlignment::Value>(state.alignment)));
    this->textElement->setJustify(state.justify);
    const auto delta = state.origin - this->textElement->getOrigin();
    if (delta.x != 0.0 || delta.y != 0.0) {
        this->textElement->move(delta.x, delta.y);
    }

    gtk_text_buffer_set_text(this->buffer.get(), state.text.c_str(), -1);
    this->applyModelStylesToBuffer();
    this->typingFont = state.typingFont;
    this->typingColor = state.typingColor;
    this->typingAttributes = state.typingAttributes;

    const auto clampOffset = [&state](size_t offset) {
        return static_cast<int>(std::min(offset, state.text.size()));
    };
    GtkTextIter cursor = getIteratorAtByteOffset(this->buffer.get(), clampOffset(state.cursorOffset));
    GtkTextIter selectionBound = getIteratorAtByteOffset(this->buffer.get(), clampOffset(state.selectionBoundOffset));
    gtk_text_buffer_select_range(this->buffer.get(), &cursor, &selectionBound);

    this->control->setCopyCutEnabled(gtk_text_buffer_get_has_selection(this->buffer.get()));
    this->layoutStatus = LayoutStatus::NEEDS_COMPLETE_UPDATE;
    this->computeVirtualCursorPosition();
    this->updateFormattingActions();
    this->repaintEditor(true);

    this->restoringTextEditHistory = false;
}

void TextEditor::initializeTextEditHistory() {
    this->textEditHistory.clear();
    this->textEditHistory.emplace_back(this->captureTextEditState());
    this->textEditHistoryIndex = 0;
    this->updateTextEditUndoActions();
}

void TextEditor::prepareTextEditHistory() {
    if (this->restoringTextEditHistory || this->textEditHistory.empty()) {
        return;
    }

    const auto current = this->captureTextEditState();
    auto& currentHistoryState = this->textEditHistory[this->textEditHistoryIndex];
    currentHistoryState.cursorOffset = current.cursorOffset;
    currentHistoryState.selectionBoundOffset = current.selectionBoundOffset;
}

void TextEditor::recordTextEditHistory() {
    if (this->restoringTextEditHistory || this->textEditHistory.empty()) {
        return;
    }

    const auto current = this->captureTextEditState();
    const auto sameFont = [](const XojFont& lhs, const XojFont& rhs) {
        return lhs.getName() == rhs.getName() && lhs.getSize() == rhs.getSize();
    };
    const auto sameOptionalFont = [&sameFont](const std::optional<XojFont>& lhs,
                                               const std::optional<XojFont>& rhs) {
        if (lhs.has_value() != rhs.has_value()) {
            return false;
        }
        return !lhs || sameFont(*lhs, *rhs);
    };
    const auto sameState = [&sameFont, &sameOptionalFont](const TextEditState& lhs, const TextEditState& rhs) {
        return lhs.text == rhs.text && lhs.styleRuns == rhs.styleRuns && sameFont(lhs.font, rhs.font) &&
               lhs.color == rhs.color && lhs.wrapWidth == rhs.wrapWidth && lhs.alignment == rhs.alignment &&
               lhs.justify == rhs.justify && sameOptionalFont(lhs.typingFont, rhs.typingFont) &&
               lhs.typingColor == rhs.typingColor && lhs.typingAttributes == rhs.typingAttributes &&
               lhs.cursorOffset == rhs.cursorOffset && lhs.selectionBoundOffset == rhs.selectionBoundOffset &&
               lhs.origin == rhs.origin;
    };

    if (sameState(this->textEditHistory[this->textEditHistoryIndex], current)) {
        this->updateTextEditUndoActions();
        return;
    }

    if (this->textEditHistoryIndex + 1 < this->textEditHistory.size()) {
        this->textEditHistory.erase(this->textEditHistory.begin() +
                                            static_cast<std::ptrdiff_t>(this->textEditHistoryIndex + 1),
                                    this->textEditHistory.end());
    }

    this->textEditHistory.emplace_back(current);
    this->textEditHistoryIndex = this->textEditHistory.size() - 1;

    if (this->textEditHistory.size() > MAX_TEXT_EDIT_HISTORY) {
        const auto removeCount = this->textEditHistory.size() - MAX_TEXT_EDIT_HISTORY;
        this->textEditHistory.erase(this->textEditHistory.begin(),
                                    this->textEditHistory.begin() + static_cast<std::ptrdiff_t>(removeCount));
        this->textEditHistoryIndex -= removeCount;
    }

    this->updateTextEditUndoActions();
}

void TextEditor::beginTextEditHistoryGroup() {
    this->prepareTextEditHistory();
    ++this->textEditHistoryGroupDepth;
}

void TextEditor::endTextEditHistoryGroup() {
    if (this->textEditHistoryGroupDepth == 0) {
        return;
    }

    --this->textEditHistoryGroupDepth;
    if (this->textEditHistoryGroupDepth == 0) {
        this->recordTextEditHistory();
    }
}

void TextEditor::updateTextEditUndoActions() const {
    auto* undoRedo = this->control->getUndoRedoHandler();
    auto* actionDb = this->control->getActionDatabase();
    actionDb->enableAction(Action::UNDO, undoRedo->canUndo() || this->canUndoTextEdit());
    actionDb->enableAction(Action::REDO, undoRedo->canRedo() || this->canRedoTextEdit());
}

auto TextEditor::canUndoTextEdit() const -> bool {
    return !this->textEditHistory.empty() && this->textEditHistoryIndex > 0;
}

auto TextEditor::canRedoTextEdit() const -> bool {
    return !this->textEditHistory.empty() && this->textEditHistoryIndex + 1 < this->textEditHistory.size();
}

auto TextEditor::undoTextEdit() -> bool {
    if (!this->canUndoTextEdit()) {
        return false;
    }

    --this->textEditHistoryIndex;
    this->restoreTextEditState(this->textEditHistory[this->textEditHistoryIndex]);
    this->updateTextEditUndoActions();
    return true;
}

auto TextEditor::redoTextEdit() -> bool {
    if (!this->canRedoTextEdit()) {
        return false;
    }

    ++this->textEditHistoryIndex;
    this->restoreTextEditState(this->textEditHistory[this->textEditHistoryIndex]);
    this->updateTextEditUndoActions();
    return true;
}

GtkTextTag* TextEditor::getFontTag(const XojFont& font) {
    const std::string key = font.asString();
    if (const auto it = this->fontTags.find(key); it != this->fontTags.end()) {
        return it->second;
    }

    GtkTextTag* tag = gtk_text_buffer_create_tag(this->buffer.get(), nullptr, "font", key.c_str(), nullptr);
    xoj_assert(tag != nullptr);
    g_object_set_qdata_full(
            G_OBJECT(tag), fontTagQuark(), new XojFont(font), +[](gpointer p) { delete static_cast<XojFont*>(p); });
    this->fontTags.emplace(key, tag);
    return tag;
}

GtkTextTag* TextEditor::getColorTag(Color color) {
    const auto key = static_cast<uint32_t>(color);
    if (const auto it = this->colorTags.find(key); it != this->colorTags.end()) {
        return it->second;
    }

    const auto rgba = Util::argb_to_GdkRGBA(color);
    GtkTextTag* tag = gtk_text_buffer_create_tag(this->buffer.get(), nullptr, "foreground-rgba", &rgba, nullptr);
    xoj_assert(tag != nullptr);
    g_object_set_qdata_full(
            G_OBJECT(tag), colorTagQuark(), new Color(color), +[](gpointer p) { delete static_cast<Color*>(p); });
    this->colorTags.emplace(key, tag);
    return tag;
}

GtkTextTag* TextEditor::getAttributeTag(uint32_t attributes, const XojFont& font) {
    const auto key = std::to_string(attributes) + ":" + font.asString();
    if (const auto it = this->attributeTags.find(key); it != this->attributeTags.end()) {
        return it->second;
    }

    auto* tag = gtk_text_buffer_create_tag(
            this->buffer.get(), nullptr, "underline",
            attributes & Text::UNDERLINE ? PANGO_UNDERLINE_SINGLE : PANGO_UNDERLINE_NONE, "strikethrough",
            static_cast<gboolean>((attributes & Text::STRIKETHROUGH) != 0), "rise",
            static_cast<int>(Text::scriptRise(attributes, font.getSize()) * PANGO_SCALE), "scale",
            attributes & (Text::SUPERSCRIPT | Text::SUBSCRIPT) ? 0.75 : 1.0, nullptr);
    g_object_set_qdata(G_OBJECT(tag), attrTagQuark(), GUINT_TO_POINTER(attributes + 1));
    this->attributeTags.emplace(key, tag);
    return tag;
}

auto TextEditor::getAttributesAtIterator(const GtkTextIter& iter) const -> uint32_t {
    GtkTextIter lookup = iter;
    if (gtk_text_iter_is_end(&lookup) && !gtk_text_iter_is_start(&lookup)) {
        gtk_text_iter_backward_char(&lookup);
    }

    uint32_t attributes = 0;
    GSList* tags = gtk_text_iter_get_tags(&lookup);
    for (GSList* item = tags; item != nullptr; item = item->next) {
        auto* tag = GTK_TEXT_TAG(item->data);
        if (auto* raw = g_object_get_qdata(G_OBJECT(tag), attrTagQuark())) {
            attributes |= static_cast<uint32_t>(GPOINTER_TO_UINT(raw) - 1);
            continue;
        }
        if (g_object_get_qdata(G_OBJECT(tag), fontTagQuark()) || g_object_get_qdata(G_OBJECT(tag), colorTagQuark())) {
            continue;
        }
        // Also accept GTK rich-text clipboard tags, which do not carry our marker.
        gboolean underlineSet = false;
        gboolean strikeSet = false;
        gboolean riseSet = false;
        PangoUnderline underline = PANGO_UNDERLINE_NONE;
        gboolean strike = false;
        int rise = 0;
        g_object_get(tag, "underline-set", &underlineSet, "underline", &underline, "strikethrough-set", &strikeSet,
                     "strikethrough", &strike, "rise-set", &riseSet, "rise", &rise, nullptr);
        if (underlineSet) {
            attributes = Text::withAttribute(attributes, Text::UNDERLINE, underline != PANGO_UNDERLINE_NONE);
        }
        if (strikeSet) {
            attributes = Text::withAttribute(attributes, Text::STRIKETHROUGH, strike);
        }
        if (riseSet) {
            attributes &= ~(Text::SUPERSCRIPT | Text::SUBSCRIPT);
            if (rise != 0) {
                attributes |= rise > 0 ? Text::SUPERSCRIPT : Text::SUBSCRIPT;
            }
        }
    }
    g_slist_free(tags);
    return attributes;
}

auto TextEditor::currentAttribute(Text::InlineAttribute attribute) const -> bool {
    GtkTextIter start;
    GtkTextIter end;
    if (!gtk_text_buffer_get_selection_bounds(this->buffer.get(), &start, &end)) {
        const auto attributes =
                this->typingAttributes.value_or(this->getAttributesAtIterator(getIteratorAtCursor(this->buffer.get())));
        return (attributes & attribute) != 0;
    }

    GtkTextIter iter = start;
    while (gtk_text_iter_compare(&iter, &end) < 0) {
        if (!(this->getAttributesAtIterator(iter) & attribute)) {
            return false;
        }
        if (!gtk_text_iter_forward_to_tag_toggle(&iter, nullptr)) {
            break;
        }
    }
    return true;
}

void TextEditor::setAttribute(Text::InlineAttribute attribute, bool enabled) {
    this->prepareTextEditHistory();

    size_t start = 0;
    size_t end = 0;
    if (getSelectionByteRange(start, end)) {
        formatSelection([&](size_t selectionStart, size_t selectionEnd) {
            this->textElement->setAttribute(selectionStart, selectionEnd, attribute, enabled);
        });
        return;
    }

    const auto attributes =
            this->typingAttributes.value_or(this->getAttributesAtIterator(getIteratorAtCursor(this->buffer.get())));
    this->typingAttributes = Text::withAttribute(attributes, attribute, enabled);
    this->updateFormattingActions();
    this->recordTextEditHistory();
}

auto TextEditor::getFontAtIterator(const GtkTextIter& iter) const -> XojFont {
    GtkTextIter lookup = iter;
    if (gtk_text_iter_is_end(&lookup) && !gtk_text_iter_is_start(&lookup)) {
        gtk_text_iter_backward_char(&lookup);
    }

    XojFont result = this->textElement->getFont();
    GSList* tags = gtk_text_iter_get_tags(&lookup);
    for (GSList* item = tags; item != nullptr; item = item->next) {
        auto* tag = GTK_TEXT_TAG(item->data);
        if (const auto* font = static_cast<const XojFont*>(g_object_get_qdata(G_OBJECT(tag), fontTagQuark()))) {
            result = *font;
            continue;
        }
        if (g_object_get_qdata(G_OBJECT(tag), colorTagQuark()) || g_object_get_qdata(G_OBJECT(tag), attrTagQuark())) {
            continue;
        }

        PangoFontDescription* tagDescription = nullptr;
        g_object_get(tag, "font-desc", &tagDescription, nullptr);
        const bool hasFont = tagDescription && pango_font_description_get_set_fields(tagDescription) != 0;
        if (tagDescription) {
            pango_font_description_free(tagDescription);
        }
        if (hasFont) {
            gchar* fontDescription = nullptr;
            g_object_get(tag, "font", &fontDescription, nullptr);
            if (fontDescription != nullptr) {
                XojFont tagFont(fontDescription);
                if (!tagFont.getName().empty() && std::isfinite(tagFont.getSize()) && tagFont.getSize() > 0) {
                    result = std::move(tagFont);
                }
                g_free(fontDescription);
            }
        }
    }
    g_slist_free(tags);
    return result;
}

auto TextEditor::getColorAtIterator(const GtkTextIter& iter) const -> std::optional<Color> {
    GtkTextIter lookup = iter;
    if (gtk_text_iter_is_end(&lookup) && !gtk_text_iter_is_start(&lookup)) {
        gtk_text_iter_backward_char(&lookup);
    }

    GSList* tags = gtk_text_iter_get_tags(&lookup);
    for (GSList* item = tags; item != nullptr; item = item->next) {
        auto* tag = GTK_TEXT_TAG(item->data);
        if (const auto* col = static_cast<const Color*>(g_object_get_qdata(G_OBJECT(tag), colorTagQuark()))) {
            const Color result = *col;
            g_slist_free(tags);
            return result;
        }
    }
    g_slist_free(tags);
    return std::nullopt;
}

void TextEditor::clearFontTags() {
    GtkTextIter start;
    GtkTextIter end;
    gtk_text_buffer_get_bounds(this->buffer.get(), &start, &end);
    gtk_text_buffer_remove_all_tags(this->buffer.get(), &start, &end);
}

void TextEditor::applyModelStylesToBuffer() {
    this->clearFontTags();

    for (const auto& run: this->textElement->getStyleRuns()) {
        GtkTextIter start = getIteratorAtByteOffset(this->buffer.get(), static_cast<int>(run.start));
        GtkTextIter end = getIteratorAtByteOffset(this->buffer.get(), static_cast<int>(run.end));
        gtk_text_buffer_apply_tag(this->buffer.get(), this->getFontTag(run.font), &start, &end);
        if (run.color) {
            gtk_text_buffer_apply_tag(this->buffer.get(), this->getColorTag(*run.color), &start, &end);
        }
        if (run.attributes) {
            gtk_text_buffer_apply_tag(this->buffer.get(), this->getAttributeTag(run.attributes, run.font), &start,
                                      &end);
        }
    }
}

void TextEditor::applyTypingFont(size_t start, size_t end) {
    if ((!this->typingFont && !this->typingColor && !this->typingAttributes) || start >= end) {
        return;
    }

    GtkTextIter begin = getIteratorAtByteOffset(this->buffer.get(), static_cast<int>(start));
    GtkTextIter finish = getIteratorAtByteOffset(this->buffer.get(), static_cast<int>(end));
    if (this->typingFont) {
        gtk_text_buffer_apply_tag(this->buffer.get(), this->getFontTag(*this->typingFont), &begin, &finish);
    }
    if (this->typingColor) {
        gtk_text_buffer_apply_tag(this->buffer.get(), this->getColorTag(*this->typingColor), &begin, &finish);
    }
    if (this->typingAttributes) {
        // Remove inherited tags as well: disabling a style must affect newly typed text.
        for (const auto& [key, tag]: this->attributeTags) {
            gtk_text_buffer_remove_tag(this->buffer.get(), tag, &begin, &finish);
        }
        const auto font = this->typingFont.value_or(this->getFontAtIterator(begin));
        gtk_text_buffer_apply_tag(this->buffer.get(), this->getAttributeTag(*this->typingAttributes, font), &begin,
                                  &finish);
    }
}

auto TextEditor::getSelectionByteRange(size_t& start, size_t& end) const -> bool {
    GtkTextIter selectionStart;
    GtkTextIter selectionEnd;
    if (!gtk_text_buffer_get_selection_bounds(this->buffer.get(), &selectionStart, &selectionEnd)) {
        return false;
    }

    // GtkTextIter line indexes are byte indexes, but computing the absolute
    // position by walking lines is easy to get wrong at an end iterator. The
    // selection is formatted infrequently, so use the exact UTF-8 slices here
    // and keep the faster iterator conversion for the per-character editor
    // synchronization path.
    GtkTextIter bufferStart;
    gtk_text_buffer_get_start_iter(this->buffer.get(), &bufferStart);
    const auto beforeSelection =
            xoj::util::OwnedCString::assumeOwnership(gtk_text_iter_get_slice(&bufferStart, &selectionStart));
    const auto selectedText =
            xoj::util::OwnedCString::assumeOwnership(gtk_text_iter_get_slice(&selectionStart, &selectionEnd));
    const auto byteLength = [](const xoj::util::OwnedCString& text) -> size_t {
        return text.get() == nullptr ? 0 : std::strlen(text.get());
    };
    start = byteLength(beforeSelection);
    end = start + byteLength(selectedText);
    return start < end;
}

auto TextEditor::currentFontAttribute(bool bold) const -> bool {
    GtkTextIter start;
    GtkTextIter end;
    if (!gtk_text_buffer_get_selection_bounds(this->buffer.get(), &start, &end)) {
        const auto font = this->typingFont.value_or(this->getFontAtIterator(getIteratorAtCursor(this->buffer.get())));
        return bold ? Text::isBold(font) : Text::isItalic(font);
    }

    bool hasCharacters = false;
    bool allMatch = true;
    GtkTextIter iter = start;
    while (gtk_text_iter_compare(&iter, &end) < 0) {
        hasCharacters = true;
        const auto font = this->getFontAtIterator(iter);
        allMatch = allMatch && (bold ? Text::isBold(font) : Text::isItalic(font));
        if (!allMatch || !gtk_text_iter_forward_to_tag_toggle(&iter, nullptr)) {
            break;
        }
    }
    return hasCharacters && allMatch;
}

void TextEditor::updateFormattingActions() const {
    auto* db = this->control->getActionDatabase();
    // Smart Select also opens this editor without switching the active tool.
    for (auto action: {Action::TEXT_BOLD, Action::TEXT_ITALIC, Action::TEXT_UNDERLINE, Action::TEXT_STRIKETHROUGH,
                       Action::TEXT_SUPERSCRIPT, Action::TEXT_SUBSCRIPT}) {
        db->enableAction(action, true);
    }
    db->setActionState(Action::TEXT_BOLD, this->currentFontAttribute(true));
    db->setActionState(Action::TEXT_ITALIC, this->currentFontAttribute(false));
    db->setActionState(Action::TEXT_UNDERLINE, this->currentAttribute(Text::UNDERLINE));
    db->setActionState(Action::TEXT_STRIKETHROUGH, this->currentAttribute(Text::STRIKETHROUGH));
    db->setActionState(Action::TEXT_SUPERSCRIPT, this->currentAttribute(Text::SUPERSCRIPT));
    db->setActionState(Action::TEXT_SUBSCRIPT, this->currentAttribute(Text::SUBSCRIPT));
}

void TextEditor::formatSelection(const std::function<void(size_t, size_t)>& formatter) {
    this->prepareTextEditHistory();

    size_t start = 0;
    size_t end = 0;
    if (!getSelectionByteRange(start, end)) {
        return;
    }

    this->updateTextElementContent();
    formatter(start, end);
    this->applyModelStylesToBuffer();
    this->typingFont.reset();
    this->typingAttributes.reset();
    this->updateFormattingActions();
    this->layoutStatus = LayoutStatus::NEEDS_COMPLETE_UPDATE;
    this->repaintEditor(true);
    this->recordTextEditHistory();
}

void TextEditor::setColor(Color color) {
    this->prepareTextEditHistory();

    size_t start = 0;
    size_t end = 0;
    if (getSelectionByteRange(start, end)) {
        this->typingColor = color;
        formatSelection([&](size_t selectionStart, size_t selectionEnd) {
            this->textElement->setColorRange(selectionStart, selectionEnd, color);
        });
        return;
    }

    this->updateTextElementContent();
    this->textElement->setColor(color);
    this->applyModelStylesToBuffer();
    this->typingColor.reset();
    repaintEditor(false);
    this->recordTextEditHistory();
}

void TextEditor::setFont(XojFont font) {
    this->prepareTextEditHistory();

    size_t start = 0;
    size_t end = 0;
    if (getSelectionByteRange(start, end)) {
        formatSelection([&](size_t selectionStart, size_t selectionEnd) {
            this->textElement->setFontRange(selectionStart, selectionEnd, font);
        });
        return;
    }

    this->textElement->setFont(font);
    this->typingFont = std::move(font);
    this->applyModelStylesToBuffer();
    this->updateFormattingActions();
    afterFontChange();
    this->recordTextEditHistory();
}

void TextEditor::setBold(bool bold) {
    this->prepareTextEditHistory();

    size_t start = 0;
    size_t end = 0;
    if (getSelectionByteRange(start, end)) {
        formatSelection([&](size_t selectionStart, size_t selectionEnd) {
            this->textElement->setBold(selectionStart, selectionEnd, bold);
        });
        return;
    }

    this->typingFont = Text::withBold(this->getFontAtIterator(getIteratorAtCursor(this->buffer.get())), bold);
    this->updateFormattingActions();
    this->recordTextEditHistory();
}

void TextEditor::setItalic(bool italic) {
    this->prepareTextEditHistory();

    size_t start = 0;
    size_t end = 0;
    if (getSelectionByteRange(start, end)) {
        formatSelection([&](size_t selectionStart, size_t selectionEnd) {
            this->textElement->setItalic(selectionStart, selectionEnd, italic);
        });
        return;
    }

    this->typingFont = Text::withItalic(this->getFontAtIterator(getIteratorAtCursor(this->buffer.get())), italic);
    this->updateFormattingActions();
    this->recordTextEditHistory();
}

void TextEditor::setFontSize(double size) {
    if (!std::isfinite(size) || size <= 0) {
        return;
    }

    this->prepareTextEditHistory();

    size_t start = 0;
    size_t end = 0;
    if (getSelectionByteRange(start, end)) {
        formatSelection([&](size_t selectionStart, size_t selectionEnd) {
            this->textElement->setFontSize(selectionStart, selectionEnd, size);
        });
        return;
    }

    this->typingFont = Text::withSize(this->getFontAtIterator(getIteratorAtCursor(this->buffer.get())), size);
    this->updateFormattingActions();
    this->recordTextEditHistory();
}

void TextEditor::adjustFontSize(double delta) {
    if (!std::isfinite(delta)) {
        return;
    }

    this->prepareTextEditHistory();

    size_t start = 0;
    size_t end = 0;
    if (getSelectionByteRange(start, end)) {
        formatSelection([&](size_t selectionStart, size_t selectionEnd) {
            this->textElement->adjustFontSize(selectionStart, selectionEnd, delta);
        });
        return;
    }

    const auto currentFont = this->getFontAtIterator(getIteratorAtCursor(this->buffer.get()));
    this->typingFont = Text::withSize(currentFont, std::max(1.0, currentFont.getSize() + delta));
    this->updateFormattingActions();
    this->recordTextEditHistory();
}

void TextEditor::setAlignment(TextAlignment al) {
    this->prepareTextEditHistory();
    this->textElement->setAlignment(al);
    this->layoutStatus = LayoutStatus::NEEDS_PARAMETERS_UPDATE;
    repaintEditor(true);  // The size may change if the text overflows
    this->recordTextEditHistory();
}

void TextEditor::setJustify(bool justify) {
    this->prepareTextEditHistory();
    this->textElement->setJustify(justify);
    this->layoutStatus = LayoutStatus::NEEDS_PARAMETERS_UPDATE;
    repaintEditor(true);
    this->recordTextEditHistory();
}

void TextEditor::afterFontChange() {
    this->textElement->updatePangoFont(this->layout.get());
    this->layoutStatus = LayoutStatus::NEEDS_COMPLETE_UPDATE;
    this->computeVirtualCursorPosition();
    this->repaintEditor();
}

void TextEditor::iMCommitCallback(GtkIMContext* context, const gchar* str, TextEditor* te) {
    te->beginTextEditHistoryGroup();
    gtk_text_buffer_begin_user_action(te->buffer.get());

    bool hadSelection = gtk_text_buffer_get_has_selection(te->buffer.get());
    if (hadSelection) {
        gtk_text_buffer_delete_selection(te->buffer.get(), true, true);
        te->control->setCopyCutEnabled(false);
    }

    const size_t insertionStart = static_cast<size_t>(getByteOffsetOfCursor(te->buffer.get()));
    bool inserted = false;

    if (!strcmp(str, "\n")) {
        if (!gtk_text_buffer_insert_interactive_at_cursor(te->buffer.get(), "\n", 1, true)) {
            gtk_widget_error_bell(te->xournalWidget);
        } else {
            inserted = true;
        }
    } else {
        if (!hadSelection && te->cursorOverwrite) {
            auto insert = getIteratorAtCursor(te->buffer.get());
            if (!gtk_text_iter_ends_line(&insert)) {
                te->deleteFromCursor(GTK_DELETE_CHARS, 1);
            }
        }

        if (!gtk_text_buffer_insert_interactive_at_cursor(te->buffer.get(), str, -1, true)) {
            gtk_widget_error_bell(te->xournalWidget);
        } else {
            inserted = true;
        }
    }

    if (inserted) {
        te->applyTypingFont(insertionStart, insertionStart + strlen(str));
    }

    gtk_text_buffer_end_user_action(te->buffer.get());
    te->contentsChanged();
    te->endTextEditHistoryGroup();
    te->repaintEditor();
}

void TextEditor::iMPreeditChangedCallback(GtkIMContext* context, TextEditor* te) {
    xoj::util::OwnedCString str;
    gint cursor_pos = 0;
    GtkTextIter iter = getIteratorAtCursor(te->buffer.get());

    {
        PangoAttrList* attrs = nullptr;
        gtk_im_context_get_preedit_string(context, str.contentReplacer(), &attrs, &cursor_pos);
        if (attrs == nullptr) {
            attrs = pango_attr_list_new();
        }
        te->preeditAttrList.reset(attrs, xoj::util::adopt);
    }

    if (str && str[0] && !gtk_text_iter_can_insert(&iter, true)) {
        /*
         * Keypress events are passed to input method even if cursor position is
         * not editable; so beep here if it's multi-key input sequence, input
         * method will be reset in key-press-event handler.
         */
        gtk_widget_error_bell(te->xournalWidget);
        return;
    }

    te->preeditString = std::move(str);
    te->preeditCursor = cursor_pos;
    te->layoutStatus = LayoutStatus::NEEDS_COMPLETE_UPDATE;
    te->computeVirtualCursorPosition();
    te->repaintEditor();
}

auto TextEditor::iMRetrieveSurroundingCallback(GtkIMContext* context, TextEditor* te) -> bool {
    GtkTextIter start = getIteratorAtCursor(te->buffer.get());
    GtkTextIter end = start;

    gint pos = gtk_text_iter_get_line_index(&start);
    gtk_text_iter_set_line_offset(&start, 0);
    gtk_text_iter_forward_to_line_end(&end);

    auto text = xoj::util::OwnedCString::assumeOwnership(gtk_text_iter_get_slice(&start, &end));
    GtkTextIter anchorIter = start;
    gtk_text_buffer_get_iter_at_mark(te->buffer.get(), &anchorIter,
                                     gtk_text_buffer_get_selection_bound(te->buffer.get()));
    gint anchorPos = pos;
    if (gtk_text_iter_get_line(&anchorIter) == gtk_text_iter_get_line(&start)) {
        anchorPos = gtk_text_iter_get_line_index(&anchorIter);
    } else if (gtk_text_iter_compare(&anchorIter, &start) < 0) {
        anchorPos = 0;
    } else {
        anchorPos = gtk_text_iter_get_line_index(&end);
    }
    gtk_im_context_set_surrounding_with_selection(context, text.get(), -1, pos, anchorPos);

    return true;
}

auto TextEditor::imDeleteSurroundingCallback(GtkIMContext* context, gint offset, gint n_chars, TextEditor* te) -> bool {
    te->prepareTextEditHistory();
    GtkTextIter start = getIteratorAtCursor(te->buffer.get());
    GtkTextIter end = start;

    gtk_text_iter_forward_chars(&start, offset);
    gtk_text_iter_forward_chars(&end, offset + n_chars);

    gtk_text_buffer_delete_interactive(te->buffer.get(), &start, &end, true);

    te->contentsChanged();
    te->repaintEditor();

    return true;
}

auto TextEditor::onKeyPressEvent(const KeyEvent& event) -> bool {

    // IME needs to handle the input first so the candidate window works correctly
    if (event.sourceEvent && gtk_im_context_filter_keypress(this->imContext.get(), event.sourceEvent)) {
        this->needImReset = true;

        GtkTextIter iter = getIteratorAtCursor(this->buffer.get());
        bool canInsert = gtk_text_iter_can_insert(&iter, true);

        if (canInsert) {
            control->getCursor()->setInvisible(true);
        } else {
            this->resetImContext();
        }
        return true;
    }

    return keyBindings.processEvent(this, event);
}

auto TextEditor::onKeyReleaseEvent(const KeyEvent& event) -> bool {
    GtkTextIter iter = getIteratorAtCursor(this->buffer.get());

    if (event.sourceEvent && gtk_text_iter_can_insert(&iter, true) &&
        gtk_im_context_filter_keypress(this->imContext.get(), event.sourceEvent)) {
        this->needImReset = true;
        return true;
    }
    return false;
}

void TextEditor::setIMFocus(bool focused) {
    if (std::exchange(this->imFocused, focused) == focused) {
        return;
    }
    if (focused) {
        gtk_im_context_focus_in(this->imContext.get());
    } else {
        gtk_im_context_focus_out(this->imContext.get());
    }
}

void TextEditor::toggleOverwrite() {
    this->cursorOverwrite = !this->cursorOverwrite;
    repaintCursorAfterChange();
}

/**
 * I know it's a bit rough and duplicated
 * Improve that later on...
 */
void TextEditor::decreaseFontSize() {
    adjustFontSize(-1);
}

void TextEditor::increaseFontSize() {
    adjustFontSize(1);
}

void TextEditor::toggleBoldFace() {
    setBold(!currentFontAttribute(true));
}

void TextEditor::toggleItalicFace() {
    setItalic(!currentFontAttribute(false));
}

void TextEditor::selectAtCursor(TextEditor::SelectType ty) {
    const auto searchFlag = GTK_TEXT_SEARCH_TEXT_ONLY;  // To be used to find double newlines

    // Start from the insertion mark rather than from the current selection
    // bounds.  The latter are not useful for a collapsed selection and, more
    // importantly, can leave the end iterator one character short when a
    // double-click lands at the end of a word.
    GtkTextIter startPos = getIteratorAtCursor(this->buffer.get());
    GtkTextIter endPos = startPos;

    switch (ty) {
        case TextEditor::SelectType::WORD: {
            auto currentPos = getIteratorAtCursor(this->buffer.get());
            if (!gtk_text_iter_inside_word(&currentPos)) {
                // A cursor at the buffer end is not considered "inside" the
                // preceding word by GTK, although it is a valid double-click
                // position for the word immediately before it.
                auto previousPos = currentPos;
                if (gtk_text_iter_backward_char(&previousPos) && gtk_text_iter_inside_word(&previousPos)) {
                    currentPos = previousPos;
                } else {
                    // Do nothing if the cursor is over whitespace.
                    return;
                }
            }

            startPos = currentPos;
            endPos = currentPos;
            gtk_text_iter_backward_word_start(&startPos);
            gtk_text_iter_forward_word_end(&endPos);
            break;
        }
        case TextEditor::SelectType::PARAGRAPH:
            gtk_text_buffer_get_selection_bounds(this->buffer.get(), &startPos, &endPos);
            // Note that a GTK "paragraph" is a line, so there's no nice one-liner.
            // We define a paragraph as text separated by double newlines.
            while (!gtk_text_iter_is_start(&startPos)) {
                // There's no GTK function to go to line start, so do it manually.
                while (!gtk_text_iter_starts_line(&startPos)) {
                    if (!gtk_text_iter_backward_word_start(&startPos)) {
                        break;
                    }
                }
                // Check for paragraph start
                GtkTextIter searchPos = startPos;
                gtk_text_iter_backward_chars(&searchPos, 2);
                if (gtk_text_iter_backward_search(&startPos, "\n\n", searchFlag, nullptr, nullptr, &searchPos)) {
                    break;
                }
                gtk_text_iter_backward_line(&startPos);
            }
            while (!gtk_text_iter_ends_line(&endPos)) {
                gtk_text_iter_forward_to_line_end(&endPos);
                // Check for paragraph end
                GtkTextIter searchPos = endPos;
                gtk_text_iter_forward_chars(&searchPos, 2);
                if (gtk_text_iter_forward_search(&endPos, "\n\n", searchFlag, nullptr, nullptr, &searchPos)) {
                    break;
                }
                gtk_text_iter_forward_line(&endPos);
            }
            break;
        case TextEditor::SelectType::ALL:
            gtk_text_buffer_get_bounds(this->buffer.get(), &startPos, &endPos);
            break;
    }

    gtk_text_buffer_select_range(this->buffer.get(), &startPos, &endPos);
    if (this->mouseDown && ty != TextEditor::SelectType::ALL) {
        this->multiClickAnchor =
                MultiClickAnchor{ty, gtk_text_iter_get_offset(&startPos), gtk_text_iter_get_offset(&endPos)};
    }

    control->setCopyCutEnabled(gtk_text_buffer_get_has_selection(this->buffer.get()));

    // Selection highlighting is handled through Pango attributes
    this->layoutStatus = LayoutStatus::NEEDS_ATTRIBUTES_UPDATE;
    this->repaintEditor(false);
    this->updateFormattingActions();
}

void TextEditor::moveCursor(GtkMovementStep step, int count, bool extendSelection) {
    resetImContext();

    GtkTextIter insert = getIteratorAtCursor(this->buffer.get());
    GtkTextIter newplace = insert;

    bool updateVirtualCursor = true;

    switch (step) {
        case GTK_MOVEMENT_LOGICAL_POSITIONS:  // not used!?
            gtk_text_iter_forward_visible_cursor_positions(&newplace, count);
            break;
        case GTK_MOVEMENT_VISUAL_POSITIONS:
            if (count < 0) {
                gtk_text_iter_backward_cursor_position(&newplace);
            } else {
                gtk_text_iter_forward_cursor_position(&newplace);
            }
            break;

        case GTK_MOVEMENT_WORDS:
            if (count < 0) {
                gtk_text_iter_backward_visible_word_starts(&newplace, -count);
            } else if (count > 0) {
                if (!gtk_text_iter_forward_visible_word_ends(&newplace, count)) {
                    gtk_text_iter_forward_to_line_end(&newplace);
                }
            }
            break;

        case GTK_MOVEMENT_DISPLAY_LINES:
            updateVirtualCursor = false;
            jumpALine(&newplace, count);
            break;

        case GTK_MOVEMENT_PARAGRAPHS:
            if (count > 0) {
                if (!gtk_text_iter_ends_line(&newplace)) {
                    gtk_text_iter_forward_to_line_end(&newplace);
                    --count;
                }
                gtk_text_iter_forward_visible_lines(&newplace, count);
                gtk_text_iter_forward_to_line_end(&newplace);
            } else if (count < 0) {
                if (gtk_text_iter_get_line_offset(&newplace) > 0) {
                    gtk_text_iter_set_line_offset(&newplace, 0);
                }
                gtk_text_iter_forward_visible_lines(&newplace, count);
                gtk_text_iter_set_line_offset(&newplace, 0);
            }
            break;

        case GTK_MOVEMENT_DISPLAY_LINE_ENDS:
        case GTK_MOVEMENT_PARAGRAPH_ENDS:
            if (count > 0) {
                if (!gtk_text_iter_ends_line(&newplace)) {
                    gtk_text_iter_forward_to_line_end(&newplace);
                }
            } else if (count < 0) {
                gtk_text_iter_set_line_offset(&newplace, 0);
            }
            break;

        case GTK_MOVEMENT_BUFFER_ENDS:
            if (count > 0) {
                gtk_text_buffer_get_end_iter(this->buffer.get(), &newplace);
            } else if (count < 0) {
                gtk_text_buffer_get_iter_at_offset(this->buffer.get(), &newplace, 0);
            }
            break;

        default:
            break;
    }

    // call moveCursorIterator() even if the cursor hasn't moved, since it cancels the selection
    moveCursorIterator(&newplace, extendSelection);

    if (updateVirtualCursor) {
        computeVirtualCursorPosition();
    }

    if (gtk_text_iter_equal(&insert, &newplace)) {
        gtk_widget_error_bell(this->xournalWidget);
    }
}

void TextEditor::findPos(GtkTextIter* iter, double xPos, double yPos) const {
    int index = 0;
    int trailing = 0;
    const bool insideLayout = pango_layout_xy_to_index(this->getUpToDateLayout(), round_cast<int>(xPos * PANGO_SCALE),
                                                       round_cast<int>(yPos * PANGO_SCALE), &index, &trailing);
    if (!insideLayout) {
        // Pango reports a miss when the mouse is just beyond the final glyph.
        // Do not reuse its unspecified index/trailing outputs: selecting by
        // dragging past the last glyph must produce the buffer end iterator.
        if (xPos <= 0) {
            gtk_text_buffer_get_start_iter(this->buffer.get(), iter);
        } else {
            gtk_text_buffer_get_end_iter(this->buffer.get(), iter);
        }
        return;
    }
    /*
     * trailing is non-zero iff the abscissa is past the middle of the grapheme.
     * In this case, it contains the length of the grapheme in utf8 char count.
     * This way, we put the cursor after the grapheme when clicking past the middle of the grapheme.
     */
    *iter = getIteratorAtByteOffset(this->buffer.get(), index);
    gtk_text_iter_forward_chars(iter, trailing);
}

void TextEditor::updateTextElementContent() {
    const std::string content = cloneToStdString(this->buffer.get());
    this->textElement->setText(content);

    std::vector<Text::StyleRun> runs;
    GtkTextIter iter;
    GtkTextIter end;
    gtk_text_buffer_get_start_iter(this->buffer.get(), &iter);
    gtk_text_buffer_get_end_iter(this->buffer.get(), &end);

    const auto& defaultFont = this->textElement->getFont();
    size_t byteOffset = 0;
    int charOffset = 0;

    while (!gtk_text_iter_equal(&iter, &end)) {
        GtkTextIter next = iter;
        gtk_text_iter_forward_to_tag_toggle(&next, nullptr);
        if (gtk_text_iter_equal(&next, &iter)) {
            break;
        }

        size_t finishByte = 0;
        int nextCharOffset = charOffset;
        if (gtk_text_iter_is_end(&next)) {
            finishByte = content.size();
            nextCharOffset = gtk_text_iter_get_offset(&next);
        } else {
            nextCharOffset = gtk_text_iter_get_offset(&next);
            const int deltaChars = nextCharOffset - charOffset;
            size_t pos = byteOffset;
            for (int i = 0; i < deltaChars && pos < content.size(); ++i) {
                const char* nextCh = g_utf8_next_char(content.data() + pos);
                pos = static_cast<size_t>(nextCh - content.data());
            }
            finishByte = std::min(pos, content.size());
        }

        const XojFont currentFont = getFontAtIterator(iter);
        const auto currentColor = getColorAtIterator(iter);
        const auto attributes = getAttributesAtIterator(iter);
        if (currentFont.getName() != defaultFont.getName() || currentFont.getSize() != defaultFont.getSize() ||
            currentColor || attributes) {
            if (!runs.empty() && runs.back().end == byteOffset && runs.back().font.getName() == currentFont.getName() &&
                runs.back().font.getSize() == currentFont.getSize() && runs.back().color == currentColor &&
                runs.back().attributes == attributes) {
                runs.back().end = finishByte;
            } else {
                runs.push_back({byteOffset, finishByte, currentFont, currentColor, attributes});
            }
        }

        iter = next;
        byteOffset = finishByte;
        charOffset = nextCharOffset;
    }

    this->textElement->setStyleRuns(std::move(runs));
}

void TextEditor::contentsChanged(bool forceCreateUndoAction) {
    (void)forceCreateUndoAction;
    this->updateTextElementContent();
    this->updateFormattingActions();
    this->layoutStatus = LayoutStatus::NEEDS_COMPLETE_UPDATE;
    this->computeVirtualCursorPosition();
    if (this->textEditHistoryGroupDepth == 0) {
        this->recordTextEditHistory();
    }
}

void TextEditor::markPos(double x, double y, bool extendSelection) {
    GtkTextIter newplace = getIteratorAtCursor(this->buffer.get());

    findPos(&newplace, x, y);

    // call moveCursorIterator() even if the cursor hasn't moved, since it cancels the selection
    moveCursorIterator(&newplace, extendSelection);
    computeVirtualCursorPosition();
}

void TextEditor::mousePressed(double x, double y) {
    this->mouseDown = true;
    this->multiClickAnchor.reset();
    // Todo select if SHIFT is pressed
    auto p = this->textElement->getTransformation().inverse() * xoj::util::Point<double>(x, y);
    this->markPos(p.x, p.y, false);
}

void TextEditor::mouseMoved(double x, double y) {
    if (!this->mouseDown) {
        return;
    }
    auto p = this->textElement->getTransformation().inverse() * xoj::util::Point<double>(x, y);
    if (!this->multiClickAnchor) {
        this->markPos(p.x, p.y, true);
        return;
    }
    // Dragging after a double/triple click: keep the clicked word (paragraph) selected and grow by whole words, as
    // in GTK text fields. A plain char-wise drag would cut the word at the pointer on the slightest movement.
    const auto& anchor = *this->multiClickAnchor;
    GtkTextIter pos = getIteratorAtCursor(this->buffer.get());
    findPos(&pos, p.x, p.y);
    GtkTextIter anchorStart, anchorEnd;
    gtk_text_buffer_get_iter_at_offset(this->buffer.get(), &anchorStart, anchor.start);
    gtk_text_buffer_get_iter_at_offset(this->buffer.get(), &anchorEnd, anchor.end);
    GtkTextIter from = anchorEnd;  // the fixed end
    GtkTextIter to = anchorStart;  // the end following the pointer
    const int offset = gtk_text_iter_get_offset(&pos);
    if (anchor.type == SelectType::WORD && offset < anchor.start) {
        to = pos;
        if (gtk_text_iter_inside_word(&to) && !gtk_text_iter_starts_word(&to)) {
            gtk_text_iter_backward_word_start(&to);
        }
    } else if (anchor.type == SelectType::WORD && offset > anchor.end) {
        from = anchorStart;
        to = pos;
        if (gtk_text_iter_inside_word(&to) && !gtk_text_iter_ends_word(&to)) {
            gtk_text_iter_forward_word_end(&to);
        }
    }
    gtk_text_buffer_select_range(this->buffer.get(), &to, &from);
    control->setCopyCutEnabled(gtk_text_buffer_get_has_selection(this->buffer.get()));
    this->layoutStatus = LayoutStatus::NEEDS_ATTRIBUTES_UPDATE;
    this->repaintEditor(false);
    this->updateFormattingActions();
}

void TextEditor::mouseReleased() {
    this->mouseDown = false;
    this->multiClickAnchor.reset();
}

bool TextEditor::isEventInEditor(double x, double y) const {
    return this->boxes.effectiveBounds.contains(this->textElement->getTransformation().inverse() *
                                                xoj::util::Point<double>(x, y));
}

void TextEditor::jumpALine(GtkTextIter* textIter, int count) {
    count += this->virtualCursorPosition.pangoLineNumber;
    if (count < 0) {
        return;
    }

    PangoLayoutLine* line = pango_layout_get_line_readonly(this->getUpToDateLayout(), count);
    if (line == nullptr) {
        return;
    }
    this->virtualCursorPosition.pangoLineNumber = count;

    int index = 0;
    int trailing = 0;
    pango_layout_line_x_to_index(line, this->virtualCursorPosition.abscissa, &index, &trailing);
    /*
     * trailing is non-zero iff the abscissa is past the middle of the grapheme.
     * In this case, it contains the length of the grapheme in utf8 char count.
     */
    *textIter = getIteratorAtByteOffset(this->buffer.get(), index);
    gtk_text_iter_forward_chars(textIter, trailing);
}

void TextEditor::computeVirtualCursorPosition() {
    int offset = getByteOffsetOfCursor(this->buffer.get());

    pango_layout_index_to_line_x(this->getUpToDateLayout(), offset, 0, &this->virtualCursorPosition.pangoLineNumber,
                                 &this->virtualCursorPosition.abscissa);
}

void TextEditor::moveCursorIterator(const GtkTextIter* newLocation, gboolean extendSelection) {
    bool selectionChanged = true;
    if (extendSelection) {
        if (auto oldLoc = getIteratorAtCursor(this->buffer.get()); gtk_text_iter_equal(newLocation, &oldLoc)) {
            // Nothing changed
            return;
        }
        gtk_text_buffer_move_mark_by_name(this->buffer.get(), "insert", newLocation);
        control->setCopyCutEnabled(gtk_text_buffer_get_has_selection(this->buffer.get()));
    } else {
        // if !extendSelection, we clear the selection even if the cursor does not move
        selectionChanged = gtk_text_buffer_get_has_selection(this->buffer.get());
        gtk_text_buffer_place_cursor(this->buffer.get(), newLocation);
        control->setCopyCutEnabled(false);
    }

    this->typingFont.reset();
    this->typingColor.reset();
    this->typingAttributes.reset();

    if (this->cursorBlink) {
        // Whenever the cursor moves, the blinking cycle restarts from the start (i.e. the cursor is first shown).
        this->cursorVisible = false;  // Will be toggled to true by BlinkTimer::callback before the repaint
        blinkCallback(this);
    }

    if (selectionChanged) {
        // The selection background color is set through Pango attributes
        this->layoutStatus = LayoutStatus::NEEDS_ATTRIBUTES_UPDATE;
        // Repaint the entire box. Computing the exact area that was (un)selected would be better but complicated
        this->repaintEditor(false);
    } else {
        repaintCursorAfterChange();
    }
    this->updateFormattingActions();
}

void TextEditor::updateCursorBox() {
    this->cursorBox = computeCursorBox();

    if (!viewPool->empty()) {
        // Inform the IM of the cursor location (for word selection popup's location)
        // We use the first view as the main view, as far as the IM is concerned
        auto box = viewPool->front().toWidgetCoordinates(textElement->getTransformation() *
                                                         xoj::util::Rectangle<double>(this->cursorBox));

        GdkRectangle cursorRect;  // cursor position in window coordinates
        cursorRect.x = static_cast<int>(box.x);
        cursorRect.y = static_cast<int>(box.y);
        cursorRect.height = static_cast<int>(box.height);
        cursorRect.width = static_cast<int>(box.width);
        gtk_im_context_set_cursor_location(this->imContext.get(), &cursorRect);
    }
}

void TextEditor::updateDraggableIcons() const {
    if (!viewPool->empty()) {
        // We use the first view as the main view
        auto moveIconPos = viewPool->front().toWidgetCoordinates(textElement->getTransformation().shift);
        auto extendIconPos = viewPool->front().toWidgetCoordinates(
                textElement->getTransformation() * xoj::util::Point<double>(boxes.theoreticalSize.width, 0));

        moveIcon->setPosition({round_cast<int>(moveIconPos.x), round_cast<int>(moveIconPos.y)});
        extendIcon->setPosition({round_cast<int>(extendIconPos.x), round_cast<int>(extendIconPos.y)});
    }
}

static auto whitespace(gunichar ch, gpointer user_data) -> gboolean { return (ch == ' ' || ch == '\t'); }

static auto not_whitespace(gunichar ch, gpointer user_data) -> gboolean { return !whitespace(ch, user_data); }

static auto find_whitepace_region(const GtkTextIter* center, GtkTextIter* start, GtkTextIter* end) -> gboolean {
    *start = *center;
    *end = *center;

    if (gtk_text_iter_backward_find_char(start, not_whitespace, nullptr, nullptr)) {
        gtk_text_iter_forward_char(start); /* we want the first whitespace... */
    }
    if (whitespace(gtk_text_iter_get_char(end), nullptr)) {
        gtk_text_iter_forward_find_char(end, not_whitespace, nullptr, nullptr);
    }

    return !gtk_text_iter_equal(start, end);
}

void TextEditor::deleteFromCursor(GtkDeleteType type, int count) {

    this->prepareTextEditHistory();
    this->resetImContext();

    if (type == GTK_DELETE_CHARS) {
        // Char delete deletes the selection, if one exists
        if (gtk_text_buffer_delete_selection(this->buffer.get(), true, true)) {
            control->setCopyCutEnabled(false);
            this->contentsChanged(true);
            this->repaintEditor();
            return;
        }
    }

    GtkTextIter insert = getIteratorAtCursor(this->buffer.get());

    GtkTextIter start = insert;
    GtkTextIter end = insert;

    switch (type) {
        case GTK_DELETE_CHARS:
            gtk_text_iter_forward_cursor_positions(&end, count);
            break;

        case GTK_DELETE_WORD_ENDS:
            if (count > 0) {
                gtk_text_iter_forward_word_ends(&end, count);
            } else if (count < 0) {
                gtk_text_iter_backward_word_starts(&start, 0 - count);
            }
            break;

        case GTK_DELETE_WORDS:
            break;

        case GTK_DELETE_DISPLAY_LINE_ENDS:
            break;

        case GTK_DELETE_DISPLAY_LINES:
            break;

        case GTK_DELETE_PARAGRAPH_ENDS:
            if (count > 0) {
                /* If we're already at a newline, we need to
                 * simply delete that newline, instead of
                 * moving to the next one.
                 */
                if (gtk_text_iter_ends_line(&end)) {
                    gtk_text_iter_forward_line(&end);
                    --count;
                }

                while (count > 0) {
                    if (!gtk_text_iter_forward_to_line_end(&end)) {
                        break;
                    }

                    --count;
                }
            } else if (count < 0) {
                if (gtk_text_iter_starts_line(&start)) {
                    gtk_text_iter_backward_line(&start);
                    if (!gtk_text_iter_ends_line(&end)) {
                        gtk_text_iter_forward_to_line_end(&start);
                    }
                } else {
                    gtk_text_iter_set_line_offset(&start, 0);
                }
                ++count;

                gtk_text_iter_backward_lines(&start, -count);
            }
            break;

        case GTK_DELETE_PARAGRAPHS:
            if (count > 0) {
                gtk_text_iter_set_line_offset(&start, 0);
                gtk_text_iter_forward_to_line_end(&end);

                /* Do the lines beyond the first. */
                while (count > 1) {
                    gtk_text_iter_forward_to_line_end(&end);
                    --count;
                }
            }

            break;

        case GTK_DELETE_WHITESPACE: {
            find_whitepace_region(&insert, &start, &end);
        } break;

        default:
            break;
    }

    if (!gtk_text_iter_equal(&start, &end)) {
        gtk_text_buffer_begin_user_action(this->buffer.get());

        if (!gtk_text_buffer_delete_interactive(this->buffer.get(), &start, &end, true)) {
            gtk_widget_error_bell(this->xournalWidget);
        }

        gtk_text_buffer_end_user_action(this->buffer.get());
    } else {
        gtk_widget_error_bell(this->xournalWidget);
    }

    this->contentsChanged();
    this->repaintEditor();
}

void TextEditor::backspace() {

    this->prepareTextEditHistory();
    resetImContext();

    // Backspace deletes the selection, if one exists
    if (gtk_text_buffer_delete_selection(this->buffer.get(), true, true)) {
        control->setCopyCutEnabled(false);
        this->contentsChanged();
        this->repaintEditor();
        return;
    }

    GtkTextIter insert = getIteratorAtCursor(this->buffer.get());

    if (gtk_text_buffer_backspace(this->buffer.get(), &insert, true, true)) {
        this->contentsChanged();
        this->repaintEditor();
    } else {
        gtk_widget_error_bell(this->xournalWidget);
    }
}

void TextEditor::linebreak() {
    this->resetImContext();
    iMCommitCallback(nullptr, "\n", this);

    control->getCursor()->setInvisible(true);
}

void TextEditor::tabulation() {
    resetImContext();
    Settings* settings = control->getSettings();
    if (!settings->getUseSpacesAsTab()) {
        iMCommitCallback(nullptr, "\t", this);
    } else {
        std::string indent(static_cast<size_t>(settings->getNumberOfSpacesForTab()), ' ');
        iMCommitCallback(nullptr, indent.c_str(), this);
    }

    control->getCursor()->setInvisible(true);
}


void TextEditor::copyToClipboard() const {
    auto* clipboard = gtk_widget_get_clipboard(this->xournalWidget);
    gtk_text_buffer_copy_clipboard(this->buffer.get(), clipboard);
}

void TextEditor::cutToClipboard() {
    this->prepareTextEditHistory();
    auto* clipboard = gtk_widget_get_clipboard(this->xournalWidget);
    gtk_text_buffer_cut_clipboard(this->buffer.get(), clipboard, true);

    this->contentsChanged(true);
    this->repaintEditor();
}

namespace {
struct PasteRequest {
    TextEditor* editor;
    xoj::util::GObjectSPtr<GCancellable> cancellable;
};
}  // namespace

void TextEditor::pasteFromClipboard() {
    auto* clipboard = gtk_widget_get_clipboard(this->xournalWidget);
    // The clipboard is read asynchronously. The request owns a reference on the cancellable, which is cancelled by the
    // destructor: the editor must not be accessed once the cancellable is cancelled.
    auto* req = new PasteRequest{this, this->pasteCancellable};
    gdk_clipboard_read_text_async(
            clipboard, this->pasteCancellable.get(),
            +[](GObject* source, GAsyncResult* result, gpointer userData) {
                std::unique_ptr<PasteRequest> req(static_cast<PasteRequest*>(userData));
                xoj::util::GErrorGuard err{};
                auto text = xoj::util::OwnedCString::assumeOwnership(
                        gdk_clipboard_read_text_finish(GDK_CLIPBOARD(source), result, xoj::util::out_ptr(err)));
                if (g_cancellable_is_cancelled(req->cancellable.get())) {
                    return;  // The editor is gone
                }
                if (text) {
                    req->editor->insertPastedText(text.get());
                }
            },
            req);
}

void TextEditor::insertPastedText(const char* text) {
    // The history group is opened and closed within this call: it can never be left open by a failed or empty paste
    this->beginTextEditHistoryGroup();
    gtk_text_buffer_begin_user_action(this->buffer.get());
    if (gtk_text_buffer_get_has_selection(this->buffer.get())) {
        gtk_text_buffer_delete_selection(this->buffer.get(), true, true);
        this->control->setCopyCutEnabled(false);
    }
    const size_t insertionStart = static_cast<size_t>(getByteOffsetOfCursor(this->buffer.get()));
    if (!gtk_text_buffer_insert_interactive_at_cursor(this->buffer.get(), text, -1, true)) {
        gtk_widget_error_bell(this->xournalWidget);
    } else {
        const size_t insertionEnd = static_cast<size_t>(getByteOffsetOfCursor(this->buffer.get()));
        this->applyTypingFont(insertionStart, insertionEnd);
    }
    gtk_text_buffer_end_user_action(this->buffer.get());

    this->contentsChanged(true);
    this->repaintEditor();

    if (this->textElement->getWrap() == Text::NO_WRAP && this->previousBoundingBox.maxX > this->page->getWidth()) {
        this->textElement->setWrap(this->page->getWidth() - this->previousBoundingBox.minX);
        this->currentWrapWidth = this->textElement->getWrap();
        this->layoutStatus = LayoutStatus::NEEDS_PARAMETERS_UPDATE;
        this->repaintEditor(true);
    }

    this->endTextEditHistoryGroup();
}

void TextEditor::resetImContext() {
    if (this->needImReset) {
        this->needImReset = false;
        gtk_im_context_reset(this->imContext.get());
    }
}

/*
 * Blink!
 */
void TextEditor::blinkCallback(TextEditor* te) {
    te->cursorVisible = !te->cursorVisible;
    auto time = te->cursorVisible ? te->cursorBlinkingTimeOn : te->cursorBlinkingTimeOff;
    te->blinkTimer = g_timeout_add(time, xoj::util::wrap_for_once_v<blinkCallback>, te);

    auto dirtyRange = Range(te->textElement->getTransformation() * xoj::util::Rectangle<double>(te->cursorBox));
    te->viewPool->dispatch(xoj::view::TextEditionView::FLAG_DIRTY_REGION, dirtyRange);
}

void TextEditor::setTextToPangoLayout(PangoLayout* pl) const {
    std::string_view preed(preeditString);

    if (!preed.empty()) {
        // When using an Input Method, we need to insert the preeditString into the text at the cursor location
        std::string txt = cloneWithInsertToStdString(this->buffer.get(), preed);

        int pos = getByteOffsetOfCursor(this->buffer.get());
        auto attrlist = this->textElement->createPangoAttrList();
        pango_attr_list_splice(attrlist.get(), this->preeditAttrList.get(), pos, static_cast<int>(preed.length()));

        pango_layout_set_text(pl, txt.c_str(), static_cast<int>(txt.length()));
        pango_layout_set_attributes(pl, attrlist.get());
    } else {
        setSelectionAttributesToPangoLayout(pl);
        pango_layout_set_text(pl, cloneToCString(this->buffer.get()).get(), -1);
    }
}

Color TextEditor::getSelectionColor() const { return this->control->getSettings()->getSelectionColor(); }

void TextEditor::setSelectionAttributesToPangoLayout(PangoLayout* pl) const {
    auto attrlist = this->textElement->createPangoAttrList();

    GtkTextIter start;
    GtkTextIter end;
    bool hasSelection = gtk_text_buffer_get_selection_bounds(this->buffer.get(), &start, &end);

    if (hasSelection) {
        auto selectionColorU16 = Util::argb_to_ColorU16(this->getSelectionColor());
        PangoAttribute* attrib =
                pango_attr_background_new(selectionColorU16.red, selectionColorU16.green, selectionColorU16.blue);
        attrib->start_index = static_cast<unsigned int>(getByteOffsetOfIterator(start));
        attrib->end_index = static_cast<unsigned int>(getByteOffsetOfIterator(end));

        pango_attr_list_insert(attrlist.get(), attrib);  // attrlist takes ownership of attrib
    }

    pango_layout_set_attributes(pl, attrlist.get());
}

void TextEditor::updateBoxes() {
    /*
     * NB: we cannot rely on Text::calcSize directly, since it would not take the size changes due to the IM
     * preeditString into account.
     */
    this->boxes = Text::computeBoxesForLayout(getUpToDateLayout(), this->currentWrapWidth);
    auto edBounds = boxes.effectiveBounds;
    edBounds.width = std::max(edBounds.width, boxes.theoreticalSize.width);
    this->previousBoundingBox = Range(this->textElement->getTransformation() * edBounds);
}

auto TextEditor::getUpToDateLayout() const -> PangoLayout* {
    switch (layoutStatus) {
        case LayoutStatus::NEEDS_COMPLETE_UPDATE:
            setTextToPangoLayout(this->layout.get());
            break;
        case LayoutStatus::NEEDS_ATTRIBUTES_UPDATE:
            setSelectionAttributesToPangoLayout(this->layout.get());
            break;
        case LayoutStatus::NEEDS_PARAMETERS_UPDATE:
            pango_layout_set_width(this->layout.get(), round_cast<int>(this->currentWrapWidth * PANGO_SCALE));
            pango_layout_set_justify(layout.get(), this->textElement->getJustify());
            pango_layout_set_alignment(layout.get(), this->textElement->getAlign().toPango());
            break;
        case LayoutStatus::UP_TO_DATE:
            break;
    }
    layoutStatus = LayoutStatus::UP_TO_DATE;
    return this->layout.get();
}

auto TextEditor::getCursorBox() const -> const Range& { return this->cursorBox; }

bool TextEditor::isCursorVisible() const { return cursorVisible; }

auto TextEditor::computeCursorBox() const -> Range {
    // Compute the bounding box of the active grapheme (i.e. the one just after the cursor)
    int offset = getByteOffsetOfCursor(this->buffer.get());
    if (this->preeditString && this->preeditCursor != 0) {
        const gchar* preeditText = this->preeditString.get();
        offset += static_cast<int>(g_utf8_offset_to_pointer(preeditText, preeditCursor) - preeditText);
    }
    PangoRectangle rect = {0};
    pango_layout_index_to_pos(getUpToDateLayout(), offset, &rect);
    const double ratio = 1.0 / PANGO_SCALE;

    // Warning: rect.width could be negative (e.g. for languages written from right to left).
    Range res(rect.x * ratio, rect.y * ratio);
    res.addPoint((rect.x + (cursorOverwrite ? rect.width : 0.0)) * ratio, (rect.y + rect.height) * ratio);
    return res;
}

void TextEditor::repaintEditor(bool sizeChanged) {
    Range dirtyRange(this->previousBoundingBox);
    if (sizeChanged) {
        this->updateBoxes();
        dirtyRange = dirtyRange.unite(this->previousBoundingBox);
    }
    this->updateCursorBox();
    this->updateDraggableIcons();
    this->viewPool->dispatch(xoj::view::TextEditionView::FLAG_DIRTY_REGION, dirtyRange);
}

void TextEditor::repaintCursorAfterChange() {
    const auto& m = this->textElement->getTransformation();
    auto dirtyRange = Range(m * xoj::util::Rectangle<double>(this->cursorBox));
    this->updateCursorBox();
    dirtyRange = dirtyRange.unite(Range(m * xoj::util::Rectangle<double>(this->cursorBox)));
    this->viewPool->dispatch(xoj::view::TextEditionView::FLAG_DIRTY_REGION, dirtyRange);
}

void TextEditor::finalizeEdition() {

    auto* db = this->control->getActionDatabase();
    auto* th = this->control->getToolHandler();
    db->setActionState(Action::FONT, this->control->getSettings()->getFont().asString().c_str());
    db->setActionState(Action::TEXT_ALIGNMENT, th->getTextAlignment());
    db->setActionState(Action::TEXT_JUSTIFY, th->getTextJustify());
    db->setActionState(Action::TOOL_COLOR, th->getColorMaskAlpha());
    for (auto action: {Action::TEXT_BOLD, Action::TEXT_ITALIC, Action::TEXT_UNDERLINE, Action::TEXT_STRIKETHROUGH,
                       Action::TEXT_SUPERSCRIPT, Action::TEXT_SUBSCRIPT}) {
        db->setActionState(action, false);
        db->enableAction(action, th->getToolType() == TOOL_TEXT);
    }

    auto* doc = this->control->getDocument();
    UndoRedoHandler* undo = this->control->getUndoRedoHandler();

    auto resolveOriginatingLayer = [this]() -> Layer* {
        if (this->layer) {
            for (const auto* l: this->page->getLayers()) {
                if (l == this->layer) {
                    return this->layer;
                }
            }
        }
        return this->page->getSelectedLayer();
    };

    if (this->bufferEmpty()) {
        // Delete the edited element from layer
        if (originalTextElement) {
            auto eraseDeleteUndoAction = std::make_unique<DeleteUndoAction>(page, true);
            doc->lock();
            Layer* targetLayer = resolveOriginatingLayer();
            auto [orig, elementIndex] = targetLayer->removeElement(originalTextElement);
            doc->unlock();
            if (elementIndex != Element::InvalidIndex) [[likely]] {
                eraseDeleteUndoAction->addElement(targetLayer, std::move(orig), elementIndex);
                undo->addUndoAction(std::move(eraseDeleteUndoAction));
            }  // A warning has already been issued otherwise
            originalTextElement = nullptr;
        }
        this->viewPool->dispatchAndClear(xoj::view::TextEditionView::FINALIZATION_REQUEST, this->previousBoundingBox);
        return;
    }

    this->updateTextElementContent();
    if (originalTextElement) {
        // Modifying a preexisting element
        this->viewPool->dispatchAndClear(xoj::view::TextEditionView::FINALIZATION_REQUEST, this->previousBoundingBox);

        doc->lock();
        Layer* targetLayer = resolveOriginatingLayer();
        auto [orig, _] = targetLayer->removeElement(this->originalTextElement);
        auto ptr = this->textElement.get();
        targetLayer->addElement(std::move(this->textElement));
        doc->unlock();

        this->page->fireElementChanged(ptr);

        if (orig) [[likely]] {
            xoj_assert(orig.get() == this->originalTextElement);
            this->originalTextElement->setInEditing(false);
            undo->addUndoAction(std::make_unique<TextBoxUndoAction>(this->page, targetLayer, ptr, std::move(orig)));
        } else {
            // A warning has already been issued
            undo->addUndoAction(std::make_unique<InsertUndoAction>(this->page, targetLayer, ptr));
        }
        originalTextElement = nullptr;
    } else {
        // Creating a new element
        auto ptr = this->textElement.get();
        doc->lock();
        Layer* targetLayer = resolveOriginatingLayer();
        targetLayer->addElement(std::move(this->textElement));
        doc->unlock();
        this->viewPool->dispatchAndClear(xoj::view::TextEditionView::FINALIZATION_REQUEST, this->previousBoundingBox);
        this->page->fireElementChanged(ptr);
        undo->addUndoAction(std::make_unique<InsertUndoAction>(page, targetLayer, ptr));
    }
}

void TextEditor::initializeEditionAt(double x, double y) {
    // Is there already a textfield?
    Text* text = nullptr;
    std::shared_lock lock(*this->control->getDocument());

    this->layer = this->page->getSelectedLayer();

    // Should we reverse this loop to select the most recent text rather than the oldest?
    for (auto&& e: this->layer->getElements()) {
        if (e->getType() == ELEMENT_TEXT && e->hasBoundingBoxContaining(x, y)) {
            text = dynamic_cast<Text*>(e.get());
            break;
        }
    }

    if (text == nullptr) {
        lock.unlock();
        ToolHandler* h = this->control->getToolHandler();
        this->textElement = std::make_unique<Text>();
        this->textElement->setColor(h->getColor());
        this->textElement->setFont(control->getSettings()->getFont());
        this->textElement->setTransformation(
                xoj::util::Matrix::TRANSLATION(x, y - this->textElement->getBoundingBox().height / 2));
        this->textElement->setAlignment(h->getTextAlignment());
        this->textElement->setJustify(h->getTextJustify());

#ifdef ENABLE_AUDIO
        if (auto audioController = control->getAudioController(); audioController && audioController->isRecording()) {
            fs::path audioFilename = audioController->getAudioFilename();
            size_t sttime = audioController->getStartTime();
            size_t milliseconds = (as_unsigned(g_get_monotonic_time() / 1000) - sttime);
            this->textElement->setTimestamp(milliseconds);
            this->textElement->setAudioFilename(audioFilename);
        }
#endif
        this->originalTextElement = nullptr;
    } else {
        this->originalTextElement = text;
        this->textElement = text->cloneText();
        text->setInEditing(true);
        lock.unlock();

        auto* db = this->control->getActionDatabase();
        db->setActionState(Action::FONT, this->textElement->getFont().asString().c_str());
        db->setActionState(Action::TEXT_ALIGNMENT, this->textElement->getAlign());
        db->setActionState(Action::TEXT_JUSTIFY, this->textElement->getJustify());
        Color c = this->textElement->getColor();
        c.alpha = 0xff;
        db->setActionState(Action::TOOL_COLOR, c);

        this->page->fireElementChanged(text);
    }
    this->currentWrapWidth = this->textElement->getWrap();
    this->layout = this->textElement->createPangoLayout();
    this->replaceBufferContent(this->textElement->getText());
    this->updateBoxes();
}
