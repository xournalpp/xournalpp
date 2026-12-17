#include "PageView.h"

#include <algorithm>  // for max, find_if
#include <cinttypes>  // for int64_t
#include <cmath>      // for abs
#include <cstdint>    // for int64_t
#include <cstdlib>    // for size_t
#include <cstring>    // for memcpy
#include <iomanip>    // for operator<<, quoted
#include <memory>     // for unique_ptr, make_...
#include <optional>   // for optional
#include <sstream>    // for operator<<, basic...
#include <tuple>      // for tuple, tie
#include <utility>    // for move

#include <adwaita.h>         // for AdwToast
#include <gdk/gdk.h>         // for GdkRectangle, Gdk...
#include <gdk/gdkkeysyms.h>  // for GDK_KEY_Escape
#include <glib-object.h>     // for G_CALLBACK, g_sig...
#include <glib.h>            // for gint, g_free, g_g...
#include <graphene.h>        // for graphene_rect_t
#include <gtk/gtk.h>         // for GtkWidget, gtk_co...

#include "control/AudioController.h"                  // for AudioController
#include "control/Control.h"                          // for Control
#include "control/LatexController.h"                  // for LatexController
#include "control/ScrollHandler.h"                    // for ScrollHandler
#include "control/SearchControl.h"                    // for SearchControl
#include "control/Tool.h"                             // for Tool
#include "control/ToolEnums.h"                        // for DRAWING_TYPE_SPLINE
#include "control/ToolHandler.h"                      // for ToolHandler
#include "control/jobs/XournalScheduler.h"            // for XournalScheduler
#include "control/layer/LayerController.h"            // for LayerControl
#include "control/settings/Settings.h"                // for Settings
#include "control/shaperecognizer/ShapeRecognizer.h"  // for ShapeRecognizer
#include "control/tools/ArrowHandler.h"               // for ArrowHandler
#include "control/tools/CoordinateSystemHandler.h"    // for CoordinateSystemH...
#include "control/tools/EditSelection.h"              // for EditSelection
#include "control/tools/EllipseHandler.h"             // for EllipseHandler
#include "control/tools/EraseHandler.h"               // for EraseHandler
#include "control/tools/ImageHandler.h"               // for ImageHandler
#include "control/tools/ImageSizeSelection.h"         // for ImageSizeSelection
#include "control/tools/InputHandler.h"               // for InputHandler
#include "control/tools/LaserPointerHandler.h"        // for LaserPointerHandler
#include "control/tools/LinkHandler.h"                // for LinkHandler
#include "control/tools/PdfElemSelection.h"           // for PdfElemSelection
#include "control/tools/RectangleHandler.h"           // for RectangleHandler
#include "control/tools/RulerHandler.h"               // for RulerHandler
#include "control/tools/Selector.h"                   // for RectangularSelector
#include "control/tools/SplineHandler.h"              // for SplineHandler
#include "control/tools/StrokeHandler.h"              // for StrokeHandler
#include "control/tools/TextEditor.h"                 // for TextEditor, TextE...
#include "control/tools/VerticalToolHandler.h"        // for VerticalToolHandler
#include "enums/Action.enum.h"                        // for Action::NAVIGATE_BACK
#include "gui/MainWindow.h"                           // for MainWindow
#include "gui/MediaAnimationController.h"             // for MediaAnimationController
#include "gui/PdfFloatingToolbox.h"                   // for PdfFloatingToolbox
#include "gui/SearchBar.h"                            // for SearchBar
#include "gui/inputdevices/PositionInputData.h"       // for PositionInputData
#include "gui/scroll/ScrollHandling.h"                // for ScrollHandling
#include "gui/widgets/CanvasProfiler.h"               // for CanvasProfiler
#include "gui/widgets/XournalWidget.h"                // for gtk_xournal_get_profiler
#include "model/Document.h"                           // for Document
#include "model/Element.h"                            // for Element, ELEMENT_...
#include "model/Layer.h"                              // for Layer, Layer::Index
#include "model/LinkDestination.h"                    // for LinkDestination
#include "model/PageRef.h"                            // for PageRef
#include "model/PageType.h"                           // for PageType
#include "model/Stroke.h"                             // for Stroke
#include "model/TexImage.h"                           // for TexImage
#include "model/Text.h"                               // for Text
#include "model/XojPage.h"                            // for XojPage
#include "pdf/base/XojPdfAction.h"                    // for XojPdfAction
#include "pdf/base/XojPdfDocument.h"                  // for XojPdfDocument
#include "pdf/base/XojPdfPage.h"                      // for XojPdfRectangle
#include "undo/DeleteUndoAction.h"                    // for DeleteUndoAction
#include "undo/InsertUndoAction.h"                    // for InsertUndoAction
#include "undo/MoveUndoAction.h"                      // for MoveUndoAction
#include "undo/TextBoxUndoAction.h"                   // for TextBoxUndoAction
#include "undo/UndoRedoHandler.h"                     // for UndoRedoHandler
#include "util/Assert.h"                              // for xoj_assert
#include "util/Color.h"                               // for rgb_to_GdkRGBA
#include "util/Range.h"                               // for Range
#include "util/Rectangle.h"                           // for Rectangle
#include "util/Util.h"                                // for npos
#include "util/XojMsgBox.h"                           // for XojMsgBox
#include "util/glib_casts.h"                          // for closure_notify_cb
#include "util/i18n.h"                                // for _F, FC, FS, _
#include "util/raii/CLibrariesSPtr.h"                 // for adopt
#include "util/safe_casts.h"                          // for ceil_cast, floor_cast, round_cast
#include "util/serdesstream.h"                        // for serdes_stream
#include "view/DebugShowRepaintBounds.h"              // for IF_DEBUG_REPAINT
#include "view/background/BackgroundView.h"           // for BackgroundView
#include "view/overlays/OverlayView.h"                // for OverlayView, Tool...
#include "view/overlays/PdfElementSelectionView.h"    // for PdfElementSelecti...
#include "view/overlays/SearchResultView.h"           // for SearchResultView
#include "view/overlays/SelectorView.h"               // for SelectionView
#include "view/overlays/TextEditionView.h"            // for TextEditionView

#include "PageViewFindObjectHelper.h"  // for SelectObject, Pla...
#include "RepaintHandler.h"            // for RepaintHandler
#include "XournalView.h"               // for XournalView
#include "XournalppCursor.h"           // for XournalppCursor
#include "filesystem.h"                // for path

class OverlayBase;

using std::string;
using xoj::util::Rectangle;

namespace {
bool followsPdfLinksOnClick(ToolType t);
void followPdfLink(Control* control, const LinkDestination& dest);
}  // namespace

XojPageView::XojPageView(XournalView* xournal, const PageRef& page):
        page(page),
        xournal(xournal),
        settings(xournal->getControl()->getSettings()),
        eraser(std::make_unique<EraseHandler>(xournal->getControl()->getUndoRedoHandler(),
                                              xournal->getControl()->getDocument(), this->page,
                                              xournal->getControl()->getToolHandler(), this)),
        straightLineConstraint(std::make_unique<StraightLineConstraintState>()),
        shapeRecognizer(std::make_unique<ShapeRecognizer>()),
        oldtext(nullptr) {
    this->registerToHandler(this->page);
}

XojPageView::~XojPageView() {
    this->unregisterFromHandler();

    if (this->xournal) {
        if (auto* mc = this->xournal->getMediaAnimationController()) {
            mc->onPageViewRemoved(this);
        }
    }

    this->xournal->getControl()->getScheduler()->removePage(this);

    this->overlayViews.clear();
    endText();
    deleteViewBuffer();  // Ensures the mutex is locked during the buffer's destruction
}

void XojPageView::addOverlayView(std::unique_ptr<xoj::view::OverlayView> overlay) {
    this->overlayViews.emplace_back(std::move(overlay));
}

void XojPageView::setIsVisible(bool visible) {
    this->visible = visible;
    if (!visible) {
        clearHover(true);
    }
}

void XojPageView::deleteViewBuffer() {
    {
        std::lock_guard lock(this->drawingMutex);
        this->buffer.reset();
        this->textureCache.reset();
        this->markBufferFullDirtyLocked();
    }
    if (this->xournal) {
        if (auto* mc = this->xournal->getMediaAnimationController()) {
            mc->recordViewBufferCleared(this);
        }
    }
    std::lock_guard rectLock(this->repaintRectMutex);
    this->rerenderTargetScheduled = false;
}

bool XojPageView::tryDeleteViewBuffer() {
    {
        std::unique_lock lock(this->drawingMutex, std::try_to_lock);
        if (!lock.owns_lock()) {
            return false;
        }
        this->buffer.reset();
        this->textureCache.reset();
        this->markBufferFullDirtyLocked();
    }
    if (this->xournal) {
        if (auto* mc = this->xournal->getMediaAnimationController()) {
            mc->recordViewBufferCleared(this);
        }
    }
    std::lock_guard rectLock(this->repaintRectMutex);
    this->rerenderTargetScheduled = false;
    return true;
}

void XojPageView::clearTextureCache() {
    std::lock_guard lock(this->drawingMutex);
    this->textureCache.reset();
    this->bufferFullDirty = true;
    this->bufferDirtyRange = Range();
}

uint64_t XojPageView::getBufferGeneration() const {
    std::lock_guard lock(this->drawingMutex);
    return this->bufferGeneration;
}

void XojPageView::markBufferFullDirtyLocked() {
    ++this->bufferGeneration;
    this->bufferFullDirty = true;
    this->bufferDirtyRange = Range();
}

void XojPageView::markBufferRangeDirtyLocked(const Range& rg) {
    ++this->bufferGeneration;
    if (!this->bufferFullDirty) {
        if (rg.isValid() && !rg.empty()) {
            this->bufferDirtyRange = this->bufferDirtyRange.isValid() ? this->bufferDirtyRange.unite(rg) : rg;
        } else {
            this->bufferFullDirty = true;
            this->bufferDirtyRange = Range();
        }
    }
}

auto XojPageView::containsPoint(int x, int y, bool local) const -> bool {
    if (!local) {
        auto p = this->getPixelPosition();
        return p.x <= x && x <= p.x + this->getDisplayWidth() && p.y <= y && y <= p.y + this->getDisplayHeight();
    }


    return x >= 0 && y >= 0 && x <= this->getWidth() && y <= this->getHeight();
}

auto XojPageView::searchTextOnPage(const std::string& text, size_t index, size_t* occurrences,
                                   XojPdfRectangle* matchRect) -> bool {
    if (!this->search) {
        if (text.empty()) {
            return true;
        }

        auto pNr = this->page->getPdfPageNr();
        XojPdfPageSPtr pdf = nullptr;
        if (pNr != npos) {
            Document* doc = xournal->getControl()->getDocument();

            doc->lock_shared();
            pdf = doc->getPdfPage(pNr);
            doc->unlock_shared();
        }
        this->search = std::make_unique<SearchControl>(page, pdf);
        this->overlayViews.emplace_back(std::make_unique<xoj::view::SearchResultView>(
                this->search.get(), this, settings->getSelectionColor(), settings->getActiveSelectionColor()));
    }

    bool found = this->search->search(text, index, occurrences, matchRect);

    repaintPage();

    return found;
}

void XojPageView::endText() {
    if (this->textEditor) {
        this->lastHoverSample.reset();
        this->textEditor.reset();
        this->xournal->getControl()->setStatusTextEditing(false);
        this->xournal->getCursor()->setSmartSelectText(false);
    }
}

void XojPageView::endLink() { this->linkHandler.reset(); }

void XojPageView::startText(double x, double y) {
    this->xournal->endTextAllPages(this);
    this->xournal->getControl()->getSearchBar()->showSearchBar(false);

    if (this->textEditor != nullptr) {
        if (!this->textEditor->isEventInEditor(x, y)) {
            endText();
        } else {
            this->textEditor->mousePressed(x, y);
        }
    }

    if (this->textEditor == nullptr) {
        this->textEditor = std::make_unique<TextEditor>(xournal->getControl(), page, xournal->getWidget(), x, y);
        this->overlayViews.emplace_back(std::make_unique<xoj::view::TextEditionView>(this->textEditor.get(), this));
        this->xournal->getControl()->setStatusTextEditing(true);
    }
    this->xournal->getCursor()->setSmartSelectText(true);
}

std::shared_ptr<XojPdfPage> XojPageView::getHitTestPage() {
    const auto number = this->page->getPdfPageNr();
    if (number == npos) {
        hitTestPage.reset();
        hitTestPageNumber.reset();
        return nullptr;
    }
    if (!hitTestPage || hitTestPageNumber != number) {
        auto* document = xournal->getControl()->getDocument();
        std::shared_lock lock(*document);
        hitTestPage = document->getPdfPage(number);
        hitTestPageNumber = number;
    }
    return hitTestPage;
}

bool XojPageView::smartSelectTextAtPress() {
    auto pdf = getHitTestPage();
    return pdf && pdf->hasTextAt(this->smartSelectStartX, this->smartSelectStartY);
}

void XojPageView::startSmartSelectDelegate(double x, double y) {
    xoj_assert(this->smartSelectActive);
    xoj_assert(this->smartSelectState == SmartSelectState::Undecided);

    auto* control = this->xournal->getControl();
    auto* pdfToolbox = control->getWindow()->getPdfToolbox();

    const bool selectPdf = this->smartSelectAlt || (!this->smartSelectShift && this->smartSelectTextAtPress());
    if (selectPdf) {
        this->smartSelectState = SmartSelectState::PdfText;
        this->xournal->clearSelection();
        if (pdfToolbox->hasSelection()) {
            pdfToolbox->userCancelSelection();
        }

        if (this->page->getPdfPageNr() != npos) {
            pdfToolbox->selectionStyle = XojPdfPageSelectionStyle::Linear;
            auto selection = pdfToolbox->newSelection(this->smartSelectStartX, this->smartSelectStartY);
            this->overlayViews.emplace_back(std::make_unique<xoj::view::PdfElementSelectionView>(
                    selection, this, this->settings->getSelectionColor()));
            pdfToolbox->getSelection()->setToolType(TOOL_SELECT_PDF_TEXT_LINEAR);
            pdfToolbox->getSelection()->currentPos(x, y, XojPdfPageSelectionStyle::Linear);
        }
        return;
    }

    this->smartSelectState = SmartSelectState::Rectangle;
    if (!this->smartSelectShift) {
        this->xournal->clearSelection();
    }
    if (pdfToolbox->hasSelection()) {
        pdfToolbox->userCancelSelection();
    }

    this->selector = std::make_unique<RectangularSelector>(this->smartSelectStartX, this->smartSelectStartY);
    this->overlayViews.emplace_back(
            std::make_unique<xoj::view::SelectorView>(this->selector.get(), this, this->settings->getSelectionColor()));
    this->selector->currentPos(x, y);
}

void XojPageView::finalizeSmartSelect(const PositionInputData& pos) {
    if (!this->smartSelectActive) {
        return;
    }

    Control* control = this->xournal->getControl();
    auto* pdfToolbox = control->getWindow()->getPdfToolbox();
    const double zoom = this->xournal->getZoom();
    const double x = pos.x / zoom;
    const double y = pos.y / zoom;

    switch (this->smartSelectState) {
        case SmartSelectState::Undecided:
            this->xournal->clearSelection();
            if (pdfToolbox->hasSelection()) {
                pdfToolbox->userCancelSelection();
                this->repaintPage();
            }
            break;

        case SmartSelectState::ObjectMove:
            // PenInputHandler normally calls mouseUp() before this page event;
            // keep direct callers from leaving a selection in a moving state.
            if (auto* selection = this->xournal->getSelection(); selection && selection->isMoving()) {
                selection->mouseUp();
            }
            break;

        case SmartSelectState::Rectangle: {
            if (this->selector) {
                const bool aggregate = this->smartSelectShift && this->xournal->getSelection();
                const size_t layerOfFinalizedSel =
                        this->selector->finalize(this->page, aggregate, control->getDocument());

                if (layerOfFinalizedSel) {
                    this->xournal->setSelection([&]() {
                        if (aggregate) {
                            auto selected = this->selector->releaseElements();
                            return SelectionFactory::addElementsFromActiveLayer(control, this->xournal->getSelection(),
                                                                                selected);
                        }

                        control->getLayerController()->switchToLay(layerOfFinalizedSel);
                        return SelectionFactory::createFromElementsOnActiveLayer(control, this->page, this,
                                                                                 this->selector->releaseElements());
                    }()
                                                        .release());
                } else if (this->selector->userTapped(zoom)) {
                    if (aggregate) {
                        SelectObject(this).atAggregate(x, y);
                    } else {
                        SelectObject(this).at(x, y);
                    }
                }
                this->selector.reset();
            }
            break;
        }

        case SmartSelectState::PdfText:
            if (auto* selection = pdfToolbox->getSelection(); selection && !selection->isFinalized()) {
                if (selection->finalizeSelectionAndRepaint(pdfToolbox->selectionStyle)) {
                    // The toolbox is only useful when text was actually selected.
                    this->showPdfToolbox(pos);
                } else {
                    pdfToolbox->userCancelSelection();
                    this->repaintPage();
                }
            }
            break;
    }

    this->smartSelectActive = false;
    this->smartSelectState = SmartSelectState::Undecided;
    this->smartSelectShift = false;
    this->smartSelectAlt = false;
}

void XojPageView::cancelSmartSelect() {
    if (!this->smartSelectActive) {
        return;
    }

    if (this->selector) {
        this->selector->getViewPool()->dispatchAndClear(xoj::view::SelectorView::DELETE_VIEWS_REQUEST,
                                                        Range(0, 0, this->getWidth(), this->getHeight()));
        this->selector.reset();
    }

    auto* pdfToolbox = this->xournal->getControl()->getWindow()->getPdfToolbox();
    if (pdfToolbox->hasSelection() && !pdfToolbox->getSelection()->isFinalized()) {
        pdfToolbox->userCancelSelection();
        this->repaintPage();
    }

    if (this->smartSelectState == SmartSelectState::ObjectMove) {
        if (auto* selection = this->xournal->getSelection(); selection && selection->isMoving()) {
            selection->mouseUp();
        }
    }

    this->smartSelectActive = false;
    this->smartSelectState = SmartSelectState::Undecided;
    this->smartSelectShift = false;
    this->smartSelectAlt = false;
}

void XojPageView::startLink() {
    this->xournal->endLinkAllPages(this);
    if (this->linkHandler == nullptr) {
        this->linkHandler = std::make_unique<LinkHandler>(xournal);
        this->overlayViews.emplace_back(this->linkHandler->createView(this));
    }
}

#ifndef NDEBUG
// used in xoj_assert()
[[maybe_unused]] static bool hasNoViewOf(const std::vector<std::unique_ptr<xoj::view::OverlayView>>& views,
                                         const OverlayBase* o) {
    return std::find_if(views.begin(), views.end(), [o](auto& v) { return v->isViewOf(o); }) == views.end();
}
#endif

static void eraseViewsOf(std::vector<std::unique_ptr<xoj::view::OverlayView>>& views, const OverlayBase* o) {
    views.erase(std::remove_if(views.begin(), views.end(), [o](auto& v) { return v->isViewOf(o); }), views.end());
    xoj_assert(hasNoViewOf(views, o));
}

void XojPageView::endSpline() {
    if (SplineHandler* h = dynamic_cast<SplineHandler*>(this->inputHandler.get()); h) {
        h->finalizeSpline();
        xoj_assert(hasNoViewOf(overlayViews, inputHandler.get()));
        this->inputHandler.reset();
    }
}

void XojPageView::resetShapeRecognizer() {
    if (this->shapeRecognizer) {
        this->shapeRecognizer->resetRecognizer();
    }
    this->shapeRecognizerLayer = nullptr;
}

void XojPageView::cancelActiveToolInput() {
    this->currentSequenceDeviceId.reset();
    this->pdfLinkPress.reset();
    this->inLatex = false;
    this->inLatexDoubleClick = false;
    this->startEditingOnButtonRelease = false;
    this->cancelSmartSelect();

    if (this->inputHandler) {
        if (auto* h = dynamic_cast<SplineHandler*>(this->inputHandler.get()); h) {
            h->finalizeSpline();
        } else {
            this->inputHandler->onSequenceCancelEvent();
        }
        eraseViewsOf(this->overlayViews, this->inputHandler.get());
        this->inputHandler.reset();
    }

    if (this->laserPointer) {
        this->laserPointer->onSequenceCancelEvent();
    }

    finalizeEraser();

    if (this->verticalSpace) {
        auto* control = this->xournal->getControl();
        control->getUndoRedoHandler()->addUndoAction(this->verticalSpace->finalize());
        this->verticalSpace.reset();
    }

    if (this->imageSizeSelection) {
        eraseViewsOf(this->overlayViews, this->imageSizeSelection.get());
        this->imageSizeSelection.reset();
    }
}

void XojPageView::deleteLaserPointerHandler() {
    xoj_assert(hasNoViewOf(overlayViews, laserPointer.get()));
    laserPointer.reset();
}

void XojPageView::finalizeEraser() {
    if (!this->inEraser) {
        return;
    }
    this->inEraser = false;
    auto* control = this->xournal->getControl();
    Document* doc = control->getDocument();
    doc->lock();
    auto undoAction = this->eraser->finalize();
    doc->unlock();
    if (undoAction) {
        control->getUndoRedoHandler()->addUndoAction(std::move(undoAction));
    }
}

auto XojPageView::onButtonPressEvent(const PositionInputData& pos) -> bool {
    if (currentSequenceDeviceId) {
        // An input sequence is already under way from another device
        return false;
    }
    currentSequenceDeviceId = pos.deviceId;
    clearHover();
    this->xournal->getControl()->getWindow()->getPdfToolbox()->hide();

    Control* control = xournal->getControl();

    if (!this->selected) {
        control->firePageSelected(this->page);
    }

    ToolHandler* h = control->getToolHandler();

    double x = pos.x;
    double y = pos.y;

    if (x < 0 || y < 0) {
        return false;
    }

    double zoom = xournal->getZoom();
    x /= zoom;
    y /= zoom;

    XournalppCursor* cursor = xournal->getCursor();
    cursor->setMouseDown(true);

    // PDF links: a click with a non-drawing tool follows them, Ctrl+click with any tool (see onButtonReleaseEvent)
    this->pdfLinkPress.reset();
    if (const ToolType tt = h->getToolType(); tt != TOOL_LINK && !this->textEditor) {
        const bool ctrl = pos.isControlDown();
        const bool onClick = followsPdfLinksOnClick(tt);
        if (ctrl || onClick) {
            if (auto link = pdfLinkAt(x, y)) {
                bool objectHere = false;
                if (tt == TOOL_SMART_SELECT && !ctrl) {  // a click on an object selects it, not the link below
                    SelectObject hit(this);
                    hit.findAt(x, y, false, false);
                    objectHere = hit.getMatch() != nullptr;
                }
                if (!objectHere) {
                    ScrollHandling* scroll = xournal->getScrollHandling();
                    this->pdfLinkPress = PdfLinkPress{*link,
                                                      pos.x,
                                                      pos.y,
                                                      gtk_adjustment_get_value(scroll->getHorizontal()),
                                                      gtk_adjustment_get_value(scroll->getVertical()),
                                                      ctrl && !onClick};
                    if (this->pdfLinkPress->consumed) {
                        return true;  // no stroke, no eraser: the release follows the link
                    }
                }
            }
        }
    }

    if (((h->getToolType() == TOOL_PEN || h->getToolType() == TOOL_HIGHLIGHTER) &&
         h->getDrawingType() != DRAWING_TYPE_SPLINE) ||
        (h->getToolType() == TOOL_ERASER && h->getEraserType() == ERASER_TYPE_WHITEOUT)) {

        if (this->inputHandler) {
            /**
             * Due to https://github.com/xournalpp/xournalpp/issues/4377
             * some devices under some configurations can start an action while another one has already started
             * This is a workaround to avoid mem leaks and segfaults
             * This `if` statement can probably be replaced by an `assert` once #4377 is fixed
             */
            g_warning("InputHandler already exists upon XojPageView::onButtonPressEvent. Deleting it (and its views)");
            eraseViewsOf(this->overlayViews, this->inputHandler.get());
            this->inputHandler.reset();
        }

        Control* control = this->xournal->getControl();
        switch (h->getDrawingType()) {
            case DRAWING_TYPE_LINE:
                this->inputHandler = std::make_unique<RulerHandler>(control, getPage());
                break;
            case DRAWING_TYPE_RECTANGLE:
                this->inputHandler = std::make_unique<RectangleHandler>(control, getPage());
                break;
            case DRAWING_TYPE_ELLIPSE:
                this->inputHandler = std::make_unique<EllipseHandler>(control, getPage());
                break;
            case DRAWING_TYPE_ARROW:
                this->inputHandler = std::make_unique<ArrowHandler>(control, getPage(), false);
                break;
            case DRAWING_TYPE_DOUBLE_ARROW:
                this->inputHandler = std::make_unique<ArrowHandler>(control, getPage(), true);
                break;
            case DRAWING_TYPE_COORDINATE_SYSTEM:
                this->inputHandler = std::make_unique<CoordinateSystemHandler>(control, getPage());
                break;
            default:
                if (this->shapeRecognizerLayer != this->page->getSelectedLayer()) {
                    this->shapeRecognizer->resetRecognizer();
                    this->shapeRecognizerLayer = this->page->getSelectedLayer();
                }
                this->inputHandler = std::make_unique<StrokeHandler>(control, getPage(), *this->straightLineConstraint,
                                                                     *this->shapeRecognizer);
        }
        this->inputHandler->onButtonPressEvent(pos, zoom);
        this->overlayViews.emplace_back(this->inputHandler->createView(this));

    } else if ((h->getToolType() == TOOL_PEN || h->getToolType() == TOOL_HIGHLIGHTER) &&
               h->getDrawingType() == DRAWING_TYPE_SPLINE) {
        if (!this->inputHandler) {
            this->inputHandler = std::make_unique<SplineHandler>(this->xournal->getControl(), getPage());
            this->inputHandler->onButtonPressEvent(pos, zoom);
            this->overlayViews.emplace_back(this->inputHandler->createView(this));
        } else {
            this->inputHandler->onButtonPressEvent(pos, zoom);
        }
    } else if (h->getToolType() == TOOL_ERASER) {
        this->eraser->erase(x, y);
        this->inEraser = true;
    } else if (h->getToolType() == TOOL_LASER_POINTER_PEN || h->getToolType() == TOOL_LASER_POINTER_HIGHLIGHTER) {
        if (!this->laserPointer) {
            this->laserPointer = std::make_unique<LaserPointerHandler>(this, control, getPage());
            this->laserPointer->onButtonPressEvent(pos, zoom);
            this->overlayViews.emplace_back(this->laserPointer->createView(this));
        } else {
            this->laserPointer->onButtonPressEvent(pos, zoom);
        }
    } else if (h->getToolType() == TOOL_VERTICAL_SPACE) {
        if (this->verticalSpace) {
            control->getUndoRedoHandler()->addUndoAction(this->verticalSpace->finalize());
            this->verticalSpace.reset();
        }
        auto* zoomControl = this->getXournal()->getControl()->getZoomControl();
        this->verticalSpace = std::make_unique<VerticalToolHandler>(this->page, this->getXournal()->getControl(), y,
                                                                    pos.isControlDown());
        this->overlayViews.emplace_back(this->verticalSpace->createView(this, zoomControl, this->settings));
    } else if (h->getToolType() == TOOL_SELECT_RECT || h->getToolType() == TOOL_SELECT_REGION ||
               h->getToolType() == TOOL_SELECT_MULTILAYER_RECT || h->getToolType() == TOOL_SELECT_MULTILAYER_REGION ||
               h->getToolType() == TOOL_PLAY_OBJECT || h->getToolType() == TOOL_SELECT_OBJECT ||
               h->getToolType() == TOOL_SELECT_PDF_TEXT_LINEAR || h->getToolType() == TOOL_SELECT_PDF_TEXT_RECT ||
               h->getToolType() == TOOL_SMART_SELECT) {
        if (h->getToolType() == TOOL_SMART_SELECT) {
            if (this->textEditor) {
                if (this->textEditor->isEventInEditor(x, y)) {
                    // While Smart Select has opened a text editor, clicks in
                    // that text must continue to place the editor cursor
                    // rather than start a new selection gesture.
                    this->textEditor->mousePressed(x, y);
                    return true;
                }
                // Clicking elsewhere commits the current text edit before
                // Smart Select handles the new gesture.
                this->endText();
            }
            this->smartSelectActive = true;
            this->smartSelectState = SmartSelectState::Undecided;
            this->smartSelectStartX = x;
            this->smartSelectStartY = y;
            this->smartSelectShift = pos.isShiftDown();
            this->smartSelectAlt = pos.isAltDown();

            // Modifiers explicitly reserve the gesture for rectangle/PDF
            // routing.  A normal press first tries the existing object hit
            // testing rules, then starts moving immediately when it succeeds.
            if (!this->smartSelectShift && !this->smartSelectAlt) {
                SelectObject select(this);
                if (select.at(x, y)) {
                    this->smartSelectState = SmartSelectState::ObjectMove;
                    if (auto* selection = this->xournal->getSelection(); selection) {
                        // EditSelection::mouseDown() expects display pixels and
                        // performs the zoom conversion itself.  x/y are already
                        // document coordinates here, so pass the original press
                        // position to preserve the grab offset.
                        selection->mouseDown(CURSOR_SELECTION_MOVE, pos.x, pos.y);
                    }
                    if (auto* pdfToolbox = control->getWindow()->getPdfToolbox(); pdfToolbox->hasSelection()) {
                        pdfToolbox->userCancelSelection();
                    }
                }
            }
        } else if (h->getToolType() == TOOL_SELECT_RECT) {
            if (!selector) {
                this->selector = std::make_unique<RectangularSelector>(x, y);
                this->overlayViews.emplace_back(std::make_unique<xoj::view::SelectorView>(
                        this->selector.get(), this, this->settings->getSelectionColor()));
            } else {
                xoj_assert_message(
                        settings->getInputSystemTPCButtonEnabled(),
                        "the selection has already been created by a stylus button press while the stylus was "
                        "hovering!");
            }
        } else if (h->getToolType() == TOOL_SELECT_REGION) {
            if (!selector) {
                this->selector = std::make_unique<LassoSelector>(x, y);
                this->overlayViews.emplace_back(std::make_unique<xoj::view::SelectorView>(
                        this->selector.get(), this, this->settings->getSelectionColor()));
            } else {
                xoj_assert_message(
                        settings->getInputSystemTPCButtonEnabled(),
                        "the selection has already been created by a stylus button press while the stylus was "
                        "hovering!");
            }
        } else if (h->getToolType() == TOOL_SELECT_MULTILAYER_RECT) {
            if (!selector) {
                this->selector = std::make_unique<RectangularSelector>(x, y, /*multiLayer*/ true);
                this->overlayViews.emplace_back(std::make_unique<xoj::view::SelectorView>(
                        this->selector.get(), this, this->settings->getSelectionColor()));
            } else {
                xoj_assert_message(
                        settings->getInputSystemTPCButtonEnabled(),
                        "the selection has already been created by a stylus button press while the stylus was "
                        "hovering!");
            }
        } else if (h->getToolType() == TOOL_SELECT_MULTILAYER_REGION) {
            if (!selector) {
                this->selector = std::make_unique<LassoSelector>(x, y, /*multiLayer*/ true);
                this->overlayViews.emplace_back(std::make_unique<xoj::view::SelectorView>(
                        this->selector.get(), this, this->settings->getSelectionColor()));
            } else {
                xoj_assert_message(
                        settings->getInputSystemTPCButtonEnabled(),
                        "the selection has already been created by a stylus button press while the stylus was "
                        "hovering!");
            }
        } else if (h->getToolType() == TOOL_SELECT_PDF_TEXT_LINEAR || h->getToolType() == TOOL_SELECT_PDF_TEXT_RECT) {
            // so if we selected something && the pdf selection toolbox is hidden && we hit within the selection
            // we could call the pdf floating toolbox again
            auto* pdfToolbox = control->getWindow()->getPdfToolbox();

            if (pdfToolbox->hasSelection()) {
                bool isPdfToolboxHidden = pdfToolbox->isHidden();
                bool keepOldSelection = isPdfToolboxHidden && pdfToolbox->getSelection()->contains(x, y);
                if (!keepOldSelection) {
                    pdfToolbox->userCancelSelection();
                    repaintPage();
                } else {
                    showPdfToolbox(pos);
                }
            }

            if (this->page->getPdfPageNr() != npos && !pdfToolbox->hasSelection()) {
                pdfToolbox->selectionStyle = PdfElemSelection::selectionStyleForToolType(h->getToolType());
                auto sel = pdfToolbox->newSelection(x, y);
                this->overlayViews.emplace_back(
                        std::make_unique<xoj::view::PdfElementSelectionView>(sel, this, settings->getSelectionColor()));
            }
        } else if (h->getToolType() == TOOL_SELECT_OBJECT) {
            SelectObject select(this);
            if (pos.isShiftDown() && xournal->getSelection()) {
                select.atAggregate(x, y);
            } else {
                select.at(x, y);
            }
        } else if (h->getToolType() == TOOL_PLAY_OBJECT) {
            PlayObject play(this);
            play.at(x, y);
            if (play.playbackStatus) {
                auto& status = *play.playbackStatus;
                if (!status.success) {
                    string message = FS(_F("Unable to play audio recording {1}") % status.filename.u8string());
                    XojMsgBox::showErrorToUser(this->xournal->getControl()->getGtkWindow(), message);
                }
            }
        }
    } else if (h->getToolType() == TOOL_TEXT) {
        startText(x, y);
    } else if (h->getToolType() == TOOL_LATEX) {
        /* The latex dialog will be opened only at the onButtonReleaseEvent. */
        this->inLatex = true;
    } else if (h->getToolType() == TOOL_IMAGE) {
        // start selecting the size for the image
        this->imageSizeSelection = std::make_unique<ImageSizeSelection>(x, y);
        this->overlayViews.emplace_back(std::make_unique<xoj::view::ImageSizeSelectionView>(
                this->imageSizeSelection.get(), this, settings->getSelectionColor()));
    }

    this->onButtonClickEvent(pos);

    return true;
}

auto XojPageView::onButtonClickEvent(const PositionInputData& pos) -> bool { return pos.x >= 0 && pos.y >= 0; }

auto XojPageView::onButtonDoublePressEvent(const PositionInputData& pos) -> bool {
    // This method assumes that it is called after onButtonPressEvent but before
    // onButtonReleaseEvent
    double zoom = this->xournal->getZoom();
    double x = pos.x / zoom;
    double y = pos.y / zoom;
    if (x < 0 || y < 0) {
        return false;
    }

    ToolHandler* toolHandler = this->xournal->getControl()->getToolHandler();
    ToolType toolType = toolHandler->getToolType();
    DrawingType drawingType = toolHandler->getDrawingType();

    if (toolType == TOOL_SMART_SELECT && this->textEditor && this->textEditor->isEventInEditor(x, y)) {
        this->startText(x, y);
        this->textEditor->selectAtCursor(TextEditor::SelectType::WORD);
        return true;
    }

    EditSelection* selection = xournal->getSelection();
    bool hasNoModifiers = !pos.isShiftDown() && !pos.isControlDown();

    if (hasNoModifiers && selection != nullptr) {
        // Find a selected object under the cursor, if possible. The selection doesn't change the
        // element coordinates until it is finalized, so we need to use position relative to the
        // original coordinates of the selection.
        double origx = x - (selection->getXOnView() - selection->getOriginalXOnView());
        double origy = y - (selection->getYOnView() - selection->getOriginalYOnView());
        auto elems = selection->getElementsView();
        auto it = std::find_if(elems.begin(), elems.end(), [&](const Element* elem) {
            return elem->intersectsArea(origx - 5, origy - 5, 5, 5) && elem->distanceTo(x, y) < 5;
        });
        if (it != elems.end()) {
            // Enter editing mode on the selected object
            const Element* object = *it;
            ElementType elemType = object->getType();
            if (elemType == ELEMENT_TEXT) {
                const bool keepSmartSelect = toolType == TOOL_SMART_SELECT;
                if (keepSmartSelect) {
                    // The second press started a Smart Select gesture and may
                    // have put the object selection into move mode.  End that
                    // gesture before entering the text editor, but keep Smart
                    // Select as the active toolbar tool.
                    this->cancelSmartSelect();
                }
                this->xournal->clearSelection();
                if (keepSmartSelect) {
                    this->startText(x, y);
                    // startText constructs an editor for an existing text
                    // object, whose initialization simulates a press.  This
                    // Smart Select double-click is not a text drag, so clear
                    // that synthetic press before hover motion is delivered.
                    if (this->textEditor) {
                        this->textEditor->mouseReleased();
                        this->textEditor->selectAtCursor(TextEditor::SelectType::WORD);
                    }
                } else {
                    toolHandler->selectTool(TOOL_TEXT);
                    toolHandler->fireToolChanged();
                    // Simulate a button press; there's too many things that we
                    // could forget to do if we manually call startText
                    this->onButtonPressEvent(pos);
                    if (this->textEditor) {
                        this->textEditor->selectAtCursor(TextEditor::SelectType::WORD);
                    }
                }
            } else if (elemType == ELEMENT_TEXIMAGE) {
                // Open latex dialog... but only after the buttonReleaseEvent
                this->inLatexDoubleClick = true;
                // Make sure the buttonReleaseEvent corresponding to this device gets processed
                currentSequenceDeviceId = pos.deviceId;
            } else if (elemType == ELEMENT_LINK) {
                this->startEditingOnButtonRelease = true;
            }
        }
    } else if (toolType == TOOL_TEXT) {
        this->startText(x, y);
        this->textEditor->selectAtCursor(TextEditor::SelectType::WORD);
    } else if (toolType == TOOL_SELECT_PDF_TEXT_LINEAR || toolType == TOOL_SELECT_PDF_TEXT_RECT) {
        auto* pdfToolbox = this->xournal->getControl()->getWindow()->getPdfToolbox();
        if (auto* selection = pdfToolbox->getSelection()) {
            pdfToolbox->selectionStyle = XojPdfPageSelectionStyle::Word;
            selection->currentPos(x, y, pdfToolbox->selectionStyle);
        }
    } else if (drawingType == DRAWING_TYPE_SPLINE) {
        if (this->inputHandler) {
            this->inputHandler->onButtonDoublePressEvent(pos, zoom);
            xoj_assert(hasNoViewOf(overlayViews, inputHandler.get()));
            this->inputHandler.reset();
        }
    } else if (toolType == TOOL_LINK) {
        this->startEditingOnButtonRelease = true;
    }

    return true;
}

auto XojPageView::onButtonTriplePressEvent(const PositionInputData& pos) -> bool {
    // This method assumes that it is called after onButtonDoubleEvent but before
    // onButtonReleaseEvent
    double zoom = this->xournal->getZoom();
    double x = pos.x / zoom;
    double y = pos.y / zoom;
    if (x < 0 || y < 0) {
        return false;
    }

    ToolHandler* toolHandler = this->xournal->getControl()->getToolHandler();
    ToolType toolType = toolHandler->getToolType();

    if (toolType == TOOL_TEXT ||
        (toolType == TOOL_SMART_SELECT && this->textEditor && this->textEditor->isEventInEditor(x, y))) {
        this->startText(x, y);
        this->textEditor->selectAtCursor(TextEditor::SelectType::PARAGRAPH);
    } else if (toolType == TOOL_SELECT_PDF_TEXT_LINEAR || toolType == TOOL_SELECT_PDF_TEXT_RECT) {
        auto* pdfToolbox = this->xournal->getControl()->getWindow()->getPdfToolbox();
        if (auto* selection = pdfToolbox->getSelection()) {
            pdfToolbox->selectionStyle = XojPdfPageSelectionStyle::Line;
            selection->currentPos(x, y, pdfToolbox->selectionStyle);
        }
    }
    return true;
}

bool XojPageView::isConnectingTap() const {
    const auto* stroke = dynamic_cast<const StrokeHandler*>(inputHandler.get());
    return stroke && stroke->isConnectingTap();
}

void XojPageView::clearHover(bool releasePdf) {
    this->lastHoverSample.reset();
    if (releasePdf) {
        hitTestPage.reset();
        hitTestPageNumber.reset();
        clearPdfLinkHover();
    }
    if (hoverBounds) {
        auto bounds = *hoverBounds;
        hoverBounds.reset();
        Range dirty(bounds);
        dirty.addPadding(3 / getZoom());
        flagDirtyRegion(dirty);
    }
    hoverPdfText = false;
    xournal->getCursor()->setSmartSelectText(false);
}

void XojPageView::updateHover(const PositionInputData& pos) {
    auto* tools = xournal->getControl()->getToolHandler();
    const double zoom = getZoom();
    const HoverSampleCache sample{pos.x,
                                  pos.y,
                                  zoom,
                                  tools->getToolType(),
                                  tools->getEraserType(),
                                  pos.isControlDown(),
                                  this->textEditor != nullptr,
                                  this->xournal->getSelection() != nullptr,
                                  static_cast<bool>(this->currentSequenceDeviceId),
                                  this->page->getPdfPageNr()};
    if (this->lastHoverSample && this->lastHoverSample->zoom == sample.zoom &&
        this->lastHoverSample->toolType == sample.toolType && this->lastHoverSample->eraserType == sample.eraserType &&
        this->lastHoverSample->controlDown == sample.controlDown &&
        this->lastHoverSample->hasTextEditor == sample.hasTextEditor &&
        this->lastHoverSample->hasSelection == sample.hasSelection &&
        this->lastHoverSample->hasSequence == sample.hasSequence &&
        this->lastHoverSample->pdfPageNr == sample.pdfPageNr) {
        const double dx = sample.x - this->lastHoverSample->x;
        const double dy = sample.y - this->lastHoverSample->y;
        if (dx * dx + dy * dy < 1.0) {
            return;
        }
    }

    updatePdfLinkHover(pos);
    const bool smart = tools->getToolType() == TOOL_SMART_SELECT;
    const bool deleting = tools->getToolType() == TOOL_ERASER && tools->getEraserType() == ERASER_TYPE_DELETE_STROKE;
    if ((!smart && !deleting) || textEditor || currentSequenceDeviceId || xournal->getSelection()) {
        clearHover();
        if (smart && textEditor) {
            xournal->getCursor()->setSmartSelectText(textEditor->isEventInEditor(pos.x / zoom, pos.y / zoom));
        }
        this->lastHoverSample = sample;
        return;
    }
    const double x = pos.x / zoom;
    const double y = pos.y / zoom;
    SelectObject hit(this);
    hit.findAt(x, y, false, false);
    const auto* element = hit.getMatch();
    if (deleting) {
        element = nullptr;
        std::shared_lock lock(*xournal->getControl()->getDocument());
        const auto elements = page->getSelectedLayer()->getElementsView();
        for (auto it = elements.rbegin(); it != elements.rend(); ++it) {
            const auto* stroke = dynamic_cast<const Stroke*>(*it);
            if (stroke && stroke->intersects(x, y, tools->getThickness())) {
                element = stroke;
                break;
            }
        }
    }
    std::optional<xoj::util::Rectangle<double>> next;
    if (element) {
        next = element->getSelectionBounds();
    }
    if (hoverBounds != next) {
        clearHover();
        hoverBounds = next;
        if (hoverBounds) {
            Range dirty(*hoverBounds);
            dirty.addPadding(3 / zoom);
            flagDirtyRegion(dirty);
        }
    }
    hoverPdfText = false;
    if (smart && !element && page->getPdfPageNr() != npos) {
        auto pdf = getHitTestPage();
        hoverPdfText = pdf && pdf->hasTextAt(x, y);
    }
    xournal->getCursor()->setSmartSelectText(hoverPdfText);
    this->lastHoverSample = sample;
}

auto XojPageView::onMotionNotifyEvent(const PositionInputData& pos) -> bool {
    if (currentSequenceDeviceId && currentSequenceDeviceId != pos.deviceId) {
        // This motion event is not from the device which started the sequence: reject it
        return false;
    }

    double zoom = xournal->getZoom();
    double x = pos.x / zoom;
    double y = pos.y / zoom;

    ToolHandler* h = xournal->getControl()->getToolHandler();
    auto* pdfToolbox = this->xournal->getControl()->getWindow()->getPdfToolbox();

    auto* profiler = this->inputHandler ? gtk_xournal_get_profiler(this->xournal->getWidget()) : nullptr;
    const gint64 motionStartUs = profiler ? g_get_monotonic_time() : 0;
    if (this->inputHandler && this->inputHandler->onMotionNotifyEvent(pos, zoom)) {
        if (profiler) {
            profiler->recordMotion(pos.timestamp, motionStartUs, g_get_monotonic_time() - motionStartUs);
        }
    } else if (this->smartSelectActive) {
        if (this->smartSelectState == SmartSelectState::Undecided) {
            const double maxDist =
                    std::max(std::abs(x - this->smartSelectStartX), std::abs(y - this->smartSelectStartY));
            if (maxDist >= 10.0 / zoom) {
                this->startSmartSelectDelegate(x, y);
            }
        } else if (this->smartSelectState == SmartSelectState::Rectangle) {
            if (this->selector) {
                this->selector->currentPos(x, y);
            }
        } else if (this->smartSelectState == SmartSelectState::PdfText) {
            if (auto* selection = pdfToolbox->getSelection(); selection && !selection->isFinalized()) {
                selection->currentPos(x, y, pdfToolbox->selectionStyle);
            }
        } else if (this->smartSelectState == SmartSelectState::ObjectMove) {
            if (auto* selection = this->xournal->getSelection(); selection && selection->isMoving()) {
                selection->mouseMove(pos.x, pos.y, pos.isAltDown(), pos.isShiftDown());
            }
        }
    } else if (this->imageSizeSelection) {
        this->imageSizeSelection->updatePosition(x, y);
    } else if (this->selector) {
        this->selector->currentPos(x, y);
    } else if (auto* selection = pdfToolbox->getSelection(); selection && !selection->isFinalized()) {
        selection->currentPos(x, y, pdfToolbox->selectionStyle);
    } else if (this->verticalSpace) {
        this->verticalSpace->currentPos(x, y);
    } else if (this->textEditor) {
        XournalppCursor* cursor = getXournal()->getCursor();
        cursor->setInvisible(false);

        cursor->setSmartSelectText(static_cast<bool>(currentSequenceDeviceId) || this->textEditor->isEventInEditor(x, y));
        this->textEditor->mouseMoved(x, y);
    } else if (this->laserPointer && this->laserPointer->onMotionNotifyEvent(pos, zoom)) {
        // used this event
    } else if (h->getToolType() == TOOL_ERASER && h->getEraserType() != ERASER_TYPE_WHITEOUT && this->inEraser) {
        this->eraser->erase(x, y);
    } else if (h->getActiveTool()->getToolType() == TOOL_LINK) {
        startLink();
        this->linkHandler->highlight(this->getPage(), round_cast<int>(x), round_cast<int>(y), this);
    }

    return false;
}

void XojPageView::onSequenceCancelEvent(DeviceId deviceId) {
    if (currentSequenceDeviceId != deviceId) {
        // This motion event is not from the device which started the sequence: reject it
        return;
    }
    currentSequenceDeviceId.reset();

    this->cancelSmartSelect();

    if (this->inputHandler) {
        this->inputHandler->onSequenceCancelEvent();

        if (auto* h = dynamic_cast<SplineHandler*>(this->inputHandler.get()); h) {
            // SplineHandler can survive a sequence cancellation
            if (!h->getStroke()) {
                xoj_assert(hasNoViewOf(overlayViews, inputHandler.get()));
                this->inputHandler.reset();
            }
        } else {
            xoj_assert(hasNoViewOf(overlayViews, inputHandler.get()));
            this->inputHandler.reset();
        }
    } else if (this->laserPointer) {
        this->laserPointer->onSequenceCancelEvent();
    }

    finalizeEraser();
    if (this->verticalSpace) {
        auto* control = this->xournal->getControl();
        control->getUndoRedoHandler()->addUndoAction(this->verticalSpace->finalize());
        this->verticalSpace.reset();
    }
    if (this->imageSizeSelection) {
        eraseViewsOf(this->overlayViews, this->imageSizeSelection.get());
        this->imageSizeSelection.reset();
    }
}

void XojPageView::onTapEvent(const PositionInputData& pos) {
    if (this->inputHandler) {
        /*
         * We only want tap events to trigger special actions if no tool is currently under use
         * (e.g. a spline is currently under edition)
         * Feed the event to the InputHandler as a click
         */
        const double zoom = getZoom();
        this->inputHandler->onButtonPressEvent(pos, zoom);
        this->inputHandler->onButtonReleaseEvent(pos, zoom);
        if (!this->inputHandler->getStroke()) {
            // The InputHandler finalized its edition
            xoj_assert(hasNoViewOf(overlayViews, inputHandler.get()));
            this->inputHandler.reset();
        }
        return;
    }

    auto* settings = xournal->getControl()->getSettings();
    if (settings->getTrySelectOnStrokeFiltered()) {
        double zoom = xournal->getZoom();
        SelectObject select(this);
        if (pos.isShiftDown()) {
            select.atAggregate(pos.x / zoom, pos.y / zoom);
        } else {
            select.at(pos.x / zoom, pos.y / zoom);
        }
    }
}

auto XojPageView::showPdfToolbox(const PositionInputData& pos) -> void {
    // Convert to the widget-coordinate system
    auto p = xoj::util::Point{pos.x, pos.y} - this->xournal->getScrollHandling()->getPosition();
    auto q = xoj::util::Point{round_cast<int>(p.x), round_cast<int>(p.y)} + this->getPixelPosition();

    this->getXournal()->getControl()->getWindow()->getPdfToolbox()->show(q.x, q.y);
}

void XojPageView::deleteView(xoj::view::OverlayView* view) {
    auto it = std::find_if(this->overlayViews.begin(), this->overlayViews.end(),
                           [view](const auto& v) { return view == v.get(); });
    if (it != this->overlayViews.end()) {
        this->overlayViews.erase(it);
    }
}

auto XojPageView::onButtonReleaseEvent(const PositionInputData& pos) -> bool {
    double zoom = xournal->getZoom();
    auto x = round_cast<int>(pos.x / zoom);
    auto y = round_cast<int>(pos.y / zoom);

    if (this->startEditingOnButtonRelease) {
        this->startEditingOnButtonRelease = false;
        if (this->xournal->getSelection()) {
            this->xournal->clearSelection();
            ToolHandler* h = this->xournal->getControl()->getToolHandler();
            h->selectTool(TOOL_LINK);
            h->fireToolChanged();
        }
        startLink();
        this->linkHandler->startEditing(this->getPage(), x, y);
    }

    if (currentSequenceDeviceId != pos.deviceId) {
        // This event is not from the device which started the sequence: reject it
        return false;
    }
    currentSequenceDeviceId.reset();

    Control* control = xournal->getControl();

    if (auto press = std::exchange(this->pdfLinkPress, std::nullopt)) {
        ScrollHandling* scroll = xournal->getScrollHandling();
        const bool click = std::hypot(pos.x - press->x, pos.y - press->y) < 5.0 &&
                           std::abs(gtk_adjustment_get_value(scroll->getHorizontal()) - press->scrollX) < 1.0 &&
                           std::abs(gtk_adjustment_get_value(scroll->getVertical()) - press->scrollY) < 1.0;
        if (click) {
            clearPdfLinkHover();  // the view is about to move away from it
        }
        if (press->consumed) {
            if (click) {
                followPdfLink(control, *press->link.dest);
            }
            return true;
        }
        if (click) {
            // Follow once the tool has finished with this release (Smart Select may still select something)
            const bool smart = control->getToolHandler()->getToolType() == TOOL_SMART_SELECT;
            Util::execInUiThread([control, dest = press->link.dest, smart]() {
                if (smart && control->getWindow() && control->getWindow()->getXournal()->getSelection()) {
                    return;
                }
                followPdfLink(control, *dest);
            });
        }
    }

    if (this->inputHandler) {
        double zoom = xournal->getZoom();
        this->inputHandler->onButtonReleaseEvent(pos, zoom);

        ToolHandler* h = control->getToolHandler();
        bool isDrawingTypeSpline = h->getDrawingType() == DRAWING_TYPE_SPLINE;
        if (!isDrawingTypeSpline || !this->inputHandler->getStroke()) {  // The Spline Tool finalizes drawing manually
            xoj_assert(hasNoViewOf(overlayViews, inputHandler.get()));
            this->inputHandler.reset();
        }
    } else if (this->laserPointer) {
        this->laserPointer->onButtonReleaseEvent(pos, xournal->getZoom());
    } else if (control->getToolHandler()->getToolType() == TOOL_LINK) {
        startLink();
        this->linkHandler->select(this->getPage(), x, y, pos.isControlDown(), this);
    }

    finalizeEraser();
    if (this->inLatex) {
        this->inLatex = false;
        const double zoom = xournal->getZoom();
        LatexController::insertLatex(this->page, control, pos.x / zoom, pos.y / zoom);
    }
    if (this->inLatexDoubleClick) {
        this->inLatexDoubleClick = false;
        this->xournal->clearSelection();
        const double zoom = xournal->getZoom();
        ToolHandler* toolHandler = this->xournal->getControl()->getToolHandler();
        toolHandler->selectTool(TOOL_LATEX);
        toolHandler->fireToolChanged();
        LatexController::insertLatex(this->page, this->xournal->getControl(), pos.x / zoom, pos.y / zoom);
    }

    if (this->verticalSpace) {
        control->getUndoRedoHandler()->addUndoAction(this->verticalSpace->finalize());
        this->verticalSpace.reset();
    }

    if (this->smartSelectActive) {
        this->finalizeSmartSelect(pos);
        return false;
    }

    auto* pdfToolbox = control->getWindow()->getPdfToolbox();
    if (auto* selection = pdfToolbox->getSelection()) {
        if (!selection->isFinalized() && selection->finalizeSelectionAndRepaint(pdfToolbox->selectionStyle)) {
            // Selection was created, so reposition the toolbox and display.
            showPdfToolbox(pos);
        }
    }


    if (this->selector) {
        const bool aggregate = pos.isShiftDown() && xournal->getSelection();
        size_t layerOfFinalizedSel = this->selector->finalize(this->page, aggregate, control->getDocument());

        if (layerOfFinalizedSel) {
            xournal->setSelection([&]() {
                if (aggregate) {
                    // Aggregate selection
                    auto sel = selector->releaseElements();
                    return SelectionFactory::addElementsFromActiveLayer(control, xournal->getSelection(), sel);
                } else {
                    // if selection->multiLayer == true, the selected objects might be on another layer
                    xournal->getControl()->getLayerController()->switchToLay(layerOfFinalizedSel);
                    return SelectionFactory::createFromElementsOnActiveLayer(control, page, this,
                                                                             selector->releaseElements());
                }
            }()
                                          .release());
        } else if (const double zoom = xournal->getZoom(); selector->userTapped(zoom)) {
            if (aggregate) {
                SelectObject(this).atAggregate(pos.x / zoom, pos.y / zoom);
            } else {
                SelectObject(this).at(pos.x / zoom, pos.y / zoom, this->selector->isMultiLayerSelection());
            }
        }
        this->selector.reset();
    } else if (this->textEditor) {
        this->textEditor->mouseReleased();
    }

    if (this->imageSizeSelection) {
        // size for image has been selected, now the image can be added
        auto spaceForImage = this->imageSizeSelection->getSelectedSpace();
        ImageHandler imgHandler(control);
        imgHandler.insertImageWithSize(this->page, spaceForImage);

        imageSizeSelection->finalize();
        this->imageSizeSelection.reset();
    }

    return false;
}

auto XojPageView::onKeyPressEvent(const KeyEvent& event) -> bool {
    if (this->textEditor) {
        if (this->textEditor->onKeyPressEvent(event)) {
            return true;
        }
    } else if (this->inputHandler) {
        if (this->inputHandler->onKeyPressEvent(event)) {
            return true;
        }
    } else if (this->verticalSpace) {
        if (this->verticalSpace->onKeyPressEvent(event)) {
            return true;
        }
    }

    if (event.keyval == GDK_KEY_space && this->currentSequenceDeviceId) {
        return true;  // Never change a running ink/eraser gesture into panning.
    }

    // Esc leaves text edition
    if (event.keyval == GDK_KEY_Escape) {
        this->straightLineConstraint->endpoint.reset();
        this->straightLineConstraint->reset();
        if (this->textEditor) {
            endText();
            return true;
        }

        return false;
    }

    return false;
}

auto XojPageView::onKeyReleaseEvent(const KeyEvent& event) -> bool {
    if (event.keyval == GDK_KEY_Shift_L || event.keyval == GDK_KEY_Shift_R) {
        this->straightLineConstraint->reset();
    }

    if (this->textEditor && this->textEditor->onKeyReleaseEvent(event)) {
        return true;
    }

    if (this->inputHandler && this->inputHandler->onKeyReleaseEvent(event)) {
        DrawingType drawingType = this->xournal->getControl()->getToolHandler()->getDrawingType();
        if (drawingType == DRAWING_TYPE_SPLINE) {  // Spline drawing has been finalized
            if (this->inputHandler) {
                xoj_assert(hasNoViewOf(overlayViews, inputHandler.get()));
                this->inputHandler.reset();
            }
        }

        return true;
    }

    if (this->verticalSpace && this->verticalSpace->onKeyReleaseEvent(event)) {
        return true;
    }

    return false;
}

void XojPageView::rerenderPage(bool sizeChanged) {
    // The background (PDF document, PDF page, page type...) may have changed: forget the cached PDF links
    this->pdfLinkCacheValid = false;
    this->lastHoverSample.reset();
    {
        std::lock_guard lock(this->repaintRectMutex);
        this->rerenderComplete = true;
        this->sizeChanged = this->sizeChanged || sizeChanged;
        this->requestedZoom = this->getZoom();
        this->requestedDpiScale = this->getDpiScaleFactor();
        this->rerenderTargetScheduled = true;
        this->pendingPreloadGeneration.reset();
    }
    this->xournal->getControl()->getScheduler()->addRerenderPage(this);
}

void XojPageView::rerenderPageForPreload(std::uint64_t generation) {
    {
        std::lock_guard lock(this->repaintRectMutex);
        this->rerenderComplete = true;
        this->requestedZoom = this->getZoom();
        this->requestedDpiScale = this->getDpiScaleFactor();
        this->rerenderTargetScheduled = true;
        this->pendingPreloadGeneration = generation;
    }
    this->xournal->getControl()->getScheduler()->addPreloadPage(this, generation);
}

void XojPageView::rerenderPageForTarget(double zoom, int dpiScale) {
    {
        std::lock_guard lock(this->repaintRectMutex);
        if (this->rerenderTargetScheduled && this->requestedZoom == zoom && this->requestedDpiScale == dpiScale) {
            return;
        }
        this->rerenderComplete = true;
        this->requestedZoom = zoom;
        this->requestedDpiScale = dpiScale;
        this->rerenderTargetScheduled = true;
        this->pendingPreloadGeneration.reset();
    }
    this->pdfLinkCacheValid = false;
    this->lastHoverSample.reset();
    this->xournal->getControl()->getScheduler()->addRerenderPage(this);
}

void XojPageView::clearCancelledPreload(std::uint64_t expectedGeneration) {
    std::lock_guard lock(this->repaintRectMutex);
    if (this->pendingPreloadGeneration == expectedGeneration) {
        this->rerenderComplete = false;
        this->rerenderTargetScheduled = false;
        this->pendingPreloadGeneration.reset();
    }
}

void XojPageView::clearCancelledRender() {
    std::lock_guard lock(this->repaintRectMutex);
    this->rerenderComplete = false;
    this->rerenderTargetScheduled = false;
    this->pendingPreloadGeneration.reset();
}

void XojPageView::repaintPage() const { xournal->getRepaintHandler()->repaintPage(this); }

void XojPageView::repaintArea(double x1, double y1, double x2, double y2) const {
    double zoom = xournal->getZoom();
    xournal->getRepaintHandler()->repaintPageArea(this, floor_cast<int>(x1 * zoom), floor_cast<int>(y1 * zoom),
                                                  ceil_cast<int>(x2 * zoom), ceil_cast<int>(y2 * zoom));
}

void XojPageView::flagDirtyRegion(const Range& rg) const { repaintArea(rg.minX, rg.minY, rg.maxX, rg.maxY); }

void XojPageView::drawAndDeleteToolView(xoj::view::ToolView* v, const Range& rg) {
    if (v->isViewOf(this->inputHandler.get()) || v->isViewOf(this->verticalSpace.get()) ||
        v->isViewOf(this->textEditor.get())) {
        // Draw the inputHandler's view onto the page buffer only if buffer matches current zoom and HiDPI scale.
        uint64_t updatedBufferGen = 0;
        bool drewOnBuffer = false;
        {
            std::lock_guard lock(this->drawingMutex);
            if (auto cr = buffer.get(); cr && this->buffer.getZoom() == xournal->getZoom() &&
                                        this->buffer.getDpiScale() == static_cast<double>(this->getDpiScaleFactor())) {
                v->drawWithoutDrawingAids(cr);
                this->markBufferFullDirtyLocked();
                updatedBufferGen = this->bufferGeneration;
                drewOnBuffer = true;
            } else {
                rerenderPage();
            }
        }
        if (drewOnBuffer && this->xournal) {
            if (auto* mc = this->xournal->getMediaAnimationController()) {
                mc->recordToolDrawOnBuffer(this, updatedBufferGen);
            }
        }
    }
    this->deleteOverlayView(v, rg);
}

void XojPageView::deleteOverlayView(xoj::view::OverlayView* v, const Range& rg) {
    this->deleteView(v);
    if (!rg.empty()) {
        xoj_assert(rg.isValid());
        this->flagDirtyRegion(rg);
    } else if (this->xournal && this->xournal->getWidget()) {
        gtk_widget_queue_draw(this->xournal->getWidget());
    }
}

double XojPageView::getZoom() const { return xournal->getZoom(); }

int XojPageView::getDpiScaleFactor() const { return std::max(1, xournal->getDpiScaleFactor()); }

ZoomControl* XojPageView::getZoomControl() const { return this->getXournal()->getControl()->getZoomControl(); }

Range XojPageView::getVisiblePart() const {
    if (auto rect = xournal->getVisibleRect(this)) {
        return Range(*rect);
    }
    return Range();  // empty range
}

double XojPageView::getWidth() const { return page->getWidth(); }

double XojPageView::getHeight() const { return page->getHeight(); }

cairo_operator_t XojPageView::getHighlighterOperator() const { return page->getHighlighterOperator(); }

auto XojPageView::toWidgetCoordinates(const xoj::util::Point<double>& q) const -> xoj::util::Point<double> {
    double zoom = this->getZoom();
    auto p = this->getPixelPosition();
    auto scrollDelta = this->getXournal()->getScrollHandling()->getPosition();
    return {q.x * zoom + p.x - scrollDelta.x, q.y * zoom + p.y - scrollDelta.y};
}
auto XojPageView::toWidgetCoordinates(const xoj::util::Rectangle<double>& r) const -> xoj::util::Rectangle<double> {
    double zoom = this->getZoom();
    auto p = this->getPixelPosition();
    auto scrollDelta = this->getXournal()->getScrollHandling()->getPosition();
    return {r.x * zoom + p.x - scrollDelta.x, r.y * zoom + p.y - scrollDelta.y, r.width * zoom, r.height * zoom};
}

void XojPageView::rerenderRect(double x, double y, double width, double height) {
    this->lastHoverSample.reset();
    auto rect = Rectangle<double>{x, y, width, height};

    bool promotePreload = false;
    {
        std::lock_guard lock(this->repaintRectMutex);
        this->requestedZoom = this->getZoom();
        this->requestedDpiScale = this->getDpiScaleFactor();
        if (this->rerenderComplete) {
            if (this->pendingPreloadGeneration.has_value()) {
                this->pendingPreloadGeneration.reset();
                promotePreload = true;
            } else {
                return;
            }
        }
        if (!promotePreload) {
            this->pendingPreloadGeneration.reset();
            for (auto&& r: this->rerenderRects) {
                // its faster to redraw only one rect than repaint twice the same area
                // so loop through the rectangles to be redrawn, if new rectangle
                // intersects any of them, replace it by the union with the new one
                if (r.intersects(rect)) {
                    r.unite(rect);
                    return;
                }
            }

            this->rerenderRects.push_back(rect);
        }
    }

    this->xournal->getControl()->getScheduler()->addRerenderPage(this);
}

void XojPageView::setSelected(bool selected) {
    const bool changed = this->selected != selected;
    this->selected = selected;

    if (selected) {
        this->xournal->requestFocus();
    } else {
        this->endSpline();
    }

    if (changed) {
        this->xournal->getRepaintHandler()->repaintPageBorder(this);
    }
}

auto XojPageView::cut() -> bool {
    if (this->textEditor) {
        this->textEditor->cutToClipboard();
        return true;
    }
    return false;
}

auto XojPageView::copy() -> bool {
    if (this->textEditor) {
        this->textEditor->copyToClipboard();
        return true;
    }
    return false;
}

auto XojPageView::paste() -> bool {
    if (this->textEditor) {
        this->textEditor->pasteFromClipboard();
        return true;
    }
    return false;
}

auto XojPageView::actionDelete() -> bool {
    if (this->textEditor) {
        this->textEditor->deleteFromCursor(GTK_DELETE_CHARS, 1);
        return true;
    }
    return false;
}

void XojPageView::drawLoadingPage(cairo_t* cr) {
    /*
     * Placeholder painted until the first render job delivers the page buffer. It must already look like the page
     * will: a white placeholder before a (e.g. dark) coloured page flashes white on load, on far scrolls and on zoom.
     *
     * Ruled/lined/graph/... pages get their real background (colour + pattern) painted synchronously: it is only a
     * handful of cairo lines/dots and no PDF/image decoding is involved. PDF and image backgrounds depend on content
     * that is not available yet; a PDF page is nearly always light, so it keeps a neutral white placeholder (a flat
     * page colour would be wrong for it: the page colour of a PDF page is not what is shown).
     */
    // Background views fill their whole clip (cairo_paint), so keep them to the page or they flood the canvas.
    xoj::util::CairoSaveGuard saveGuard(cr);
    cairo_rectangle(cr, 0, 0, page->getWidth(), page->getHeight());
    cairo_clip(cr);

    const PageType pt = page->getBackgroundType();
    if (pt.isSpecial()) {
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_rectangle(cr, 0, 0, page->getWidth(), page->getHeight());
        cairo_fill(cr);
    } else {
        if (!xoj::view::BackgroundView::drawRuled(cr, page->getWidth(), page->getHeight(), page->getBackgroundColor(),
                                                  pt)) {
            Util::cairo_set_source_rgbi(cr, page->getBackgroundColor());
            cairo_rectangle(cr, 0, 0, page->getWidth(), page->getHeight());
            cairo_fill(cr);
        }
    }

    rerenderPageForTarget(getZoom(), getDpiScaleFactor());
}

namespace {
/// Tools with which a plain click on a PDF link follows it (they do not draw). Other tools need Ctrl+click.
bool followsPdfLinksOnClick(ToolType t) {
    return t == TOOL_HAND || t == TOOL_SMART_SELECT || xoj::tool::isPdfSelectionTool(t);
}

void followPdfLink(Control* control, const LinkDestination& dest) {
    MainWindow* win = control->getWindow();
    if (auto uri = dest.getURI()) {
        XojMsgBox::openURL(win ? GTK_WINDOW(win->getWindow()) : nullptr, uri->c_str());
        return;
    }
    const size_t pdfPage = dest.getPdfPage();
    if (pdfPage == npos) {
        return;
    }
    const size_t before = control->getCurrentPageNo();
    control->getScrollHandler()->scrollToLinkDest(dest);  // records a history point: Alt+Left comes back
    Document* doc = control->getDocument();
    doc->lock_shared();
    const size_t target = doc->findPdfPage(pdfPage);
    doc->unlock_shared();
    if (win && win->getToastOverlay() && target != npos && target != before) {
        const std::string toastTitle = FS(_F("Page {1}") % static_cast<int64_t>(target + 1));
        AdwToast* toast = adw_toast_new(toastTitle.c_str());
        adw_toast_set_button_label(toast, _("Back"));
        adw_toast_set_action_name(toast, (std::string("win.") + Action_toString(Action::NAVIGATE_BACK)).c_str());
        adw_toast_set_timeout(toast, 4);
        adw_toast_overlay_add_toast(win->getToastOverlay(), toast);
    }
}

std::string pdfLinkTooltip(const LinkDestination& dest, Document* doc) {
    if (auto uri = dest.getURI()) {
        return *uri;
    }
    const size_t pdfPage = dest.getPdfPage();
    if (pdfPage == npos) {
        return {};
    }
    doc->lock_shared();
    const size_t page = doc->findPdfPage(pdfPage);
    doc->unlock_shared();
    if (page == npos) {
        return FS(_F("PDF page {1} (not in this document)") % static_cast<int64_t>(pdfPage + 1));
    }
    return FS(_F("Go to page {1}") % static_cast<int64_t>(page + 1));
}
}  // namespace

auto XojPageView::pdfLinkAt(double x, double y) -> std::optional<PdfLinkHit> {
    const size_t pdfPageNr = this->page->getPdfPageNr();
    if (pdfPageNr == npos) {
        return std::nullopt;
    }
    if (!this->pdfLinkCacheValid || this->pdfLinkCachePage != pdfPageNr) {
        this->pdfLinkCache.clear();
        XojPdfPageSPtr pdfPage;
        {
            Document* doc = this->xournal->getDocument();
            std::shared_lock<Document> lock(*doc);
            pdfPage = doc->getPdfDocument().getPage(pdfPageNr);
        }
        if (pdfPage) {
            for (auto&& [rect, action]: pdfPage->getLinks()) {
                if (auto dest = action->getDestination()) {
                    this->pdfLinkCache.push_back({rect.x1, rect.y1, rect.x2, rect.y2, std::move(dest)});
                }
            }
        }
        this->pdfLinkCachePage = pdfPageNr;
        this->pdfLinkCacheValid = true;
    }
    for (const auto& l: this->pdfLinkCache) {
        if (l.x1 <= x && x <= l.x2 && l.y1 <= y && y <= l.y2) {
            return l;
        }
    }
    return std::nullopt;
}

void XojPageView::setPdfLinkHoverRect(std::optional<xoj::util::Rectangle<double>> rect) {
    if (rect == this->pdfLinkHoverRect) {
        return;
    }
    auto flag = [this](const xoj::util::Rectangle<double>& r) {
        Range dirty(r);
        dirty.addPadding(4 / getZoom());
        flagDirtyRegion(dirty);
    };
    if (this->pdfLinkHoverRect) {
        flag(*this->pdfLinkHoverRect);
    }
    this->pdfLinkHoverRect = rect;
    if (rect) {
        flag(*rect);
    }
}

void XojPageView::clearPdfLinkHover() {
    setPdfLinkHoverRect(std::nullopt);
    if (!this->pdfLinkHovered) {
        return;
    }
    this->pdfLinkHovered = false;
    this->xournal->getCursor()->setIsLinkHighlighted(false);
    gtk_widget_set_tooltip_text(this->xournal->getWidget(), nullptr);
}

void XojPageView::updatePdfLinkHover(const PositionInputData& pos) {
    const ToolType tt = this->xournal->getControl()->getToolHandler()->getToolType();
    std::optional<PdfLinkHit> hit;
    if (tt != TOOL_LINK && !this->textEditor && (followsPdfLinksOnClick(tt) || pos.isControlDown())) {
        const double zoom = this->xournal->getZoom();
        hit = pdfLinkAt(pos.x / zoom, pos.y / zoom);
    }
    if (!hit) {
        clearPdfLinkHover();
        return;
    }
    this->pdfLinkHovered = true;
    this->xournal->getCursor()->setIsLinkHighlighted(true);
    setPdfLinkHoverRect(xoj::util::Rectangle<double>(hit->x1, hit->y1, hit->x2 - hit->x1, hit->y2 - hit->y1));
    std::string tip = pdfLinkTooltip(*hit->dest, this->xournal->getControl()->getDocument());
    if (!followsPdfLinksOnClick(tt)) {
        // Only Ctrl is down here: a plain click draws, so say how to follow the link
        tip += "\n";
        tip += _("Ctrl+click to follow");
    }
    const char* current = gtk_widget_get_tooltip_text(this->xournal->getWidget());
    if (!current || tip != current) {
        gtk_widget_set_tooltip_text(this->xournal->getWidget(), tip.c_str());
    }
}

auto XojPageView::paintPage(cairo_t* cr, GdkRectangle* rect) -> bool {

    double zoom = xournal->getZoom();
    xoj::util::CairoSaveGuard saveGuard(cr);
    cairo_scale(cr, zoom, zoom);

    {
        std::lock_guard lock(this->drawingMutex);  // Lock the mutex first
        xoj::util::CairoSaveGuard saveGuard(cr);   // see comment at the end of the scope
        if (!this->buffer.isInitialized()) {
            drawLoadingPage(cr);
            return true;
        }

        const int dpiScale = this->getDpiScaleFactor();
        const bool scaledPreview =
                this->buffer.getZoom() != zoom || this->buffer.getDpiScale() != static_cast<double>(dpiScale);
        if (scaledPreview) {
            rerenderPageForTarget(zoom, dpiScale);
        }
        this->buffer.paintTo(cr, scaledPreview ? CAIRO_FILTER_FAST : CAIRO_FILTER_GOOD);
    }  // Restore the state of cr and then release the mutex
       // restoring the state of cr ensures this->buffer.surface is not longer referenced as the source in cr.

    /**
     * All the overlay painters below follow the assumption:
     *  * The given cairo context is in page coordinates: no further scaling/offset is ever required.
     *
     * To anyone adding another painter here: please keep this assumption true
     */
    if (auto* mc = this->xournal->getMediaAnimationController()) {
        const bool fadeOut = this->xournal->getControl()->getToolHandler()->getToolType() == TOOL_PLAY_OBJECT;
        mc->paintPageOverlays(this, cr, fadeOut);
    }
    for (const auto& v: this->overlayViews) {
        v->draw(cr);
    }
    const auto* tools = xournal->getControl()->getToolHandler();
    if (hoverBounds && !currentSequenceDeviceId && !xournal->getSelection() &&
        (tools->getToolType() == TOOL_SMART_SELECT ||
         (tools->getToolType() == TOOL_ERASER && tools->getEraserType() == ERASER_TYPE_DELETE_STROKE))) {
        paintHoverBounds(cr, zoom);
    }

    if (pdfLinkHoverRect && !currentSequenceDeviceId) {
        paintPdfLinkHover(cr, zoom);
    }

    return true;
}

void XojPageView::paintHoverBounds(cairo_t* cr, double zoom) const {
    const auto& bounds = *hoverBounds;
    const auto color = Util::rgb_to_GdkRGBA(settings->getSelectionColor());
    gdk_cairo_set_source_rgba(cr, &color);
    cairo_set_line_width(cr, 1.0 / zoom);
    const double dash[] = {3.0 / zoom, 3.0 / zoom};
    cairo_set_dash(cr, dash, 2, 0);
    cairo_rectangle(cr, bounds.x - 1.0 / zoom, bounds.y - 1.0 / zoom, bounds.width + 2.0 / zoom,
                    bounds.height + 2.0 / zoom);
    cairo_stroke(cr);
}

void XojPageView::paintPdfLinkHover(cairo_t* cr, double zoom) const {
    // Hovered PDF link: a light tint of the selection colour with an underline, like a link on a web page
    const auto& r = *pdfLinkHoverRect;
    auto color = Util::rgb_to_GdkRGBA(settings->getSelectionColor());
    const double pad = 2.0 / zoom;
    const double x = r.x - pad, y = r.y - pad, w = r.width + 2 * pad, h = r.height + 2 * pad;
    const double rad = std::min({3.0 / zoom, w / 2, h / 2});
    cairo_save(cr);
    cairo_set_dash(cr, nullptr, 0, 0);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - rad, y + rad, rad, -M_PI / 2, 0);
    cairo_arc(cr, x + w - rad, y + h - rad, rad, 0, M_PI / 2);
    cairo_arc(cr, x + rad, y + h - rad, rad, M_PI / 2, M_PI);
    cairo_arc(cr, x + rad, y + rad, rad, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
    color.alpha = 0.14f;
    gdk_cairo_set_source_rgba(cr, &color);
    cairo_fill(cr);
    color.alpha = 0.85f;
    gdk_cairo_set_source_rgba(cr, &color);
    cairo_set_line_width(cr, 1.5 / zoom);
    cairo_move_to(cr, x + rad, y + h - 0.75 / zoom);
    cairo_line_to(cr, x + w - rad, y + h - 0.75 / zoom);
    cairo_stroke(cr);
    cairo_restore(cr);
}

bool XojPageView::syncAndCollectTextureTiles(double zoom, int dpiScale, std::vector<PageTextureTile>& outTiles,
                                             TextureSyncInfo& info) {
    outTiles.clear();
    info = {};

    std::lock_guard lock(this->drawingMutex);
    if (!this->buffer.isInitialized()) {
        return false;
    }

    cairo_surface_t* surf = cairo_get_target(this->buffer.get());
    if (!surf || cairo_surface_get_type(surf) != CAIRO_SURFACE_TYPE_IMAGE ||
        cairo_image_surface_get_format(surf) != CAIRO_FORMAT_ARGB32) {
        return false;
    }

    cairo_surface_flush(surf);
    const int imgW = cairo_image_surface_get_width(surf);
    const int imgH = cairo_image_surface_get_height(surf);
    const int srcStride = cairo_image_surface_get_stride(surf);
    const uint8_t* srcData = cairo_image_surface_get_data(surf);
    if (imgW <= 0 || imgH <= 0 || !srcData) {
        return false;
    }

    const double bufZoom = this->buffer.getZoom();
    const int bufDpiScale = std::max(1, static_cast<int>(std::lround(this->buffer.getDpiScale())));
    info.hasBuffer = true;
    info.bufferDpiScale = bufDpiScale;
    info.scaledPreview = (bufZoom != zoom || this->buffer.getDpiScale() != static_cast<double>(dpiScale));

    const int tileDevSize = std::max(bufDpiScale, (512 / bufDpiScale) * bufDpiScale);
    const int cols = (imgW + tileDevSize - 1) / tileDevSize;
    const int rows = (imgH + tileDevSize - 1) / tileDevSize;

    bool fullSync = this->bufferFullDirty || textureCache.tiles.empty() || textureCache.imgW != imgW ||
                    textureCache.imgH != imgH || textureCache.zoom != bufZoom || textureCache.dpiScale != bufDpiScale ||
                    textureCache.tileDevSize != tileDevSize;
    const bool generationChanged = (textureCache.syncedGeneration != this->bufferGeneration);

    int devMinX = 0;
    int devMinY = 0;
    int devMaxX = 0;
    int devMaxY = 0;
    if (!fullSync && generationChanged) {
        if (this->bufferDirtyRange.isValid() && !this->bufferDirtyRange.empty()) {
            devMinX = std::max(0, floor_cast<int>(this->bufferDirtyRange.minX * bufZoom) * bufDpiScale - 2);
            devMinY = std::max(0, floor_cast<int>(this->bufferDirtyRange.minY * bufZoom) * bufDpiScale - 2);
            devMaxX = std::min(imgW, ceil_cast<int>(this->bufferDirtyRange.maxX * bufZoom) * bufDpiScale + 2);
            devMaxY = std::min(imgH, ceil_cast<int>(this->bufferDirtyRange.maxY * bufZoom) * bufDpiScale + 2);
        } else {
            fullSync = true;
        }
    }

    if (fullSync) {
        textureCache.tiles.assign(static_cast<size_t>(cols) * rows, {});
    }

    const double devToLogical = zoom / (bufZoom * static_cast<double>(bufDpiScale));
    outTiles.reserve(textureCache.tiles.size());

    for (int row = 0; row < rows; ++row) {
        const int py = row * tileDevSize;
        const int ph = std::min(tileDevSize, imgH - py);
        for (int col = 0; col < cols; ++col) {
            const int px = col * tileDevSize;
            const int pw = std::min(tileDevSize, imgW - px);
            auto& tile = textureCache.tiles[static_cast<size_t>(row) * cols + col];
            const bool dirty =
                    !tile || fullSync ||
                    (generationChanged && px < devMaxX && px + pw > devMinX && py < devMaxY && py + ph > devMinY);
            if (dirty) {
                const size_t dstStride = static_cast<size_t>(pw) * 4U;
                const size_t totalBytes = dstStride * static_cast<size_t>(ph);
                auto* copy = static_cast<uint8_t*>(g_malloc(totalBytes));
                for (int y = 0; y < ph; ++y) {
                    std::memcpy(copy + static_cast<size_t>(y) * dstStride,
                                srcData + static_cast<size_t>(py + y) * srcStride + static_cast<size_t>(px) * 4U,
                                dstStride);
                }
                auto* bytes = g_bytes_new_take(copy, totalBytes);
                tile.reset(gdk_memory_texture_new(pw, ph, GDK_MEMORY_DEFAULT, bytes, dstStride), xoj::util::adopt);
                g_bytes_unref(bytes);
                ++info.tilesUpdated;
                info.pixelsCopied += static_cast<gint64>(pw) * ph;
            }
            outTiles.push_back(
                    {px * devToLogical, py * devToLogical, pw * devToLogical, ph * devToLogical, tile.get()});
        }
    }

    textureCache.syncedGeneration = this->bufferGeneration;
    textureCache.zoom = bufZoom;
    textureCache.dpiScale = bufDpiScale;
    textureCache.imgW = imgW;
    textureCache.imgH = imgH;
    textureCache.tileDevSize = tileDevSize;
    this->bufferFullDirty = false;
    this->bufferDirtyRange = Range();
    return true;
}

void XojPageView::emitLoadingPlaceholderNodes(GtkSnapshot* snapshot, double posX, double posY, int displayWidth,
                                              int displayHeight, double zoom, int scale, double viewportW,
                                              double viewportH, gint64& outRasterPixels) {
    const auto pageRect = GRAPHENE_RECT_INIT(static_cast<float>(posX), static_cast<float>(posY),
                                             static_cast<float>(displayWidth), static_cast<float>(displayHeight));
    const PageType pt = page->getBackgroundType();
    if (pt.isSpecial()) {
        constexpr GdkRGBA white{1.f, 1.f, 1.f, 1.f};
        gtk_snapshot_append_color(snapshot, &white, &pageRect);
    } else if (pt.format == PageTypeFormat::Plain) {
        const GdkRGBA bg = Util::rgb_to_GdkRGBA(page->getBackgroundColor());
        gtk_snapshot_append_color(snapshot, &bg, &pageRect);
    } else if (!xoj::view::BackgroundView::isSupportedRuledFormat(pt)) {
        const GdkRGBA bgCol = Util::rgb_to_GdkRGBA(page->getBackgroundColor());
        gtk_snapshot_append_color(snapshot, &bgCol, &pageRect);
    } else {
        const double vx0 = std::max(0.0, posX);
        const double vy0 = std::max(0.0, posY);
        const double vx1 = std::min(viewportW, posX + displayWidth);
        const double vy1 = std::min(viewportH, posY + displayHeight);
        if (vx1 > vx0 && vy1 > vy0) {
            const auto visBounds = GRAPHENE_RECT_INIT(static_cast<float>(vx0), static_cast<float>(vy0),
                                                      static_cast<float>(vx1 - vx0), static_cast<float>(vy1 - vy0));
            auto* cr = gtk_snapshot_append_cairo(snapshot, &visBounds);
            cairo_rectangle(cr, posX, posY, displayWidth, displayHeight);
            cairo_clip(cr);
            cairo_translate(cr, posX, posY);
            cairo_scale(cr, zoom, zoom);
            xoj::view::BackgroundView::drawRuled(cr, page->getWidth(), page->getHeight(), page->getBackgroundColor(),
                                                 pt);
            cairo_destroy(cr);
            outRasterPixels +=
                    static_cast<gint64>(std::llround((vx1 - vx0) * scale)) * std::llround((vy1 - vy0) * scale);
        }
    }

    rerenderPageForTarget(zoom, scale);
}

void XojPageView::emitHoverNodes(GtkSnapshot* snapshot, double posX, double posY, double zoom, double surfaceScale,
                                 gint64& outRasterPixels) const {
    const auto* tools = xournal->getControl()->getToolHandler();
    if (hoverBounds && !currentSequenceDeviceId && !xournal->getSelection() &&
        (tools->getToolType() == TOOL_SMART_SELECT ||
         (tools->getToolType() == TOOL_ERASER && tools->getEraserType() == ERASER_TYPE_DELETE_STROKE))) {
        const auto& b = *hoverBounds;
        const double rx = posX + std::floor(b.x * zoom) - 3.0;
        const double ry = posY + std::floor(b.y * zoom) - 3.0;
        const double rw = std::ceil((b.x + b.width) * zoom) - std::floor(b.x * zoom) + 6.0;
        const double rh = std::ceil((b.y + b.height) * zoom) - std::floor(b.y * zoom) + 6.0;
        const auto bounds = GRAPHENE_RECT_INIT(static_cast<float>(rx), static_cast<float>(ry), static_cast<float>(rw),
                                               static_cast<float>(rh));
        auto* cr = gtk_snapshot_append_cairo(snapshot, &bounds);
        cairo_translate(cr, posX, posY);
        cairo_scale(cr, zoom, zoom);
        paintHoverBounds(cr, zoom);
        cairo_destroy(cr);
        outRasterPixels += static_cast<gint64>(std::llround(rw * surfaceScale)) * std::llround(rh * surfaceScale);
    }

    if (pdfLinkHoverRect && !currentSequenceDeviceId) {
        const auto& r = *pdfLinkHoverRect;
        const double rx = posX + std::floor(r.x * zoom) - 4.0;
        const double ry = posY + std::floor(r.y * zoom) - 4.0;
        const double rw = std::ceil((r.x + r.width) * zoom) - std::floor(r.x * zoom) + 8.0;
        const double rh = std::ceil((r.y + r.height) * zoom) - std::floor(r.y * zoom) + 8.0;
        const auto bounds = GRAPHENE_RECT_INIT(static_cast<float>(rx), static_cast<float>(ry), static_cast<float>(rw),
                                               static_cast<float>(rh));
        auto* cr = gtk_snapshot_append_cairo(snapshot, &bounds);
        cairo_translate(cr, posX, posY);
        cairo_scale(cr, zoom, zoom);
        paintPdfLinkHover(cr, zoom);
        cairo_destroy(cr);
        outRasterPixels += static_cast<gint64>(std::llround(rw * surfaceScale)) * std::llround(rh * surfaceScale);
    }
}

Range XojPageView::getOverlayBoundsInLayout(xoj::util::Point<int> pos, double zoom) const {
    Range rg(pos.x - 16, pos.y - 16, pos.x + getDisplayWidth() + 16, pos.y + getDisplayHeight() + 16);
    for (const auto& v: this->overlayViews) {
        const Range ob = v->getOverlayBounds();
        if (ob.isValid() && !ob.empty()) {
            rg = rg.unite(Range(pos.x + ob.minX * zoom - 4, pos.y + ob.minY * zoom - 4, pos.x + ob.maxX * zoom + 4,
                                pos.y + ob.maxY * zoom + 4));
        }
    }
    return rg;
}

/**
 * GETTER / SETTER
 */

auto XojPageView::isSelected() const -> bool { return selected; }

auto XojPageView::hasBuffer() const -> bool {
    std::lock_guard lock(this->drawingMutex);
    return this->buffer.isInitialized();
}

bool XojPageView::sampleBufferPixels(cairo_t* cr, double layoutRelX, double layoutRelY, double viewZoom) const {
    std::lock_guard lock(this->drawingMutex);
    if (!this->buffer.isInitialized()) {
        return false;
    }
    xoj::util::CairoSaveGuard guard(cr);
    cairo_translate(cr, -layoutRelX, -layoutRelY);
    cairo_scale(cr, viewZoom, viewZoom);
    this->buffer.paintTo(cr, CAIRO_FILTER_GOOD);
    return true;
}

auto XojPageView::getSelectionColor() -> GdkRGBA { return Util::rgb_to_GdkRGBA(settings->getSelectionColor()); }

auto XojPageView::getTextEditor() -> TextEditor* { return textEditor.get(); }

auto XojPageView::getPixelPosition() const -> xoj::util::Point<int> {
    return this->xournal->getLayout()->getPixelCoordinatesOfEntry(this->gridCoordinates);
}

auto XojPageView::getPage() const -> const PageRef { return page; }

auto XojPageView::getXournal() const -> XournalView* { return this->xournal; }

auto XojPageView::getDisplayWidth() const -> int {
    return round_cast<int>(this->page->getWidth() * this->xournal->getZoom());
}

auto XojPageView::getDisplayHeight() const -> int {
    return round_cast<int>(this->page->getHeight() * this->xournal->getZoom());
}

auto XojPageView::getDisplayWidthDouble() const -> double { return this->page->getWidth() * this->xournal->getZoom(); }

auto XojPageView::getDisplayHeightDouble() const -> double {
    return this->page->getHeight() * this->xournal->getZoom();
}

void XojPageView::rectChanged(Rectangle<double>& rect) { rerenderRect(rect.x, rect.y, rect.width, rect.height); }

void XojPageView::rangeChanged(Range& range) { rerenderRange(range); }

void XojPageView::pageChanged() {
    clearHover(true);
    if (this->xournal) {
        this->xournal->syncMediaAnimations();
    }
    rerenderPage();
}

void XojPageView::elementChanged(const Element* elem) {
    if (this->xournal) {
        this->xournal->syncMediaAnimations();
    }
    /*
     * The input handlers issue an elementChanged event when creating an element.
     * There is however no need to redraw the element in this case: the element was already painted to the buffer via a
     * call to drawAndDeleteToolView
     * There are a couple of exceptions:
     *  * if the added element is not on the top-most layer, a rerendering is required to draw it under the upper layers
     *  * if the added element overflows out of the visible part of the page, the ToolView may not have drawn to the
     *    page buffer the part outside the visible area. Rerendering as well
     */
    const bool noRerender = inputHandler && elem == inputHandler->getStroke() &&
                            page->getSelectedLayerId() == page->getLayerCount() &&
                            getVisiblePart().contains(elem->getBoundingBox());
    if (!noRerender) {
        rerenderElement(elem);
    }
}

void XojPageView::elementsChanged(const std::vector<const Element*>& elements, const Range& range) {
    if (this->xournal) {
        this->xournal->syncMediaAnimations();
    }
    if (!range.empty()) {
        rerenderRange(range);
    }
}

void XojPageView::setGridCoordinates(xoj::util::Point<int> coords) { this->gridCoordinates = coords; }
auto XojPageView::getGridCoordinates() const -> xoj::util::Point<int> { return this->gridCoordinates; }
