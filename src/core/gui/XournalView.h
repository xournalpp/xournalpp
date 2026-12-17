/*
 * Xournal++
 *
 * The widget which displays the PDF and the drawings
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <atomic>    // for atomic
#include <cstddef>   // for size_t
#include <cstdint>   // for uint64_t
#include <limits>    // for numeric_limits
#include <memory>    // for unique_ptr
#include <optional>  // for optional
#include <string>    // for string
#include <utility>   // for pair
#include <vector>    // for vector

#include <gdk/gdk.h>  // for GdkEventKey, GdkEventExpose
#include <glib.h>     // for gboolean
#include <gtk/gtk.h>  // for GtkWidget, GtkAllocation

#include "control/zoom/ZoomListener.h"     // for ZoomListener
#include "gui/inputdevices/InputEvents.h"  // for KeyEvent
#include "gui/widgets/ColorPickLoupe.h"    // for ColorPickLoupe
#include "model/DocumentChangeType.h"      // for DocumentChangeType
#include "model/DocumentListener.h"        // for DocumentListener
#include "model/PageRef.h"                 // for PageRef
#include "pdf/base/XojPdfPage.h"           // for XojPdfRectangle
#include "util/Color.h"                    // for Color
#include "util/Point.h"                    // for Point
#include "util/Range.h"                    // for Range
#include "util/Rectangle.h"                // for Rectangle
#include "util/Util.h"                     // for npos
#include "util/raii/CairoWrappers.h"       // for CairoSurfaceSPtr
#include "util/raii/GObjectSPtr.h"
#include "util/raii/GSourceURef.h"

class Control;
class XournalppCursor;
class Document;
class EditSelection;
class XojPageView;
class XojPdfRectangle;
class PdfCache;
class RepaintHandler;
class ScrollHandling;
class TextEditor;
class HandRecognition;
class Layout;
namespace xoj::gui {
class MediaAnimationController;
}  // namespace xoj::gui

class XournalView: public DocumentListener, public ZoomListener {
public:
    XournalView(GtkScrolledWindow* parent, Control* control, ScrollHandling* scrollHandling);
    ~XournalView() override;

public:
    // Recalculate the layout width and height amd layout the pages with the updated layout size
    void layoutPages();

    void scrollTo(size_t pageNo, XojPdfRectangle rect = {0, 0, -1, -1});

    // Relative navigation in current layout:
    void pageRelativeXY(int offCol, int offRow);

    size_t getCurrentPage() const;

    void clearSelection();

    void layerChanged(size_t page);

    void requestFocus();

    void forceUpdatePagenumbers();

    XojPageView* getViewFor(size_t pageNr) const;
    XojPageView* getViewFor(const PageRef& page) const;

    bool searchTextOnPage(const std::string& text, size_t pageNumber, size_t index, size_t* occurrences,
                          XojPdfRectangle* matchRect);

    bool cut();
    bool copy();
    bool paste();

    void getPasteTarget(double& x, double& y) const;

    bool actionDelete();

    void endTextAllPages(XojPageView* except = nullptr) const;

    void endLinkAllPages(XojPageView* except = nullptr) const;

    void endSplineAllPages() const;
    void cancelActiveToolInput() const;
    void resetShapeRecognizers() const;

    int getDisplayWidth() const;
    int getDisplayHeight() const;

    bool isPageVisible(size_t page, int* visibleHeight) const;

    void ensureRectIsVisible(int x, int y, int width, int height);

    void setSelection(EditSelection* selection);
    void syncSelectionEditTools();
    EditSelection* getSelection() const;
    void deleteSelection(EditSelection* sel = nullptr);
    void repaintSelection(bool evenWithoutSelection = false);

    TextEditor* getTextEditor() const;
    std::vector<std::unique_ptr<XojPageView>> const& getViewPages() const;

    Control* getControl() const;
    double getZoom() const;
    int getDpiScaleFactor() const;
    Document* getDocument() const;
    PdfCache* getCache() const;
    RepaintHandler* getRepaintHandler() const;
    GtkWidget* getWidget() const;
    XournalppCursor* getCursor() const;
    Layout* getLayout() const;

    bool isPreloadGenerationCurrent(std::uint64_t generation) const;
    [[nodiscard]] std::uint64_t getPreloadGeneration() const {
        return this->preloadGeneration.load(std::memory_order_acquire);
    }
    [[nodiscard]] unsigned int getPreloadTimerId() const { return this->preloadTimeout.getId(); }
    [[nodiscard]] gint64 getPreloadDeadlineUs() const { return this->preloadDeadlineUs; }


    /// Return the rectangle (if any) which is visible on screen in page cooordinates
    std::optional<xoj::util::Rectangle<double>> getVisibleRect(size_t page) const;
    /// Return the rectangle (if any) which is visible on screen in page cooordinates
    std::optional<xoj::util::Rectangle<double>> getVisibleRect(const XojPageView* redrawable) const;

    /**
     * Recreate the PDF cache, for example after the underlying PDF file has changed
     */
    void recreatePdfCache();

    /**
     * A pen action was detected now, therefore ignore touch events
     * for a short time
     */
    void penActionDetected();

    /**
     * @return Helper class for Touch specific fixes
     */
    HandRecognition* getHandRecognition() const;

    /**
     * @return Scrollbars
     */
    ScrollHandling* getScrollHandling() const;

public:
    // ZoomListener interface
    void zoomChanged() override;

public:
    // DocumentListener interface
    void pageSelected(size_t page) override;
    void pageSizeChanged(size_t page) override;
    void pageChanged(size_t page) override;
    void pageInserted(size_t page) override;
    void pageDeleted(size_t page) override;
    void documentChanged(DocumentChangeType type) override;

public:
    bool onKeyPressEvent(const KeyEvent& event);
    bool onKeyReleaseEvent(const KeyEvent& event);

    /// Eyedropper mode: while active, the next press on a page picks its color instead of drawing
    void beginColorPick();
    void cancelColorPick();
    /// Drops an eyedropper that is only armed while Alt is held (the window lost focus, Alt was released)
    void releaseAltColorPick();
    bool isPickingColor() const { return pickingColor; }
    bool canArmAltColorPick(const KeyEvent& event) const;
    /// Ends the eyedropper mode. A press on a page (position in layout pixels) sets the tool color.
    /// Follows the pointer while picking: moves the magnifier (position in widget coordinates, layout pixels)
    void updateColorPickLoupe(const xoj::util::Point<double>& widgetPos, const xoj::util::Point<double>& layoutPos);
    void finishColorPick(const xoj::util::Point<double>& layoutPos);
    /// The color the page renders at `layoutPos` (layout pixels), nullopt outside any page
    /// n x n pixels of the page rendering around `layoutPos` (nullptr outside any page)
    xoj::util::CairoSurfaceSPtr renderPixels(const xoj::util::Point<double>& layoutPos, int n) const;
    std::optional<Color> sampleColorAt(const xoj::util::Point<double>& layoutPos) const;

    void onSettingsChanged();
    bool isSpacePanHeld() const { return spacePanHeld; }
    void releaseSpacePan();

    xoj::gui::MediaAnimationController* getMediaAnimationController() const { return mediaAnimationController.get(); }
    void syncMediaAnimations();

private:
    void fireZoomChanged();

    std::pair<size_t, size_t> preloadPageBounds(size_t page, size_t maxPage);

    static auto clearMemoryTimer(XournalView* widget) -> gboolean;
    static auto preloadPagesTimer(XournalView* widget) -> gboolean;

    void cleanupBufferCache();
    void preloadVisiblePages(std::uint64_t generation);
    void preloadSurroundingPages(std::uint64_t generation);
    void schedulePreloadPages();
    void scrollChanged();

private:
    /**
     * Scrollbars
     */
    ScrollHandling* scrollHandling = nullptr;

    xoj::util::WidgetSPtr widget;
    bool spacePanHeld = false;
    bool pickingColor = false;
    bool pickingWithAlt = false;  ///< the eyedropper is armed by holding Alt (Photoshop style) and ends with it
    std::unique_ptr<ColorPickLoupe> pickLoupe;

    std::vector<std::unique_ptr<XojPageView>> viewPages;

    std::unique_ptr<xoj::gui::MediaAnimationController> mediaAnimationController;

    Control* control = nullptr;

    size_t currentPage = 0;
    size_t lastSelectedPage = npos;

    std::unique_ptr<PdfCache> cache;

    /**
     * Handler for rerendering pages / repainting pages
     */
    std::unique_ptr<RepaintHandler> repaintHandler;

    /**
     * Memory cleanup timeout
     */
    xoj::util::GSourceURef cleanupTimeout;

    /**
     * Debounced preload timeout. Surrounding pages are rendered after scrolling settles so that
     * the render worker does not compete with the pages currently entering the viewport.
     */
    xoj::util::GSourceURef preloadTimeout;
    gint64 preloadDeadlineUs = 0;

    /**
     * Generation of the latest scroll/preload request. Jobs from an older generation are speculative and can be
     * discarded when the user changes direction before they reach the render worker.
     */
    std::atomic<std::uint64_t> preloadGeneration = 0;

    /**
     * Direction of the latest page transition: 1 for forward/downward, -1 for backward/upward.
     */
    int preloadDirection = 1;
    std::optional<Range> lastSelectionPaintBounds;

    friend class Layout;
};
