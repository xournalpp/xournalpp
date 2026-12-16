#include "XournalView.h"

#include <algorithm>  // for max, min
#include <iterator>   // for begin
#include <memory>     // for unique_ptr, make_unique
#include <optional>   // for optional
#include <shared_mutex>
#include <unordered_set>

#include <gdk/gdk.h>         // for GdkEventKey, GDK_SHIF...
#include <gdk/gdkkeysyms.h>  // for GDK_KEY_Page_Down
#include <glib-object.h>     // for g_object_ref_sink

#include "control/Control.h"                            // for Control
#include "control/PdfCache.h"                           // for PdfCache
#include "control/ScrollHandler.h"
#include "control/actions/ActionDatabase.h"                      // for ScrollHandler
#include "control/ToolHandler.h"                        // for ToolHandler
#include "control/jobs/XournalScheduler.h"              // for XournalScheduler
#include "control/settings/MetadataManager.h"           // for MetadataManager
#include "control/settings/Settings.h"                  // for Settings
#include "control/tools/CursorSelectionType.h"          // for CURSOR_SELECTION_NONE
#include "control/tools/EditSelection.h"                // for EditSelection
#include "control/zoom/ZoomControl.h"                   // for ZoomControl
#include "gui/MainWindow.h"                             // for MainWindow
#include "gui/MediaAnimationController.h"               // for MediaAnimationController
#include "gui/PdfFloatingToolbox.h"                     // for PdfFloatingToolbox
#include "gui/inputdevices/BareKeyShortcuts.h"                   // for handleBareKey
#include "gui/inputdevices/GeometryToolInputHandler.h"  // for GeometryToolInputHandler
#include "gui/inputdevices/HandRecognition.h"           // for HandRecognition
#include "gui/inputdevices/InputContext.h"              // for InputContext
#include "gui/scroll/ScrollHandling.h"                  // for ScrollHandling
#include "gui/widgets/XournalWidget.h"                  // for gtk_xournal_get_layout
#include "model/Document.h"                             // for Document
#include "model/Element.h"                              // for Element, ELEMENT_STROKE
#include "model/Image.h"                                // for Image
#include "model/Layer.h"                                // for Layer
#include "model/PageRef.h"                              // for PageRef
#include "model/Stroke.h"                               // for Stroke, StrokeTool::E...
#include "model/XojPage.h"                              // for XojPage
#include "plugin/PluginController.h"                    // for PluginController
#include "undo/DeleteUndoAction.h"                      // for DeleteUndoAction
#include "undo/UndoRedoHandler.h"                       // for UndoRedoHandler
#include "util/Assert.h"                                // for xoj_assert
#include "util/Point.h"                                 // for Point
#include "util/Rectangle.h"                             // for Rectangle
#include "util/Util.h"                                  // for npos
#include "util/raii/CairoWrappers.h"                     // for CairoSurfaceSPtr, CairoSPtr
#include "view/DocumentView.h"                         // for DocumentView
#include "util/glib_casts.h"                            // for wrap_v
#include <gtk/gtk.h>
#include "util/i18n.h"
#include "util/safe_casts.h"  // for round_cast

#include "Layout.h"           // for Layout
#include "PageView.h"         // for XojPageView
#include "RepaintHandler.h"   // for RepaintHandler
#include "XournalppCursor.h"  // for XournalppCursor

using xoj::util::Rectangle;

constexpr int REGULAR_MOVE_AMOUNT = 3;
constexpr int SMALL_MOVE_AMOUNT = 1;
constexpr int LARGE_MOVE_AMOUNT = 10;
constexpr double KEYBOARD_SCALE_STEP = 1.1;
constexpr guint PRELOAD_DEBOUNCE_MILLISECONDS = 150;

std::pair<size_t, size_t> XournalView::preloadPageBounds(size_t page, size_t maxPage) {
    const size_t preloadBefore = this->control->getSettings()->getPreloadPagesBefore();
    const size_t preloadAfter = this->control->getSettings()->getPreloadPagesAfter();
    const size_t lower = page > preloadBefore ? page - preloadBefore : 0;
    const size_t upper = std::min(maxPage, page + preloadAfter + 1);
    return {lower, upper};
}

XournalView::XournalView(GtkScrolledWindow* parent, Control* control, ScrollHandling* scrollHandling):
        scrollHandling(scrollHandling), control(control) {
    Document* doc = control->getDocument();
    doc->lock_shared();
    if (doc->getPdfPageCount() != 0) {
        this->cache = std::make_unique<PdfCache>(doc->getPdfDocument(), control->getSettings());
    }
    doc->unlock_shared();

    registerListener(control);

    InputContext* inputContext = new InputContext(this, scrollHandling);
    this->widget.reset(
            gtk_xournal_new(this, inputContext, scrollHandling->getVertical(), scrollHandling->getHorizontal()),
            xoj::util::adopt);

    this->mediaAnimationController = std::make_unique<xoj::gui::MediaAnimationController>(this);
    this->mediaAnimationController->attachWidget(this->widget.get());

    gtk_scrolled_window_set_child(parent, this->widget.get());
    inputContext->connect(this->widget.get());

    this->repaintHandler = std::make_unique<RepaintHandler>(this);

    control->getZoomControl()->addZoomListener(this);

    gtk_widget_grab_focus(this->widget.get());

    this->cleanupTimeout = g_timeout_add_seconds(5, xoj::util::wrap_v<clearMemoryTimer>, this);
}

XournalView::~XournalView() {
    if (this->mediaAnimationController) {
        this->mediaAnimationController->shutdown();
    }
    // GtkScrolledWindow can keep the canvas alive until the window is destroyed.
    // The widget may already have been disposed (its input then is gone).
    auto* xournalWidget = GTK_XOURNAL(this->widget.get());
    if (xournalWidget->input) {
        xournalWidget->input->disconnect();
    }
    // The widget can outlive this view: do not leave it with a dangling pointer to it
    xournalWidget->view = nullptr;
    g_signal_handlers_disconnect_by_data(this->widget.get(), this);
    // Destroy page views (joining any in-flight RenderJob via Scheduler::removePage) before freeing the controller.
    this->viewPages.clear();
    this->mediaAnimationController.reset();
    this->preloadTimeout.cancel();
    this->preloadDeadlineUs = 0;
}

auto XournalView::clearMemoryTimer(XournalView* widget) -> gboolean {
    // Let the scroll-settle timer own cleanup while an adjustment burst is active.
    if (!widget->preloadTimeout) {
        widget->cleanupBufferCache();
    }
    return G_SOURCE_CONTINUE;
}

auto XournalView::preloadPagesTimer(XournalView* widget) -> gboolean {
    const gint64 now = g_get_monotonic_time();
    if (now < widget->preloadDeadlineUs) {
        const gint64 remainingMs = (widget->preloadDeadlineUs - now + 999) / 1000;
        const guint delayMs = static_cast<guint>(std::max<gint64>(1, remainingMs));
        widget->preloadTimeout.consume();
        widget->preloadTimeout = g_timeout_add(delayMs, xoj::util::wrap_v<preloadPagesTimer>, widget);
        return G_SOURCE_REMOVE;
    }

    widget->preloadTimeout.consume();
    widget->preloadDeadlineUs = 0;
    const auto generation = widget->preloadGeneration.load(std::memory_order_acquire);
    widget->preloadSurroundingPages(generation);
    if (widget->currentPage != npos && widget->currentPage < widget->viewPages.size() &&
        widget->control->getSettings()->isEagerPageCleanup()) {
        widget->cleanupBufferCache();
    }
    return G_SOURCE_REMOVE;
}

void XournalView::syncMediaAnimations() {
    if (this->mediaAnimationController) {
        this->mediaAnimationController->sync();
    }
}

auto XournalView::preloadVisiblePages(std::uint64_t generation) -> void {
    auto visiblePages = this->getLayout()->getVisiblePages();
    if (this->currentPage != npos &&
        std::find(visiblePages.begin(), visiblePages.end(), this->currentPage) == visiblePages.end()) {
        visiblePages.emplace_back(this->currentPage);
    }

    for (const size_t page: visiblePages) {
        if (page < this->viewPages.size() && !this->viewPages[page]->hasBuffer()) {
            this->viewPages[page]->rerenderPageForPreload(generation);
        }
    }
}

auto XournalView::preloadSurroundingPages(std::uint64_t generation) -> void {
    if (this->currentPage == npos || this->currentPage >= this->viewPages.size()) {
        return;
    }

    const auto& [pagesLower, pagesUpper] = preloadPageBounds(this->currentPage, this->viewPages.size());
    xoj_assert(pagesLower <= pagesUpper);

    auto queuePage = [this, generation](size_t page) {
        if (!this->viewPages[page]->hasBuffer()) {
            this->viewPages[page]->rerenderPageForPreload(generation);
        }
    };

    queuePage(this->currentPage);

    auto queueBefore = [this, pagesLower, queuePage] {
        for (size_t page = this->currentPage; page > pagesLower;) {
            --page;
            queuePage(page);
        }
    };
    auto queueAfter = [this, pagesUpper, queuePage] {
        for (size_t page = this->currentPage + 1; page < pagesUpper; ++page) {
            queuePage(page);
        }
    };

    if (this->preloadDirection < 0) {
        queueBefore();
        queueAfter();
    } else {
        queueAfter();
        queueBefore();
    }
}

auto XournalView::schedulePreloadPages() -> void {
    if (this->currentPage == npos || this->currentPage >= this->viewPages.size()) {
        this->preloadTimeout.cancel();
        this->preloadDeadlineUs = 0;
        return;
    }

    this->preloadDeadlineUs = g_get_monotonic_time() + static_cast<gint64>(PRELOAD_DEBOUNCE_MILLISECONDS) * 1000;
    if (!this->preloadTimeout) {
        this->preloadTimeout = g_timeout_add(PRELOAD_DEBOUNCE_MILLISECONDS, xoj::util::wrap_v<preloadPagesTimer>, this);
    }
}

auto XournalView::scrollChanged() -> void {
    const auto generation = this->preloadGeneration.fetch_add(1, std::memory_order_release) + 1;
    this->control->getScheduler()->cancelStalePreloadPages(generation);
    this->syncMediaAnimations();
    this->preloadVisiblePages(generation);
    this->schedulePreloadPages();
}

auto XournalView::cleanupBufferCache() -> void {
    if (this->currentPage == npos || this->currentPage >= this->viewPages.size()) {
        return;
    }

    const auto& [pagesLower, pagesUpper] = this->preloadPageBounds(this->currentPage, this->viewPages.size());
    xoj_assert(pagesLower <= pagesUpper);

    std::unordered_set<size_t> retainedPdfPages;

    for (size_t i = 0; i < this->viewPages.size(); i++) {
        auto&& page = this->viewPages[i];
        const bool isPreload = pagesLower <= i && i < pagesUpper;
        const bool shouldRetain = isPreload || page->isVisible();

        if (shouldRetain) {
            const size_t pdfPageNo = page->getPage()->getPdfPageNr();
            if (pdfPageNo != npos) {
                retainedPdfPages.insert(pdfPageNo);
            }
            continue;
        } else if (page->hasBuffer()) {
            page->tryDeleteViewBuffer();
        }
    }

    if (this->cache) {
        this->cache->evictAllExcept(retainedPdfPages);
    }
}

auto XournalView::getCurrentPage() const -> size_t { return currentPage; }

const int scrollKeySize = 30;

void XournalView::beginColorPick() {
    this->pickingColor = true;
    getCursor()->setPickingColor(true);
}

void XournalView::releaseAltColorPick() {
    if (pickingWithAlt) {
        pickingWithAlt = false;
        cancelColorPick();
    }
}

void XournalView::cancelColorPick() {
    this->pickingColor = false;
    getCursor()->setPickingColor(false);
    if (pickLoupe) {
        pickLoupe->hide();
    }
}

xoj::util::CairoSurfaceSPtr XournalView::renderPixels(const xoj::util::Point<double>& layoutPos, int n) const {
    XojPageView* page = getLayout()->getPageViewAt(round_cast<int>(layoutPos.x), round_cast<int>(layoutPos.y));
    if (!page) {
        return nullptr;
    }
    const auto origin = page->getPixelPosition();
    const double relX = std::floor(layoutPos.x) - origin.x - n / 2;
    const double relY = std::floor(layoutPos.y) - origin.y - n / 2;
    const double zoom = getZoom();

    // Sample directly from the cached page buffer when available; fall back to DocumentView only when unbuffered.
    xoj::util::CairoSurfaceSPtr surface(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, n, n), xoj::util::adopt);
    xoj::util::CairoSPtr cr(cairo_create(surface.get()), xoj::util::adopt);
    if (!page->sampleBufferPixels(cr.get(), relX, relY, zoom)) {
        cairo_translate(cr.get(), -relX, -relY);
        cairo_scale(cr.get(), zoom, zoom);
        DocumentView view;
        view.setPdfCache(getCache());
        std::shared_lock<Document> lock(*getDocument());
        view.drawPage(page->getPage(), cr.get(), false);
    } else if (this->mediaAnimationController) {
        cairo_save(cr.get());
        cairo_translate(cr.get(), -relX, -relY);
        cairo_scale(cr.get(), zoom, zoom);
        const bool fadeOut = getControl()->getToolHandler()->getToolType() == TOOL_PLAY_OBJECT;
        this->mediaAnimationController->paintPageOverlays(page, cr.get(), fadeOut);
        cairo_restore(cr.get());
    }
    cairo_surface_flush(surface.get());
    return surface;
}

void XournalView::updateColorPickLoupe(const xoj::util::Point<double>& widgetPos,
                                       const xoj::util::Point<double>& layoutPos) {
    GtkWidget* overlay = gtk_widget_get_ancestor(getWidget(), GTK_TYPE_OVERLAY);
    if (!overlay) {
        return;
    }
    auto pixels = renderPixels(layoutPos, ColorPickLoupe::GRID);
    if (!pixels) {
        if (pickLoupe) {
            pickLoupe->hide();
        }
        return;
    }
    if (!pickLoupe) {
        pickLoupe = std::make_unique<ColorPickLoupe>(GTK_OVERLAY(overlay));
    }
    graphene_point_t in = GRAPHENE_POINT_INIT(static_cast<float>(widgetPos.x), static_cast<float>(widgetPos.y));
    graphene_point_t out;
    if (!gtk_widget_compute_point(getWidget(), overlay, &in, &out)) {
        return;
    }
    pickLoupe->show({double(out.x), double(out.y)}, std::move(pixels));
}

std::optional<Color> XournalView::sampleColorAt(const xoj::util::Point<double>& layoutPos) const {
    auto surface = renderPixels(layoutPos, 1);
    if (!surface) {
        return std::nullopt;
    }
    const auto* px = reinterpret_cast<const uint32_t*>(cairo_image_surface_get_data(surface.get()));
    const uint32_t argb = *px;
    const uint32_t a = argb >> 24;
    if (a == 0) {
        return std::nullopt;
    }
    // Un-premultiply (the page background is opaque, so this is normally the identity)
    auto un = [a](uint32_t c) { return std::min<uint32_t>(255, (c * 255 + a / 2) / a); };
    return Color(static_cast<uint8_t>(un((argb >> 16) & 0xFF)), static_cast<uint8_t>(un((argb >> 8) & 0xFF)),
                 static_cast<uint8_t>(un(argb & 0xFF)));
}

void XournalView::finishColorPick(const xoj::util::Point<double>& layoutPos) {
    cancelColorPick();
    if (pickingWithAlt) {
        beginColorPick();  // Alt is still held: keep picking until it is released
    }
    auto picked = sampleColorAt(layoutPos);
    if (!picked) {
        return;
    }
    Control* ctrl = getControl();
    auto* actions = ctrl->getActionDatabase();
    if (!actions->isActionEnabled(Action::TOOL_COLOR)) {
        ctrl->selectTool(TOOL_PEN);  // The current tool has no color: pick it up with the pen
    }
    actions->fireChangeActionState(Action::TOOL_COLOR, *picked);
    if (auto* overlay = ctrl->getWindow()->getToastOverlay()) {
        char text[32];
        g_snprintf(text, sizeof text, "#%02X%02X%02X", picked->red, picked->green, picked->blue);
        std::string msg = std::string(_("Color picked")) + " " + text;
        AdwToast* toast = adw_toast_new(msg.c_str());
        adw_toast_set_timeout(toast, 2);
        adw_toast_overlay_add_toast(overlay, toast);
    }
}

bool XournalView::canArmAltColorPick(const KeyEvent& event) const {
    if ((event.keyval != GDK_KEY_Alt_L && event.keyval != GDK_KEY_Alt_R) || this->pickingColor ||
        (event.state & (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) || control->getTextEditor() || getSelection() != nullptr) {
        return false;
    }
    if (this->widget && GTK_XOURNAL(this->widget.get())->input &&
        GTK_XOURNAL(this->widget.get())->input->hasActiveInput()) {
        return false;
    }
    const ToolHandler* toolHandler = control->getToolHandler();
    if (!toolHandler->hasCapability(TOOL_CAP_COLOR)) {
        return false;
    }
    const ToolType tt = toolHandler->getToolType();
    if (tt == TOOL_ERASER || tt == TOOL_SMART_SELECT) {
        return false;
    }
    if (tt == TOOL_PEN || tt == TOOL_HIGHLIGHTER) {
        const DrawingType dt = toolHandler->getDrawingType();
        if (dt != DRAWING_TYPE_DEFAULT && dt != DRAWING_TYPE_SHAPE_RECOGNIZER) {
            return false;
        }
    }
    return true;
}

auto XournalView::onKeyPressEvent(const KeyEvent& event) -> bool {
    if (canArmAltColorPick(event)) {
        // Like Photoshop: Alt turns a drawing tool into the eyedropper for as long as it is held
        pickingWithAlt = true;
        beginColorPick();
        return false;
    }
    if (this->pickingColor && event.keyval == GDK_KEY_Escape) {
        pickingWithAlt = false;
        cancelColorPick();
        return true;
    }
    size_t p = getCurrentPage();
    if (p != npos && p < this->viewPages.size()) {
        auto& v = this->viewPages[p];
        if (v->onKeyPressEvent(event)) {
            return true;
        }
    }

    if (auto* selection = getSelection(); selection && selection->onModifierKeyEvent(event, true)) {
        return true;
    }

    auto keyval = event.keyval;
    auto state = event.state;
    if (keyval == GDK_KEY_Escape) {
        if (auto* tool = getControl()->getWindow()->getPdfToolbox(); tool->hasSelection()) {
            tool->userCancelSelection();
            return true;
        }
        if (auto* selection = getSelection(); selection) {
            clearSelection();
            return true;
        }
    }

    // Let enabled plugins handle canvas-scoped shortcuts after text/input editing but before built-in navigation.
    // This keeps one-letter shortcuts out of text entry and allows plugins to override layout-relative keys such as
    // Shift+J/K without changing the fallback behavior when the plugin is disabled.
    if (control->getPluginController()->handleKeyPress(event)) {
        return true;
    }

    if (auto* tool = getControl()->getWindow()->getPdfToolbox(); tool->hasSelection()) {
        if ((keyval == GDK_KEY_c && state == GDK_CONTROL_MASK) || keyval == GDK_KEY_Copy) {
            // Shortcut to get selected PDF text.
            tool->copyTextToClipboard();
            return true;
        }
    }

    if (auto* selection = getSelection(); selection) {
        if (state == GDK_CONTROL_MASK && (keyval == GDK_KEY_equal || keyval == GDK_KEY_KP_Add ||
                                          keyval == GDK_KEY_minus || keyval == GDK_KEY_KP_Subtract)) {
            const bool increase = keyval == GDK_KEY_equal || keyval == GDK_KEY_KP_Add;
            selection->scaleSelection(increase ? KEYBOARD_SCALE_STEP : 1.0 / KEYBOARD_SCALE_STEP);
            return true;
        }

        int d = REGULAR_MOVE_AMOUNT;
        if (state == GDK_ALT_MASK) {
            d = SMALL_MOVE_AMOUNT;
        } else if (state == GDK_SHIFT_MASK) {
            d = LARGE_MOVE_AMOUNT;
        }

        int xdir = 0;
        int ydir = 0;
        if (keyval == GDK_KEY_Left) {
            xdir = -1;
        } else if (keyval == GDK_KEY_Up) {
            ydir = -1;
        } else if (keyval == GDK_KEY_Right) {
            xdir = 1;
        } else if (keyval == GDK_KEY_Down) {
            ydir = 1;
        }
        if (xdir != 0 || ydir != 0) {
            selection->moveSelection(d * xdir, d * ydir, /*addMoveUndo=*/true);
            selection->ensureWithinVisibleArea();
            return true;
        }
    }

    if (auto* geom = GTK_XOURNAL(widget.get())->input->getGeometryToolInputHandler(); geom && geom->keyPressed(event)) {
        return true;
    }

    // Use the physical modifiers here so a consumed Shift/AltGr cannot trigger bare tool keys.
    const auto modifiers = event.sourceEvent ? gdk_event_get_modifier_state(event.sourceEvent) : state;
    if (xoj::keys::handleBareKey(control, keyval, modifiers, false,
                                 event.sourceEvent ? gdk_key_event_get_keycode(event.sourceEvent) : 0)) {
        return true;
    }

    Layout* layout = this->getLayout();

    if (!state) {
        if (keyval == GDK_KEY_Page_Down || keyval == GDK_KEY_KP_Page_Down) {
            control->getScrollHandler()->goToNextPage();
            return true;
        }
        if (keyval == GDK_KEY_Page_Up || keyval == GDK_KEY_KP_Page_Up) {
            control->getScrollHandler()->goToPreviousPage();
            return true;
        }
    }

    if (keyval == GDK_KEY_space && !(state & (GDK_CONTROL_MASK | GDK_ALT_MASK))) {
        this->spacePanHeld = true;
        getCursor()->setTemporaryHand(true);
        return true;
    }

    // Numeric keypad always navigates by page
    if (keyval == GDK_KEY_KP_Up) {
        this->pageRelativeXY(0, -1);
        return true;
    }

    if (keyval == GDK_KEY_KP_Down) {
        this->pageRelativeXY(0, 1);
        return true;
    }

    if (keyval == GDK_KEY_KP_Left) {
        this->pageRelativeXY(-1, 0);
        return true;
    }

    if (keyval == GDK_KEY_KP_Right) {
        this->pageRelativeXY(1, 0);
        return true;
    }


    if (keyval == GDK_KEY_Up || keyval == GDK_KEY_k || keyval == GDK_KEY_K) {
        if (layout->isPresentationMode()) {
            control->getScrollHandler()->goToPreviousPage();
            return true;
        }

        if (state == GDK_SHIFT_MASK) {
            this->pageRelativeXY(0, -1);
            return true;
        }
        if (!state) {
            layout->scrollRelative(0, -scrollKeySize);
            return true;
        }
    }

    if (keyval == GDK_KEY_Down || keyval == GDK_KEY_j || keyval == GDK_KEY_J) {
        if (layout->isPresentationMode()) {
            control->getScrollHandler()->goToNextPage();
            return true;
        }

        if (state == GDK_SHIFT_MASK) {
            this->pageRelativeXY(0, 1);
            return true;
        }
        if (!state) {
            layout->scrollRelative(0, scrollKeySize);
            return true;
        }
    }

    if (keyval == GDK_KEY_Left || keyval == GDK_KEY_h) {
        if (state == GDK_SHIFT_MASK) {
            this->pageRelativeXY(-1, 0);
            return true;
        }
        if (!state) {
            if (layout->isPresentationMode()) {
                control->getScrollHandler()->goToPreviousPage();
            } else {
                layout->scrollRelative(-scrollKeySize, 0);
            }
            return true;
        }
    }

    if (keyval == GDK_KEY_Right || keyval == GDK_KEY_l) {
        if (state == GDK_SHIFT_MASK) {
            this->pageRelativeXY(1, 0);
            return true;
        }

        if (!state) {
            if (layout->isPresentationMode()) {
                control->getScrollHandler()->goToNextPage();
            } else {
                layout->scrollRelative(scrollKeySize, 0);
            }
            return true;
        }
    }

    if (keyval == GDK_KEY_End || keyval == GDK_KEY_KP_End) {
        control->getScrollHandler()->goToLastPage();
        return true;
    }

    if (keyval == GDK_KEY_Home || keyval == GDK_KEY_KP_Home) {
        control->getScrollHandler()->goToFirstPage();
        return true;
    }

    return false;
}

auto XournalView::getRepaintHandler() const -> RepaintHandler* { return this->repaintHandler.get(); }

void XournalView::releaseSpacePan() {
    this->spacePanHeld = false;
    getCursor()->setTemporaryHand(false);
}

auto XournalView::onKeyReleaseEvent(const KeyEvent& event) -> bool {
    if (event.keyval == GDK_KEY_Alt_L || event.keyval == GDK_KEY_Alt_R) {
        releaseAltColorPick();
    }
    if (event.keyval == GDK_KEY_space && this->spacePanHeld) {
        releaseSpacePan();
        return true;
    }
    size_t p = getCurrentPage();
    if (p != npos && p < this->viewPages.size()) {
        auto& v = this->viewPages[p];
        if (v->onKeyReleaseEvent(event)) {
            return true;
        }
    }

    if (auto* selection = getSelection(); selection && selection->onModifierKeyEvent(event, false)) {
        return true;
    }

    return false;
}

void XournalView::onSettingsChanged() {
    if (this->cache) {
        this->cache->updateSettings(control->getSettings());
    }
    if (this->widget && GTK_XOURNAL(this->widget.get())->input) {
        GTK_XOURNAL(this->widget.get())->input->invalidateDeviceCache();
    }
    this->syncMediaAnimations();
}

// send the focus back to the appropriate widget
void XournalView::requestFocus() { gtk_widget_grab_focus(this->widget.get()); }

auto XournalView::searchTextOnPage(const std::string& text, size_t pageNumber, size_t index, size_t* occurrences,
                                   XojPdfRectangle* matchRect) -> bool {
    if (pageNumber == npos || pageNumber >= this->viewPages.size()) {
        return false;
    }
    auto& v = this->viewPages[pageNumber];

    return v->searchTextOnPage(text, index, occurrences, matchRect);
}

void XournalView::forceUpdatePagenumbers() {
    size_t p = this->currentPage;
    this->currentPage = npos;

    control->firePageSelected(p);
}

auto XournalView::getViewFor(size_t pageNr) const -> XojPageView* {
    if (pageNr == npos || pageNr >= this->viewPages.size()) {
        return nullptr;
    }
    return this->viewPages[pageNr].get();
}

auto XournalView::getViewFor(const PageRef& page) const -> XojPageView* {
    if (!page) {
        return nullptr;
    }
    for (const auto& vp: this->viewPages) {
        if (vp && vp->getPage() == page) {
            return vp.get();
        }
    }
    return nullptr;
}

void XournalView::pageSelected(size_t page) {
    if (this->currentPage == page && this->lastSelectedPage == page) {
        return;
    }

    if (page != npos && this->currentPage != npos && page != this->currentPage) {
        this->preloadDirection = page > this->currentPage ? 1 : -1;
    }

    control->getWindow()->getPdfToolbox()->userCancelSelection();

    if (this->lastSelectedPage != npos && this->lastSelectedPage < this->viewPages.size()) {
        this->viewPages[this->lastSelectedPage]->setSelected(false);
    }

    endTextAllPages();

    this->currentPage = page;

    size_t pdfPage = npos;

    if (page != npos && page < viewPages.size()) {
        auto& vp = viewPages[page];
        vp->setSelected(true);
        lastSelectedPage = page;
        pdfPage = vp->getPage()->getPdfPageNr();
    }

    control->updatePageNumbers(currentPage, pdfPage);

    control->updateBackgroundSizeButton();

    if (auto* layout = this->getLayout(); layout && layout->isPresentationMode() && page != npos &&
        page < viewPages.size() && layout->getPresentedPage() != page) {
        layout->setPresentedPage(page);
        if (auto* zoom = control->getZoomControl(); zoom && zoom->isZoomPresentationMode()) {
            zoom->updateZoomPresentationValue(page);
        }
    }

    // Keep pages entering the viewport responsive. Defer surrounding preloads until scrolling settles so the
    // background renderer does not spend the scroll burst on pages which are already stale.
    this->scrollChanged();
}

auto XournalView::getControl() const -> Control* { return control; }

void XournalView::scrollTo(size_t pageNo, XojPdfRectangle rect) {
    if (pageNo >= this->viewPages.size()) {
        return;
    }

    Layout* layout = this->getLayout();
    const bool presentationMode = layout->isPresentationMode();
    if (presentationMode) {
        // Update the single-page LayoutMapper and presentation zoom to pageNo before reading geometry.
        control->firePageSelected(pageNo);
    }

    double zoom = getZoom();

    // Make sure it is visible
    auto p = layout->getPixelCoordinatesOfEntry(pageNo);

    int x = p.x + round_cast<int>(rect.x1 * zoom);
    int y = p.y + round_cast<int>(rect.y1 * zoom);
    int width;
    int height;
    if (rect.x2 == -1 || rect.y2 == -1) {
        auto& v = this->viewPages[pageNo];
        width = v->getDisplayWidth();
        height = v->getDisplayHeight();
    } else {
        width = round_cast<int>((rect.x2 - rect.x1) * zoom);
        height = round_cast<int>((rect.y2 - rect.y1) * zoom);
    }

    if (presentationMode && rect.x2 == -1 && rect.y2 == -1) {
        // Presentation: the page sits in the exact center of the window, never glued to the top or bottom edge
        layout->centerRectInView(x, y, width, height);
    } else {
        layout->ensureRectIsVisible(x, y, width, height);
    }

    // Select the page
    control->firePageSelected(pageNo);
}


void XournalView::pageRelativeXY(int offCol, int offRow) {
    Layout* layout = this->getLayout();
    auto optionalPageIndex = layout->getPageWithRelativePosition(getCurrentPage(), offCol, offRow);
    if (optionalPageIndex) {
        this->scrollTo(*optionalPageIndex);
    }
}


void XournalView::endTextAllPages(XojPageView* except) const {
    for (auto& v: this->viewPages) {
        if (except != v.get()) {
            v->endText();
        }
    }
}

void XournalView::endLinkAllPages(XojPageView* except) const {
    for (auto& v: this->viewPages) {
        if (except != v.get()) {
            v->endLink();
        }
    }
}

void XournalView::endSplineAllPages() const {
    for (auto& v: this->viewPages) {
        v->endSpline();
    }
}

void XournalView::cancelActiveToolInput() const {
    if (this->widget && GTK_XOURNAL(this->widget.get())->input) {
        GTK_XOURNAL(this->widget.get())->input->cancelActiveToolInput();
    }
    for (auto& v: this->viewPages) {
        v->cancelActiveToolInput();
    }
}

void XournalView::resetShapeRecognizers() const {
    for (auto& v: this->viewPages) {
        v->resetShapeRecognizer();
    }
}

void XournalView::layerChanged(size_t page) {
    this->syncMediaAnimations();
    if (page != npos && page < this->viewPages.size()) {
        this->viewPages[page]->rerenderPage();
    }
}

void XournalView::getPasteTarget(double& x, double& y) const {
    size_t pageNo = getCurrentPage();
    if (pageNo == npos) {
        return;
    }

    if (auto rect = getVisibleRect(pageNo)) {
        x = rect->x + rect->width / 2;
        y = rect->y + rect->height / 2;
    }
}

auto XournalView::getVisibleRect(size_t page) const -> std::optional<Rectangle<double>> {
    if (page == npos || page >= this->viewPages.size()) {
        return std::nullopt;
    }
    auto& p = this->viewPages[page];

    return getVisibleRect(p.get());
}

auto XournalView::getVisibleRect(const XojPageView* redrawable) const -> std::optional<Rectangle<double>> {
    return gtk_xournal_get_visible_area(this->widget.get(), redrawable);
}

void XournalView::recreatePdfCache() {
    this->cache.reset();

    Document* doc = control->getDocument();
    doc->lock_shared();
    if (doc->getPdfPageCount() != 0) {
        this->cache = std::make_unique<PdfCache>(doc->getPdfDocument(), control->getSettings());
    }
    doc->unlock_shared();
}

/**
 * @return Helper class for Touch specific fixes
 */
auto XournalView::getHandRecognition() const -> HandRecognition* {
    return GTK_XOURNAL(widget.get())->input->getHandRecognition();
}

/**
 * @return Scrollbars
 */
auto XournalView::getScrollHandling() const -> ScrollHandling* { return scrollHandling; }

auto XournalView::getWidget() const -> GtkWidget* { return widget.get(); }

void XournalView::ensureRectIsVisible(int x, int y, int width, int height) {
    Layout* layout = this->getLayout();
    layout->ensureRectIsVisible(x, y, width, height);
}

void XournalView::zoomChanged() {
    ZoomControl* zoom = control->getZoomControl();
    {
        Layout::DelayUpdateGuard guard(*this->getLayout(), /*fullRepaint=*/true);
        this->getLayout()->recomputeCenteringPadding();

        if (zoom->isZoomPresentationMode()) {
            scrollTo(this->getCurrentPage());
        } else if (zoom->isZoomSequenceActive()) {
            auto pos = zoom->getScrollPositionAfterZoom();
            Layout* layout = this->getLayout();
            layout->scrollAbs(pos.x, pos.y);
        }

        this->lastSelectionPaintBounds.reset();
    }

    // Updates the Eraser's cursor icon in order to make it as big as the erasing area
    control->getCursor()->updateCursor();

    // if we changed the zoom of the page, we should hide the pdf floating toolbox
    // and if user clicked the selection again, the floating toolbox shows again
    control->getWindow()->getPdfToolbox()->hide();

    this->control->getScheduler()->blockRerenderZoom();

    this->syncMediaAnimations();
}

void XournalView::pageSizeChanged(size_t page) {
    layoutPages();
    this->syncMediaAnimations();
    if (page != npos && page < this->viewPages.size()) {
        this->viewPages[page]->rerenderPage(/* sizeChanged */ true);
    }
}

void XournalView::pageChanged(size_t page) {
    this->syncMediaAnimations();
    if (page != npos && page < this->viewPages.size()) {
        this->viewPages[page]->rerenderPage();
    }
}

void XournalView::pageDeleted(size_t page) {
    const size_t currentPageNo = control->getCurrentPageNo();

    if (page < viewPages.size()) {
        // Hold off the scheduler render/bg lanes while viewPages shifts and Layout::recalculate() rebuilds pc.mapper
        // so background RenderJobs never read a partially shifted or null slot in viewPages.
        XournalScheduler* scheduler = this->control->getScheduler();
        scheduler->lock();

        if (EditSelection* sel = getSelection();
            sel && (sel->getView() == viewPages[page].get() || sel->getSourceView() == viewPages[page].get())) {
            clearSelection();
        }
        if (this->mediaAnimationController) {
            this->mediaAnimationController->onPageViewRemoved(viewPages[page].get());
        }
        viewPages.erase(begin(viewPages) + static_cast<long>(page));
        layoutPages();

        scheduler->unlock();
    } else {
        layoutPages();
    }

    if (currentPageNo > page) {
        control->getScrollHandler()->scrollToPage(currentPageNo - 1);
    } else {
        control->getScrollHandler()->scrollToPage(currentPageNo);
    }
    this->syncMediaAnimations();
}

auto XournalView::getTextEditor() const -> TextEditor* {
    for (auto&& page: viewPages) {
        if (page->getTextEditor()) {
            return page->getTextEditor();
        }
    }

    return nullptr;
}

auto XournalView::getCache() const -> PdfCache* { return this->cache.get(); }

void XournalView::pageInserted(size_t page) {
    Document* doc = control->getDocument();
    doc->lock_shared();
    auto pageView = std::make_unique<XojPageView>(this, doc->getPage(page));
    doc->unlock_shared();

    XournalScheduler* scheduler = this->control->getScheduler();
    scheduler->lock();
    viewPages.insert(begin(viewPages) + as_signed(page), std::move(pageView));

    layoutPages();
    // check which pages are visible and select the most visible page
    Layout* layout = this->getLayout();
    layout->updateVisibility();
    this->syncMediaAnimations();
    scheduler->unlock();
}

auto XournalView::getZoom() const -> double { return control->getZoomControl()->getZoom(); }

auto XournalView::getDpiScaleFactor() const -> int { return gtk_widget_get_scale_factor(widget.get()); }

void XournalView::clearSelection() {
    if (control->getWindow()) {
        auto* toolbox = control->getWindow()->getPdfToolbox();
        if (!toolbox->hasSelection()) {
            toolbox->hide();
        }
    }
    EditSelection* sel = GTK_XOURNAL(widget.get())->selection;
    if (sel) {
        const Range oldBounds = sel->getPaintBoundsInView();
        this->lastSelectionPaintBounds =
                this->lastSelectionPaintBounds ? this->lastSelectionPaintBounds->unite(oldBounds) : oldBounds;
    }
    GTK_XOURNAL(widget.get())->selection = nullptr;
    delete sel;

    control->setClipboardHandlerSelection(getSelection());

    getCursor()->setMouseSelectionType(CURSOR_SELECTION_NONE);
    control->getToolHandler()->setSelectionEditTools(false, false, false, false);
    this->syncMediaAnimations();
}

void XournalView::deleteSelection(EditSelection* sel) {
    if (sel == nullptr) {
        sel = getSelection();
    }

    if (sel) {
        auto undo = std::make_unique<DeleteUndoAction>(sel->getSourcePage(), false);
        sel->fillUndoItem(undo.get());
        control->getUndoRedoHandler()->addUndoAction(std::move(undo));

        clearSelection();

        repaintSelection(true);
    }
}

void XournalView::setSelection(EditSelection* selection) {
    clearSelection();
    if (!selection) {
        return;
    }

    GTK_XOURNAL(this->widget.get())->selection = selection;
    control->setClipboardHandlerSelection(getSelection());
    syncSelectionEditTools();
    repaintSelection();
    this->syncMediaAnimations();
}

void XournalView::syncSelectionEditTools() {
    EditSelection* selection = getSelection();
    if (!selection) {
        control->getToolHandler()->setSelectionEditTools(false, false, false, false);
        return;
    }

    bool canChangeSize = false;
    bool canChangeColor = false;
    bool canChangeFill = false;
    bool canChangeLineStyle = false;

    for (const Element* e: selection->getElementsView()) {
        switch (e->getType()) {
            case ELEMENT_TEXT:
                canChangeColor = true;
                continue;
            case ELEMENT_STROKE: {
                canChangeSize = true;

                const auto* s = dynamic_cast<const Stroke*>(e);
                if (s->getToolType() == StrokeTool::PEN) {
                    // can change everything, leave loop with break
                    canChangeColor = true;
                    canChangeFill = true;
                    canChangeLineStyle = true;
                    break;
                }
                if (s->getToolType() == StrokeTool::HIGHLIGHTER) {
                    canChangeColor = true;
                    canChangeFill = true;
                }
                continue;
            }
            default:
                continue;
        }

        // leave loop
        break;
    }

    control->getToolHandler()->setSelectionEditTools(canChangeColor, canChangeSize, canChangeFill, canChangeLineStyle);
}

void XournalView::repaintSelection(bool evenWithoutSelection) {
    EditSelection* selection = getSelection();
    if (!evenWithoutSelection && selection == nullptr) {
        return;
    }

    Range dirty;
    if (this->lastSelectionPaintBounds) {
        dirty = *this->lastSelectionPaintBounds;
    }
    if (selection) {
        const Range current = selection->getPaintBoundsInView();
        dirty = dirty.isValid() ? dirty.unite(current) : current;
        this->lastSelectionPaintBounds = current;
    } else {
        this->lastSelectionPaintBounds.reset();
    }

    if (dirty.isValid() && !dirty.empty()) {
        gtk_xournal_repaint_area(this->widget.get(), floor_cast<int>(dirty.minX), floor_cast<int>(dirty.minY),
                                 ceil_cast<int>(dirty.maxX), ceil_cast<int>(dirty.maxY));
    } else if (evenWithoutSelection) {
        gtk_xournal_repaint(this->widget.get());
    }
}

void XournalView::layoutPages() {
    this->lastSelectionPaintBounds.reset();
    this->getLayout()->recalculate();
    this->syncMediaAnimations();
}

auto XournalView::getDisplayHeight() const -> int { return gtk_widget_get_height(this->widget.get()); }

auto XournalView::getDisplayWidth() const -> int { return gtk_widget_get_width(this->widget.get()); }

auto XournalView::isPageVisible(size_t page, int* visibleHeight) const -> bool {
    if (auto rect = getVisibleRect(page)) {
        if (visibleHeight) {
            *visibleHeight = round_cast<int>(rect->height);
        }
        return true;
    }
    if (visibleHeight) {
        *visibleHeight = 0;
    }

    return false;
}

void XournalView::documentChanged(DocumentChangeType type) {
    if (type != DOCUMENT_CHANGE_CLEARED && type != DOCUMENT_CHANGE_COMPLETE) {
        return;
    }

    XournalScheduler* scheduler = this->control->getScheduler();
    scheduler->lock();
    scheduler->removeAllJobs();

    if (this->mediaAnimationController) {
        this->mediaAnimationController->clear();
    }

    clearSelection();

    recreatePdfCache();

    Document* doc = control->getDocument();
    doc->lock_shared();

    viewPages.clear();
    size_t pagecount = doc->getPageCount();
    viewPages.reserve(pagecount);
    for (size_t i = 0; i < pagecount; i++) {
        viewPages.emplace_back(std::make_unique<XojPageView>(this, doc->getPage(i)));
    }

    doc->unlock_shared();

    layoutPages();
    scrollTo(0);
    this->syncMediaAnimations();

    scheduler->unlock();
}

auto XournalView::cut() -> bool {
    size_t p = getCurrentPage();
    if (p == npos || p >= viewPages.size()) {
        return false;
    }

    auto& page = viewPages[p];
    return page->cut();
}

auto XournalView::copy() -> bool {
    size_t p = getCurrentPage();
    if (p == npos || p >= viewPages.size()) {
        return false;
    }

    if (viewPages[p]->copy()) {
        return true;
    }

    auto* toolbox = control->getWindow()->getPdfToolbox();
    if (toolbox->hasSelection()) {
        toolbox->copyTextToClipboard();
        return true;
    }
    return false;
}

auto XournalView::paste() -> bool {
    size_t p = getCurrentPage();
    if (p == npos || p >= viewPages.size()) {
        return false;
    }

    auto& page = viewPages[p];
    return page->paste();
}

auto XournalView::actionDelete() -> bool {
    size_t p = getCurrentPage();
    if (p == npos || p >= viewPages.size()) {
        return false;
    }

    auto& page = viewPages[p];
    return page->actionDelete();
}

auto XournalView::getDocument() const -> Document* { return control->getDocument(); }

auto XournalView::getViewPages() const -> std::vector<std::unique_ptr<XojPageView>> const& { return viewPages; }

auto XournalView::getCursor() const -> XournalppCursor* { return control->getCursor(); }

auto XournalView::getSelection() const -> EditSelection* {
    g_return_val_if_fail(this->widget.get() != nullptr, nullptr);
    g_return_val_if_fail(GTK_IS_XOURNAL(this->widget.get()), nullptr);

    return GTK_XOURNAL(this->widget.get())->selection;
}

auto XournalView::getLayout() const -> Layout* { return gtk_xournal_get_layout(getWidget()); }

bool XournalView::isPreloadGenerationCurrent(std::uint64_t generation) const {
    return this->preloadGeneration.load(std::memory_order_acquire) == generation;
}
