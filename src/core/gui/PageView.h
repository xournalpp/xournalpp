/*
 * Xournal++
 *
 * Displays a single page
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <cstddef>  // for size_t
#include <cstdint>  // for uint64_t
#include <memory>   // for unique_ptr, shared_ptr
#include <mutex>    // for mutex
#include <optional>
#include <string>  // for string
#include <vector>  // for vector

#include <cairo.h>    // for cairo_t
#include <gdk/gdk.h>  // for GdkEventKey, GdkRGBA, GdkRectangle
#include <gtk/gtk.h>  // for GtkWidget

#include "control/ToolEnums.h"
#include "gui/inputdevices/DeviceId.h"
#include "gui/inputdevices/InputEvents.h"
#include "model/PageListener.h"       // for PageListener
#include "model/PageRef.h"            // for PageRef
#include "util/Range.h"               // for Range
#include "util/Rectangle.h"           // for Rectangle
#include "util/Util.h"                // for npos
#include "util/raii/CairoWrappers.h"  // for CairoSurfaceSPtr
#include "util/raii/GObjectSPtr.h"    // for GObjectSPtr
#include "view/Mask.h"                // for Mask
#include "view/Repaintable.h"         // for Repaintable

#include "Layout.h"            // for Layout
#include "LegacyRedrawable.h"  // for LegacyRedrawable

class EraseHandler;
class ImageSizeSelection;
class InputHandler;
class LaserPointerHandler;
class Layer;
class SearchControl;
class Selector;
class Settings;
class Text;
class TextEditor;
class LinkHandler;
class VerticalToolHandler;
class XournalView;
class Element;
class PositionInputData;
class Range;
class TexImage;
class XojPdfRectangle;
class LinkDestination;
class XojPdfPage;
class ShapeRecognizer;
struct StraightLineConstraintState;

namespace xoj::view {
class OverlayView;
class ToolView;
}  // namespace xoj::view

class XojPageView: public LegacyRedrawable, public PageListener, public xoj::view::Repaintable {
public:
    XojPageView(XournalView* xournal, const PageRef& page);
    ~XojPageView() override;

public:
    void addOverlayView(std::unique_ptr<xoj::view::OverlayView>);
    void rerenderPage(bool sizeChanged = false) override;
    void rerenderPageForPreload(std::uint64_t generation);
    void rerenderPageForTarget(double zoom, int dpiScale);
    void rerenderRect(double x, double y, double width, double height) override;
    void clearCancelledPreload(std::uint64_t expectedGeneration);
    void clearCancelledRender();

    void repaintPage() const override;
    void repaintArea(double x1, double y1, double x2, double y2) const override;

    // Repaintable interface
    void flagDirtyRegion(const Range& rg) const override;
    /**
     * @brief This draws the ToolView directly onto the buffer, deletes the view and repaints the given range
     *      Used to avoid blinking when a tool finished editing an element
     */
    void drawAndDeleteToolView(xoj::view::ToolView* v, const Range& rg) override;
    /**
     * @brief Simply deletes an overlay and any trace of it on the display (provided the overlay is contained in the
     * given range)
     */
    void deleteOverlayView(xoj::view::OverlayView* v, const Range& rg) override;

    double getZoom() const override;
    int getDpiScaleFactor() const override;
    ZoomControl* getZoomControl() const override;
    Range getVisiblePart() const override;

    double getWidth() const override;
    double getHeight() const override;

    cairo_operator_t getHighlighterOperator() const override;
    // End of Repaintable interface

    xoj::util::Point<double> toWidgetCoordinates(const xoj::util::Point<double>& p) const override;
    xoj::util::Rectangle<double> toWidgetCoordinates(const xoj::util::Rectangle<double>& r) const override;


    void setSelected(bool selected);

    void setIsVisible(bool visible);

    bool isSelected() const;
    inline bool isVisible() const { return visible; }

    void endText();

    void endLink();

    void endSpline();

    void cancelActiveToolInput();
    void resetShapeRecognizer();
    void finalizeEraser();

    bool searchTextOnPage(const std::string& text, size_t index, size_t* occurrences, XojPdfRectangle* matchRect);

    bool onKeyPressEvent(const KeyEvent& event);
    bool onKeyReleaseEvent(const KeyEvent& event);

    bool cut();
    bool copy();
    bool paste();

    bool actionDelete();

    void deleteViewBuffer() override;
    bool tryDeleteViewBuffer();

    /**
     * Returns whether this PageView contains the
     * given point on the display
     */
    bool containsPoint(int x, int y, bool local = false) const;

    GdkRGBA getSelectionColor() override;
    bool hasBuffer() const;
    bool sampleBufferPixels(cairo_t* cr, double layoutRelX, double layoutRelY, double viewZoom) const;
    bool hasOverlayViews() const { return !this->overlayViews.empty(); }

    struct PageTextureTile {
        double x = 0;
        double y = 0;
        double width = 0;
        double height = 0;
        GdkTexture* texture = nullptr;
    };
    struct TextureSyncInfo {
        bool hasBuffer = false;
        bool scaledPreview = false;
        int bufferDpiScale = 1;
        size_t tilesUpdated = 0;
        gint64 pixelsCopied = 0;
    };

    uint64_t getBufferGeneration() const;
    void clearTextureCache();
    bool syncAndCollectTextureTiles(double zoom, int dpiScale, std::vector<PageTextureTile>& outTiles,
                                    TextureSyncInfo& info);
    void emitLoadingPlaceholderNodes(GtkSnapshot* snapshot, double posX, double posY, int displayWidth,
                                     int displayHeight, double zoom, int scale, double viewportW, double viewportH,
                                     gint64& outRasterPixels);
    void emitHoverNodes(GtkSnapshot* snapshot, double posX, double posY, double zoom, double surfaceScale,
                        gint64& outRasterPixels) const;
    Range getOverlayBoundsInLayout(xoj::util::Point<int> pos, double zoom) const;

    TextEditor* getTextEditor();

    /**
     * Returns a reference to the XojPage belonging to
     * this PageView
     */
    const PageRef getPage() const;

    XournalView* getXournal() const;

    /**
     * Returns the width of this XojPageView as displayed
     * on the display taking into account the current zoom
     */
    int getDisplayWidth() const;
    double getDisplayWidthDouble() const;
    /**
     * Returns the height of this XojPageView as displayed
     * on the display taking into account the current zoom
     */
    int getDisplayHeight() const;
    double getDisplayHeightDouble() const;

    /// Returns the position of the upper-left corner in Layout pixel-coordinates
    xoj::util::Point<int> getPixelPosition() const;

public:  // event handler
    bool onButtonPressEvent(const PositionInputData& pos);
    bool onButtonReleaseEvent(const PositionInputData& pos);
    bool onButtonDoublePressEvent(const PositionInputData& pos);
    bool onButtonTriplePressEvent(const PositionInputData& pos);
    bool onMotionNotifyEvent(const PositionInputData& pos);
    void onSequenceCancelEvent(DeviceId id);
    void onTapEvent(const PositionInputData& pos);
    void updateHover(const PositionInputData& pos);
    void clearHover(bool releasePdf = false);
    bool isConnectingTap() const;

    /**
     * This event fires after onButtonPressEvent and also
     * if no input sequence is actively running and a stylus button was pressed
     */
    bool onButtonClickEvent(const PositionInputData& pos);

    /**
     * This method actually repaints the XojPageView, triggering
     * a rerender call if necessary
     */
    bool paintPage(cairo_t* cr, GdkRectangle* rect);

    void deleteLaserPointerHandler();

    void setGridCoordinates(xoj::util::Point<int> pos);
    xoj::util::Point<int> getGridCoordinates() const;

public:  // listener
    void rectChanged(xoj::util::Rectangle<double>& rect) override;
    void rangeChanged(Range& range) override;
    void pageChanged() override;
    void elementChanged(const Element* elem) override;
    void elementsChanged(const std::vector<const Element*>& elements, const Range& range) override;

private:
    enum class SmartSelectState { Undecided, ObjectMove, Rectangle, PdfText };

    void startText(double x, double y);

    void startSmartSelectDelegate(double x, double y);
    void finalizeSmartSelect(const PositionInputData& pos);
    void cancelSmartSelect();
    bool smartSelectTextAtPress();
    std::shared_ptr<XojPdfPage> getHitTestPage();

    void startLink();

    void drawLoadingPage(cairo_t* cr);
    void paintHoverBounds(cairo_t* cr, double zoom) const;
    void paintPdfLinkHover(cairo_t* cr, double zoom) const;
    void markBufferFullDirtyLocked();
    void markBufferRangeDirtyLocked(const Range& rg);

    /// A link of the page's PDF background, in page coordinates.
    struct PdfLinkHit {
        double x1, y1, x2, y2;
        std::shared_ptr<const LinkDestination> dest;
    };
    /// The PDF link under (x, y) (page coordinates), if any. The page's links are read once and cached.
    std::optional<PdfLinkHit> pdfLinkAt(double x, double y);
    /// Hover feedback for PDF links: link cursor and a tooltip naming the target.
    void updatePdfLinkHover(const PositionInputData& pos);
    void clearPdfLinkHover();

    /**
     * Shows the PDF toolbox at the location of an input event
     */
    void showPdfToolbox(const PositionInputData& pos);

    void deleteView(xoj::view::OverlayView* v);

private:
    PageRef page;
    XournalView* xournal = nullptr;
    Settings* settings = nullptr;
    std::unique_ptr<EraseHandler> eraser;
    std::unique_ptr<StraightLineConstraintState> straightLineConstraint;
    std::unique_ptr<ShapeRecognizer> shapeRecognizer;
    Layer* shapeRecognizerLayer = nullptr;
    std::unique_ptr<InputHandler> inputHandler;

    std::vector<std::unique_ptr<xoj::view::OverlayView>> overlayViews;

    /**
     * The selected (while selection)
     */
    std::unique_ptr<Selector> selector;

    /**
     * The text editor
     */
    std::unique_ptr<TextEditor> textEditor;

    /**
     * For image insertion with size (selects the size)
     */
    std::unique_ptr<ImageSizeSelection> imageSizeSelection;

    std::unique_ptr<LaserPointerHandler> laserPointer;

    /**
     * For keeping old text changes to undo!
     */
    Text* oldtext;

    bool visible = false;
    bool selected = false;

    xoj::view::Mask buffer;
    mutable std::mutex drawingMutex;
    uint64_t bufferGeneration = 0;
    bool bufferFullDirty = true;
    Range bufferDirtyRange;
    struct PageTextureCache {
        uint64_t syncedGeneration = 0;
        double zoom = 0.0;
        int dpiScale = 0;
        int imgW = 0;
        int imgH = 0;
        int tileDevSize = 0;
        std::vector<xoj::util::GObjectSPtr<GdkTexture>> tiles;

        void reset() {
            syncedGeneration = 0;
            zoom = 0.0;
            dpiScale = 0;
            imgW = 0;
            imgH = 0;
            tileDevSize = 0;
            tiles.clear();
        }
    } textureCache;

    bool inEraser = false;
    bool startEditingOnButtonRelease = false;
    bool inLatex = false;
    bool inLatexDoubleClick = false;

    /**
     * Vertical Space
     */
    std::unique_ptr<VerticalToolHandler> verticalSpace;

    /**
     * Search handling
     */
    std::unique_ptr<SearchControl> search;

    std::mutex repaintRectMutex;
    std::vector<xoj::util::Rectangle<double>> rerenderRects;
    bool rerenderComplete = false;
    bool sizeChanged = false;
    double requestedZoom = 1.0;
    int requestedDpiScale = 1;
    bool rerenderTargetScheduled = false;
    std::optional<std::uint64_t> pendingPreloadGeneration;

    xoj::util::Point<int> gridCoordinates;  ///< Coordinates in the layout grid


    DeviceId currentSequenceDeviceId;
    std::optional<xoj::util::Rectangle<double>> hoverBounds;
    struct HoverSampleCache {
        double x = 0.0;
        double y = 0.0;
        double zoom = 0.0;
        ToolType toolType = TOOL_NONE;
        EraserType eraserType = ERASER_TYPE_NONE;
        bool controlDown = false;
        bool hasTextEditor = false;
        bool hasSelection = false;
        bool hasSequence = false;
        size_t pdfPageNr = npos;
    };
    std::optional<HoverSampleCache> lastHoverSample;

    std::vector<PdfLinkHit> pdfLinkCache;
    size_t pdfLinkCachePage = static_cast<size_t>(-1);
    bool pdfLinkCacheValid = false;
    bool pdfLinkHovered = false;
    /// The hovered PDF link's area (page coordinates), highlighted on the page
    std::optional<xoj::util::Rectangle<double>> pdfLinkHoverRect;
    void setPdfLinkHoverRect(std::optional<xoj::util::Rectangle<double>> rect);
    /// A press that may follow a PDF link on release: a click (no drag, no scroll) with a link-friendly tool, or a
    /// Ctrl+click with any tool (then the press is consumed and no stroke is started).
    struct PdfLinkPress {
        PdfLinkHit link;
        double x, y;              ///< press position (widget-relative to this page)
        double scrollX, scrollY;  ///< scroll position at the press: the Hand tool pans without moving the pointer
        bool consumed;
    };
    std::optional<PdfLinkPress> pdfLinkPress;
    bool hoverPdfText = false;
    std::shared_ptr<XojPdfPage> hitTestPage;
    std::optional<size_t> hitTestPageNumber;

    bool smartSelectActive = false;
    SmartSelectState smartSelectState = SmartSelectState::Undecided;
    double smartSelectStartX = 0;
    double smartSelectStartY = 0;
    bool smartSelectShift = false;
    bool smartSelectAlt = false;


    friend class RenderJob;
    friend class InputHandler;
    friend class BaseSelectObject;
    friend class SelectObject;
    friend class PlayObject;
    friend class PdfFloatingToolbox;

    /**
     * The Link Editor
     */
    std::unique_ptr<LinkHandler> linkHandler;
};
