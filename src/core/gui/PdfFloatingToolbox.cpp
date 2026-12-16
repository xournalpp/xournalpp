#include "PdfFloatingToolbox.h"

#include <algorithm>  // for max, min
#include <array>
#include <cmath>    // for abs
#include <cstddef>  // for size_t
#include <memory>
#include <string>   // for string
#include <utility>  // for move
#include <vector>   // for vector

#include <glib-object.h>  // for G_CALLBACK, g_signal_connect
#include <graphene.h>     // for graphene_point_t
#include <gtk/gtk.h>

#include "control/Control.h"      // for Control
#include "control/ToolEnums.h"    // for ToolType, TOOL_SELECT_PDF_TEXT_LI...
#include "control/ToolHandler.h"  // for ToolHandler
#include "control/tools/EditSelection.h"
#include "control/tools/PdfElemSelection.h"
#include "gui/PageView.h"           // for XojPageView
#include "gui/XournalView.h"        // for XournalView
#include "model/Document.h"         // for Document
#include "model/Layer.h"            // for Layer
#include "model/PageRef.h"          // for PageRef
#include "model/Point.h"            // for Point
#include "model/Stroke.h"           // for Stroke, BUTT, StrokeTool::HIGHLIG...
#include "model/XojPage.h"          // for XojPage
#include "undo/ColorUndoAction.h"   // for ColorUndoAction
#include "undo/GroupUndoAction.h"   // for GroupUndoAction
#include "undo/InsertUndoAction.h"  // for InsertUndoAction
#include "undo/UndoAction.h"        // for UndoAction
#include "undo/UndoRedoHandler.h"   // for UndoRedoHandler
#include "util/Assert.h"            // for xoj_assert
#include "util/i18n.h"
#include "util/safe_casts.h"  // for round_cast

#include "MainWindow.h"  // for MainWindow

namespace {

constexpr double PDF_HIGHLIGHT_MATCH_TOLERANCE = 1.0;

struct HighlightPreset {
    const char* widget;
    const char* label;
    GdkRGBA rgba;
};

constexpr std::array<HighlightPreset, 6> HIGHLIGHT_PRESETS{{
        {"pdfTbPresetYellow", N_("Yellow highlight"), {1.0, 224.0 / 255, 102.0 / 255, 1.0}},
        {"pdfTbPresetGreen", N_("Green highlight"), {140.0 / 255, 233.0 / 255, 154.0 / 255, 1.0}},
        {"pdfTbPresetBlue", N_("Blue highlight"), {116.0 / 255, 192.0 / 255, 252.0 / 255, 1.0}},
        {"pdfTbPresetPink", N_("Pink highlight"), {250.0 / 255, 162.0 / 255, 193.0 / 255, 1.0}},
        {"pdfTbPresetOrange", N_("Orange highlight"), {1.0, 192.0 / 255, 120.0 / 255, 1.0}},
        {"pdfTbPresetPurple", N_("Purple highlight"), {208.0 / 255, 191.0 / 255, 1.0, 1.0}},
}};

bool approximatelyEqual(double lhs, double rhs) { return std::abs(lhs - rhs) <= PDF_HIGHLIGHT_MATCH_TOLERANCE; }

bool isPdfHighlightForRect(const Stroke& stroke, const XojPdfRectangle& rect) {
    if (stroke.getToolType() != StrokeTool::HIGHLIGHTER || stroke.getStrokeCapStyle() != StrokeCapStyle::BUTT ||
        stroke.getPointCount() != 2) {
        return false;
    }

    const auto& points = stroke.getPointVector();
    if (points[0].z != Point::NO_PRESSURE || points[1].z != Point::NO_PRESSURE) {
        return false;
    }

    const double rectLeft = std::min(rect.x1, rect.x2);
    const double rectRight = std::max(rect.x1, rect.x2);
    const double rectTop = std::min(rect.y1, rect.y2);
    const double rectBottom = std::max(rect.y1, rect.y2);
    const double rectMiddle = (rectTop + rectBottom) / 2;
    const double rectHeight = rectBottom - rectTop;

    const double lineLeft = std::min(points[0].x, points[1].x);
    const double lineRight = std::max(points[0].x, points[1].x);
    const double lineMiddle = (points[0].y + points[1].y) / 2;

    return approximatelyEqual(points[0].y, points[1].y) && approximatelyEqual(lineLeft, rectLeft) &&
           approximatelyEqual(lineRight, rectRight) && approximatelyEqual(lineMiddle, rectMiddle) &&
           approximatelyEqual(stroke.getWidth(), rectHeight);
}

}  // namespace

PdfFloatingToolbox::PdfFloatingToolbox(MainWindow* theMainWindow, GtkOverlay* overlay):
        theMainWindow(theMainWindow), overlay(overlay, xoj::util::ref), position({0, 0}) {
    this->floatingToolbox = theMainWindow->get("pdfFloatingToolbox");

    gtk_overlay_add_overlay(overlay, this->floatingToolbox);

    connectSignal(overlay, "get-child-position", G_CALLBACK(this->getOverlayPosition));

    connectSignal(theMainWindow->get("pdfTbHighlight"), "clicked", G_CALLBACK(this->highlightCb));
    connectSignal(theMainWindow->get("pdfTbCopyText"), "clicked", G_CALLBACK(this->copyTextCb));
    connectSignal(theMainWindow->get("pdfTbUnderline"), "clicked", G_CALLBACK(this->underlineCb));
    connectSignal(theMainWindow->get("pdfTbStrikethrough"), "clicked", G_CALLBACK(this->strikethroughCb));
    connectSignal(theMainWindow->get("pdfTbChangeType"), "clicked", G_CALLBACK(this->switchSelectTypeCb));

    connectSignal(theMainWindow->get("pdfTbHighlightColor"), "notify::rgba", G_CALLBACK(highlightColorCb));
    connectSignal(theMainWindow->get("pdfTbTextColor"), "notify::rgba", G_CALLBACK(textColorCb));
    for (const auto* name: {"pdfTbCopyText", "pdfTbHighlight", "pdfTbUnderline", "pdfTbStrikethrough", "pdfTbTextColor",
                            "pdfTbChangeType", "pdfTbHighlightColor"}) {
        auto* widget = theMainWindow->get(name);
        if (const char* description = gtk_widget_get_tooltip_text(widget)) {
            gtk_accessible_update_property(GTK_ACCESSIBLE(widget), GTK_ACCESSIBLE_PROPERTY_LABEL, description, -1);
        }
    }
    for (size_t i = 0; i < HIGHLIGHT_PRESETS.size(); ++i) {
        auto* button = theMainWindow->get(HIGHLIGHT_PRESETS[i].widget);
        g_object_set_data(G_OBJECT(button), "pdf-highlight-preset", GINT_TO_POINTER(int(i)));
        gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                       _(HIGHLIGHT_PRESETS[i].label), -1);
        connectSignal(button, "clicked", G_CALLBACK(highlightPresetCb));
    }
    this->clearSelection();
    this->hide();
}

void PdfFloatingToolbox::connectSignal(gpointer instance, const char* detailedSignal, GCallback handler) {
    if (!instance) {
        return;
    }
    const gulong id = g_signal_connect(instance, detailedSignal, handler, this);
    signalConnections.emplace_back(xoj::util::GObjectSPtr<GObject>(G_OBJECT(instance), xoj::util::ref), id);
}

PdfFloatingToolbox::~PdfFloatingToolbox() {
    for (const auto& [obj, id]: signalConnections) {
        if (obj && id != 0 && g_signal_handler_is_connected(obj.get(), id)) {
            g_signal_handler_disconnect(obj.get(), id);
        }
    }
    signalConnections.clear();
}

PdfElemSelection* PdfFloatingToolbox::getSelection() const { return this->pdfElemSelection.get(); }
bool PdfFloatingToolbox::hasSelection() const { return this->getSelection() != nullptr; }

void PdfFloatingToolbox::clearSelection() { this->pdfElemSelection.reset(); }

auto PdfFloatingToolbox::newSelection(double x, double y) -> const PdfElemSelection* {
    this->pdfElemSelection = std::make_unique<PdfElemSelection>(x, y, this->theMainWindow->getControl());
    return this->pdfElemSelection.get();
}

void PdfFloatingToolbox::show(int x, int y) {
    xoj_assert(this->getSelection());
    this->objectSelection = false;
    this->position = {x, y};

    // Use the persistent color of the regular Highlighter tool. PDF text selection tools have their own transient
    // marker color, which should not override the user's selected highlighter color.
    auto* toolHandler = theMainWindow->getXournal()->getControl()->getToolHandler();
    this->color = toolHandler->getTool(TOOL_HIGHLIGHTER).getColor();
    const auto& textTool = toolHandler->getTool(TOOL_TEXT);
    this->textColor =
            textTool.hasCapability(TOOL_CAP_COLOR) ? textTool.getColor() : toolHandler->getTool(TOOL_PEN).getColor();
    updateColorButtons();
    this->show();
}

void PdfFloatingToolbox::updateColorButtons() {
    const auto highlight = Util::rgb_to_GdkRGBA(this->color);
    const auto text = Util::rgb_to_GdkRGBA(this->textColor);
    this->updatingColorButtons = true;
    gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(theMainWindow->get("pdfTbHighlightColor")), &highlight);
    gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(theMainWindow->get("pdfTbTextColor")), &text);
    this->updatingColorButtons = false;
    for (const auto& preset: HIGHLIGHT_PRESETS) {
        GtkWidget* presetWidget = theMainWindow->get(preset.widget);
        const auto presetColor = Util::GdkRGBA_to_rgb(preset.rgba);
        if (color.red == presetColor.red && color.green == presetColor.green && color.blue == presetColor.blue) {
            gtk_widget_add_css_class(presetWidget, "selected");
        } else {
            gtk_widget_remove_css_class(presetWidget, "selected");
        }
    }
}

void PdfFloatingToolbox::highlightPresetCb(GtkButton* button, PdfFloatingToolbox* pft) {
    const auto index = size_t(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "pdf-highlight-preset")));
    xoj_assert(index < HIGHLIGHT_PRESETS.size());
    auto* colorButton = GTK_COLOR_DIALOG_BUTTON(pft->theMainWindow->get("pdfTbHighlightColor"));
    pft->updatingColorButtons = true;
    gtk_color_dialog_button_set_rgba(colorButton, &HIGHLIGHT_PRESETS[index].rgba);
    pft->updatingColorButtons = false;
    highlightColorCb(colorButton, nullptr, pft);
}

void PdfFloatingToolbox::showForObjectSelection(int x, int y) {
    auto* selection = theMainWindow->getXournal()->getSelection();
    if (!selection) {
        return;
    }
    bool found = false;
    for (const auto* element: selection->getElementsView()) {
        const auto* stroke = dynamic_cast<const Stroke*>(element);
        if (!stroke || stroke->getToolType() != StrokeTool::HIGHLIGHTER) {
            return;
        }
        this->color = stroke->getColor();
        found = true;
    }
    if (!found) {
        return;
    }
    this->objectSelection = true;
    this->position = {x, y};
    updateColorButtons();
    this->show();
}

void PdfFloatingToolbox::highlightColorCb(GtkColorDialogButton* button, GParamSpec* /*pspec*/,
                                          PdfFloatingToolbox* pft) {
    if (pft->updatingColorButtons) {
        return;
    }
    const GdkRGBA* rgba = gtk_color_dialog_button_get_rgba(button);
    if (!rgba) {
        return;
    }
    pft->color = Util::GdkRGBA_to_rgb(*rgba);
    auto* control = pft->theMainWindow->getControl();
    auto& tool = control->getToolHandler()->getTool(TOOL_HIGHLIGHTER);
    const auto alpha = tool.getColor().alpha;
    tool.setColor(Color(pft->color.red, pft->color.green, pft->color.blue, alpha));
    if (pft->objectSelection) {
        if (auto* selection = pft->theMainWindow->getXournal()->getSelection()) {
            control->getUndoRedoHandler()->addUndoAction(selection->setColor(pft->color));
        }
        pft->hide();
        pft->theMainWindow->getXournal()->requestFocus();
    } else if (pft->hasSelection()) {
        highlightCb(nullptr, pft);
    }
}

void PdfFloatingToolbox::textColorCb(GtkColorDialogButton* button, GParamSpec* /*pspec*/, PdfFloatingToolbox* pft) {
    if (pft->updatingColorButtons) {
        return;
    }
    const GdkRGBA* rgba = gtk_color_dialog_button_get_rgba(button);
    if (!rgba) {
        return;
    }
    pft->textColor = Util::GdkRGBA_to_rgb(*rgba);
    pft->theMainWindow->getControl()->getToolHandler()->getTool(TOOL_TEXT).setColor(pft->textColor);
    pft->theMainWindow->getXournal()->requestFocus();
}

void PdfFloatingToolbox::hide() {
    if (isHidden())
        return;

    gtk_widget_set_visible(this->floatingToolbox, false);
}

auto PdfFloatingToolbox::getOverlayPosition(GtkOverlay* overlay, GtkWidget* widget, GdkRectangle* allocation,
                                            PdfFloatingToolbox* self) -> gboolean {
    if (widget == self->floatingToolbox) {
        // Get existing width and height
        GtkRequisition natural;
        gtk_widget_get_preferred_size(widget, nullptr, &natural);
        allocation->width = natural.width;
        allocation->height = natural.height;

        // Make sure the "pdfFloatingToolbox" is fully displayed.
        const int gap = 8;

        // Prefer the space above the selection so the toolbar does not cover the next line of text.
        // Flip horizontally near the right edge and fall below the selection near the top edge.

        GtkWidget* scrolledWindow =
                gtk_widget_get_ancestor(self->theMainWindow->getXournal()->getWidget(), GTK_TYPE_SCROLLED_WINDOW);

        const int scrolledWidth = gtk_widget_get_width(scrolledWindow);
        const int scrolledHeight = gtk_widget_get_height(scrolledWindow);

        bool rightOK = self->position.x + allocation->width + gap <= scrolledWidth;
        bool aboveOK = self->position.y >= allocation->height + gap;

        allocation->x = rightOK ? self->position.x + gap : self->position.x - allocation->width - gap;
        allocation->y = aboveOK ? self->position.y - allocation->height - gap : self->position.y + gap;

        // Long translated labels and selections near an edge must not push controls outside the viewport.
        allocation->x = std::clamp(allocation->x, 0, std::max(0, scrolledWidth - allocation->width));
        allocation->y = std::clamp(allocation->y, 0, std::max(0, scrolledHeight - allocation->height));

        graphene_point_t src =
                GRAPHENE_POINT_INIT(static_cast<float>(allocation->x), static_cast<float>(allocation->y));
        graphene_point_t dst{};
        if (gtk_widget_compute_point(scrolledWindow, GTK_WIDGET(overlay), &src, &dst)) {
            allocation->x = round_cast<int>(dst.x);
            allocation->y = round_cast<int>(dst.y);
        }

        return true;
    }

    return false;
}

void PdfFloatingToolbox::userCancelSelection() {
    this->pdfElemSelection.reset();
    this->hide();
    this->theMainWindow->getXournal()->requestFocus();
}

void PdfFloatingToolbox::highlightCb(GtkButton* button, PdfFloatingToolbox* pft) {
    int markerOpacity = pft->theMainWindow->getControl()->getToolHandler()->getSelectPDFTextMarkerOpacity();
    pft->createStrokes(PdfMarkerStyle::POS_TEXT_MIDDLE, PdfMarkerStyle::WIDTH_TEXT_HEIGHT, markerOpacity);
    pft->userCancelSelection();
}

void PdfFloatingToolbox::copyTextCb(GtkButton* button, PdfFloatingToolbox* pft) {
    pft->copyTextToClipboard();
    pft->userCancelSelection();
}

void PdfFloatingToolbox::underlineCb(GtkButton* button, PdfFloatingToolbox* pft) {
    pft->createStrokes(PdfMarkerStyle::POS_TEXT_BOTTOM, PdfMarkerStyle::WIDTH_TEXT_LINE, 230);
    pft->userCancelSelection();
}

void PdfFloatingToolbox::strikethroughCb(GtkButton* button, PdfFloatingToolbox* pft) {
    pft->createStrokes(PdfMarkerStyle::POS_TEXT_MIDDLE, PdfMarkerStyle::WIDTH_TEXT_LINE, 230);
    pft->userCancelSelection();
}

void PdfFloatingToolbox::show() {
    if (!gtk_widget_get_visible(this->floatingToolbox)) {
        gtk_widget_set_visible(this->floatingToolbox, true);
    } else if (this->overlay) {
        gtk_widget_queue_allocate(GTK_WIDGET(this->overlay.get()));
    }
    gtk_widget_set_visible(theMainWindow->get("pdfTbTextActions"), !this->objectSelection);
    auto* palette = theMainWindow->get("pdfTbPalette");
    const auto* description = objectSelection ? _("Recolor selected highlight") : _("Highlight colors");
    gtk_widget_set_tooltip_text(palette, description);
    gtk_accessible_update_property(GTK_ACCESSIBLE(palette), GTK_ACCESSIBLE_PROPERTY_LABEL, description, -1);
}

void PdfFloatingToolbox::copyTextToClipboard() {
    if (!this->pdfElemSelection) {
        return;
    }
    GdkClipboard* clipboard = gtk_widget_get_clipboard(this->theMainWindow->getWindow());
    if (const std::string& text = this->pdfElemSelection->getSelectedText(); !text.empty()) {
        gdk_clipboard_set_text(clipboard, text.c_str());
    }
}

void PdfFloatingToolbox::createStrokes(PdfMarkerStyle position, PdfMarkerStyle width, int markerOpacity) {
    if (!this->pdfElemSelection) {
        return;
    }
    const size_t pdfPageNo = this->pdfElemSelection->getSelectionPageNr();
    const size_t currentPage = theMainWindow->getXournal()->getCurrentPage();

    // Get the PDF page that the current page corresponds to.
    // It should be the same as the PDF page of the selection.
    auto doc = this->theMainWindow->getControl()->getDocument();
    doc->lock_shared();
    PageRef currentPageRef = doc->getPage(currentPage);
    const size_t pdfPageOfCurrentPage = currentPageRef ? currentPageRef->getPdfPageNr() : npos;
    doc->unlock_shared();

    if (!currentPageRef || pdfPageOfCurrentPage != pdfPageNo) {
        // There's probably a bug that violates our assumptions, so no-op.
        g_warning("The current page's PDF page is not the same as the PDF page of the selection!");
        return;
    }

    const auto textRects = this->pdfElemSelection->getSelectedTextRects();
    if (textRects.empty()) {
        return;
    }

    auto* control = this->theMainWindow->getControl();
    PageRef page = control->getCurrentPage();
    Layer* layer = page->getSelectedLayer();

    Range dirtyRange;
    Range recolorRange;
    std::vector<ElementPtr> strokes;
    auto colorUndo = std::make_unique<ColorUndoAction>(page, layer);
    bool recolored = false;

    const bool canUpdateExistingHighlight =
            position == PdfMarkerStyle::POS_TEXT_MIDDLE && width == PdfMarkerStyle::WIDTH_TEXT_HEIGHT;
    const Color strokeColor = canUpdateExistingHighlight ? this->color : this->textColor;

    doc->lock();
    for (XojPdfRectangle rect: textRects) {
        const double topOfLine = std::min(rect.y1, rect.y2);
        const double middleOfLine = (rect.y1 + rect.y2) / 2;
        const double bottomOfLine = std::max(rect.y1, rect.y2);
        const double rectWidth = std::abs(rect.y2 - rect.y1);

        // the center line position of stroke
        const double h = position == PdfMarkerStyle::POS_TEXT_BOTTOM ? bottomOfLine :
                         position == PdfMarkerStyle::POS_TEXT_MIDDLE ? middleOfLine :
                                                                       topOfLine;
        // the width of stroke
        const double w = width == PdfMarkerStyle::WIDTH_TEXT_LINE ? 1 : rectWidth;

        bool foundExistingHighlight = false;
        if (canUpdateExistingHighlight) {
            for (auto& element: layer->getElements()) {
                auto* existingStroke = dynamic_cast<Stroke*>(element.get());
                if (!existingStroke || !isPdfHighlightForRect(*existingStroke, rect)) {
                    continue;
                }

                const Color oldColor = existingStroke->getColor();
                if (oldColor != strokeColor) {
                    existingStroke->setColor(strokeColor);
                    colorUndo->addStroke(existingStroke, oldColor, strokeColor);
                    recolorRange = recolorRange.unite(Range(existingStroke->getBoundingBox()));
                    recolored = true;
                }
                foundExistingHighlight = true;
                break;
            }
        }

        if (foundExistingHighlight) {
            continue;
        }

        auto stroke = std::make_unique<Stroke>();
        stroke->setColor(strokeColor);
        stroke->setFill(markerOpacity);
        stroke->setToolType(StrokeTool::HIGHLIGHTER);
        stroke->setWidth(w);
        stroke->addPoint(Point(rect.x1, h, -1));
        stroke->addPoint(Point(rect.x2, h, -1));
        stroke->setStrokeCapStyle(StrokeCapStyle::BUTT);

        dirtyRange.addPoint(rect.x1, h - 0.5 * w);
        dirtyRange.addPoint(rect.x2, h + 0.5 * w);

        strokes.push_back(std::move(stroke));
    }

    std::vector<const Element*> strokePtrs(strokes.size());
    std::transform(strokes.begin(), strokes.end(), strokePtrs.begin(), [](auto& e) { return e.get(); });

    for (auto&& s: strokes) {
        layer->addElement(std::move(s));
    }
    doc->unlock();

    if (!strokePtrs.empty()) {
        page->fireElementsChanged(strokePtrs, dirtyRange);
    }
    if (recolored) {
        page->fireRangeChanged(recolorRange);
    }

    auto undoAct = std::make_unique<GroupUndoAction>();
    if (recolored) {
        undoAct->addAction(std::move(colorUndo));
    }
    for (auto* stroke: strokePtrs) {
        undoAct->addAction(std::make_unique<InsertUndoAction>(page, layer, stroke));
    }
    if (recolored || !strokePtrs.empty()) {
        control->getUndoRedoHandler()->addUndoAction(std::move(undoAct));
    }
}

void PdfFloatingToolbox::switchSelectTypeCb(GtkButton* button, PdfFloatingToolbox* pft) {
    if (!pft->pdfElemSelection) {
        return;
    }
    auto* toolHandler = pft->theMainWindow->getControl()->getToolHandler();
    const ToolType activeType = toolHandler->getToolType();
    ToolType type = activeType;

    if (activeType == ToolType::TOOL_SMART_SELECT) {
        type = pft->selectionStyle == XojPdfPageSelectionStyle::Linear ? ToolType::TOOL_SELECT_PDF_TEXT_RECT :
                                                                         ToolType::TOOL_SELECT_PDF_TEXT_LINEAR;
    } else {
        type = activeType == ToolType::TOOL_SELECT_PDF_TEXT_LINEAR ? ToolType::TOOL_SELECT_PDF_TEXT_RECT :
                                                                     ToolType::TOOL_SELECT_PDF_TEXT_LINEAR;
    }

    // Smart Select remains the active tool while the toolbox changes only
    // the style used to recompute the current PDF selection.
    if (activeType != ToolType::TOOL_SMART_SELECT) {
        pft->theMainWindow->getControl()->selectTool(type);
    }

    pft->selectionStyle = PdfElemSelection::selectionStyleForToolType(type);
    pft->pdfElemSelection->setToolType(type);
    pft->pdfElemSelection->finalizeSelection(pft->selectionStyle);
}

bool PdfFloatingToolbox::isHidden() const { return !gtk_widget_is_visible(this->floatingToolbox); }
