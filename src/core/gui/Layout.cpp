#include "Layout.h"

#include <algorithm>    // for max, lower_bound, transform
#include <cmath>        // for abs
#include <iterator>     // for begin, end, distance
#include <numeric>      // for accumulate
#include <optional>     // for optional
#include <type_traits>  // for make_signed_t, remove_referen...
#include <utility>      // for exchange, move

#include <glib-object.h>  // for G_CALLBACK, g_signal_connect

#include "control/Control.h"            // for Control
#include "control/zoom/ZoomControl.h"   // for ZoomControl
#include "control/settings/Settings.h"  // for Settings
#include "gui/LayoutMapper.h"           // for LayoutMapper, GridPosition
#include "gui/PageView.h"               // for XojPageView
#include "gui/scroll/ScrollHandling.h"  // for ScrollHandling
#include "gui/widgets/XournalWidget.h"  // for gtk_xournal_repaint
#include "model/Document.h"             // for Document
#include "util/Range.h"                 // for Range
#include "util/Rectangle.h"             // for Rectangle
#include "util/Util.h"                  // for npos
#include "util/safe_casts.h"            // for strict_cast, as_signed, as_si...

#include "XournalView.h"  // for XournalView

/**
 * Padding outside the pages, including shadow
 */
constexpr auto const XOURNAL_PADDING = 10;

/**
 * Allowance for shadow between page pairs in paired page mode
 */
constexpr auto const XOURNAL_ROOM_FOR_SHADOW = 3;

/**
 * Padding between the pages
 */
constexpr auto const XOURNAL_PADDING_BETWEEN = 15;


Layout::Layout(XournalView* view, ScrollHandling* scrollHandling): view(view), scrollHandling(scrollHandling) {
    g_signal_connect(scrollHandling->getHorizontal(), "value-changed",
                     xoj::util::wrap_for_g_callback_v<horizontalScrollChanged>, this);
    g_signal_connect(scrollHandling->getVertical(), "value-changed",
                     xoj::util::wrap_for_g_callback_v<verticalScrollChanged>, this);
    /*
     * The visible area also changes when the page size (widget allocation) or the bounds (zoom, layout) of the
     * adjustments change without the scroll value changing (e.g. the first allocation of the canvas, resizing the
     * window, zooming while scrolled to the top-left corner). In GTK4 nothing else triggers updateVisibility() in that
     * case, so pages actually shown on screen stayed flagged invisible: in-progress strokes, shapes, the laser pointer,
     * etc. were not drawn at all until the stroke was finished, because their overlay mask is clipped to
     * XojPageView::getVisiblePart(), which is empty for "invisible" pages.
     */
    g_signal_connect(scrollHandling->getHorizontal(), "changed", xoj::util::wrap_for_g_callback_v<boundsChanged>, this);
    g_signal_connect(scrollHandling->getVertical(), "changed", xoj::util::wrap_for_g_callback_v<boundsChanged>, this);
}

static inline void afterMove(Layout* layout, GtkWidget* w) {
    layout->updateVisibility();
    gtk_widget_queue_draw(w);
}

Layout::DelayUpdateGuard::DelayUpdateGuard(Layout& layout, bool fullRepaint): layout(layout) {
    ++this->layout.delayDepth;
    if (fullRepaint) {
        this->layout.deferredFullRepaint = true;
    }
}

Layout::DelayUpdateGuard::~DelayUpdateGuard() {
    xoj_assert(this->layout.delayDepth > 0);
    if (--this->layout.delayDepth == 0) {
        const bool needsUpdate = std::exchange(this->layout.deferredUpdate, false);
        const bool needsFullRepaint = std::exchange(this->layout.deferredFullRepaint, false);
        if (needsFullRepaint) {
            if (needsUpdate) {
                this->layout.updateVisibility();
            }
            gtk_xournal_repaint(this->layout.view->getWidget());
        } else if (needsUpdate) {
            afterMove(&this->layout, this->layout.view->getWidget());
        }
    }
}

void Layout::horizontalScrollChanged(GtkAdjustment*, Layout* layout) {
    if (layout->delayDepth == 0) {
        afterMove(layout, layout->view->getWidget());
    } else {
        layout->deferredUpdate = true;
    }
}

void Layout::boundsChanged(GtkAdjustment*, Layout* layout) {
    // Same refresh as after a scroll, but without maybeAddLastPage(): a mere resize/zoom/relayout (which also emits
    // "changed", possibly from within a page insertion) must not append pages. That is only done when the user scrolls.
    if (layout->delayDepth == 0) {
        afterMove(layout, layout->view->getWidget());
    } else {
        layout->deferredUpdate = true;
    }
}

void Layout::verticalScrollChanged(GtkAdjustment*, Layout* layout) {
    layout->maybeAddLastPage(layout);
    if (layout->delayDepth == 0) {
        afterMove(layout, layout->view->getWidget());
    } else {
        layout->deferredUpdate = true;
    }
}

void Layout::maybeAddLastPage(Layout* layout) {
    auto* control = this->view->getControl();
    auto* settings = control->getSettings();
    if (settings->getEmptyLastPageAppend() == EmptyLastPageAppendType::OnScrollToEndOfLastPage) {
        // If the layout is 5px away from the end of the last page
        if (std::abs((layout->getTotalPixelHeight() - layout->getVisibleRect().y) - layout->getVisibleRect().height) <
            5) {
            auto* doc = control->getDocument();
            doc->lock_shared();
            auto pdfPageCount = doc->getPdfPageCount();
            auto lastPage = doc->getPageCount() - 1;
            doc->unlock_shared();
            if (pdfPageCount == 0) {
                auto currentPage = control->getCurrentPageNo();
                if (currentPage == lastPage) {
                    control->insertNewPage(currentPage + 1, true);
                }
            }
        }
    }
}

/**
 * Iteratable view that computes the pixel coordinates of the delimitation between columns (makeHorizontal) or rows
 * (makeVertical) in the layout from the PreCalculated zoom-agnostic data
 *
 * The value returned by a given iterator is the pixel coordinate AFTER the corresponding column/row.
 */
struct Layout::PixelCounter {
    static PixelCounter makeVertical(const PreCalculated& pc, double zoom) {
        return {pc.stretchableVerticalPixelsAfterRow, pc.paddingTop + pc.verticalCenteringPadding, zoom};
    }
    static PixelCounter makeHorizontal(const PreCalculated& pc, double zoom) {
        return {pc.stretchableHorizontalPixelsAfterColumn, pc.paddingLeft + pc.horizontalCenteringPadding, zoom};
    }

    static_assert(std::is_same<decltype(PreCalculated::stretchableHorizontalPixelsAfterColumn),
                               decltype(PreCalculated::stretchableVerticalPixelsAfterRow)>());
    using base_container = decltype(PreCalculated::stretchableHorizontalPixelsAfterColumn);
    using base_iterator = base_container::const_iterator;

private:
    PixelCounter(const base_container& c, int padding, double zoom):
            b(c.begin()), e(c.end()), padding(padding), zoom(zoom) {}

    base_iterator b;
    base_iterator e;
    int padding;
    double zoom;

public:
    struct iterator {
        iterator() = default;
        iterator(const iterator& o) = default;
        iterator(iterator&& o) = default;
        iterator& operator=(const iterator& o) = default;
        iterator& operator=(iterator&& o) = default;

        using difference_type = base_iterator::difference_type;
        using iterator_category = std::random_access_iterator_tag;
        using value_type = double;
        using reference = double;
        using pointer = void;

        iterator(base_iterator base, const PixelCounter* parent): it(base), parent(parent) {}


        /**
         * This is the only function with non-trivial content of this iterator class. Computes the pixel position based
         * on the precalculated zoom-agnostic data
         */
        value_type operator*() const {
            return *it * parent->zoom + parent->padding +
                   XOURNAL_PADDING_BETWEEN * static_cast<double>(std::distance(parent->b, it)) +
                   .5 * XOURNAL_PADDING_BETWEEN;
        }

        // input iterator
        bool operator==(const iterator& o) const { return it == o.it; }
        bool operator!=(const iterator& o) const { return it != o.it; }
        iterator& operator++() {
            ++it;
            return *this;
        }

        // forward iterator
        iterator operator++(int) {
            auto c = *this;
            this->operator++();
            return c;
        }

        // bidirectional operator
        iterator& operator--() {
            --it;
            return *this;
        }
        iterator operator--(int) {
            auto c = *this;
            this->operator--();
            return c;
        }

        // random access iterator
        iterator& operator+=(difference_type n) {
            it += n;
            return *this;
        }
        iterator operator+(difference_type n) const { return iterator(it + n, parent); }
        friend iterator operator+(iterator::difference_type n, const iterator& self) { return self + n; }
        iterator& operator-=(difference_type n) {
            it -= n;
            return *this;
        }
        iterator operator-(difference_type n) const { return iterator(it - n, parent); }
        difference_type operator-(const iterator& o) const { return it - o.it; }
        value_type operator[](difference_type n) const { return *(*this + n); }
        bool operator<(const iterator& o) const { return it < o.it; }
        bool operator<=(const iterator& o) const { return it <= o.it; }
        bool operator>(const iterator& o) const { return it > o.it; }
        bool operator>=(const iterator& o) const { return it >= o.it; }

    private:
        base_iterator it;
        const PixelCounter* parent;
    };
    iterator begin() const { return iterator(b, this); }
    iterator end() const { return iterator(e, this); }
};

void Layout::forEachEntriesIntersectingRange(
        const Range& rg, std::function<void(size_t, const Range&, xoj::util::Point<int>)> fun) const {
    if (rg.empty()) {
        return;
    }
    xoj_assert(rg.isValid());
    const double zoom = this->view->getZoom();

    std::lock_guard g{pc.m};
    auto verticalPixels = PixelCounter::makeVertical(this->pc, zoom);
    auto horizontalPixels = PixelCounter::makeHorizontal(this->pc, zoom);

    // Use binary search to find the possibly visible slots
    auto xEnd = [&]() {
        // To get an actual "end", take the next one
        auto it = std::upper_bound(horizontalPixels.begin(), horizontalPixels.end(), rg.maxX);
        return it == horizontalPixels.end() ? horizontalPixels.end() : std::next(it);
    }();
    auto xBegin = std::lower_bound(horizontalPixels.begin(), xEnd, rg.minX);

    auto yEnd = [&]() {
        // To get an actual "end", take the next one
        auto it = std::upper_bound(verticalPixels.begin(), verticalPixels.end(), rg.maxY);
        return it == verticalPixels.end() ? verticalPixels.end() : std::next(it);
    }();
    auto yBegin = std::lower_bound(verticalPixels.begin(), yEnd, rg.minY);

    for (auto col = as_unsigned(std::distance(horizontalPixels.begin(), xBegin)),
              endCol = as_unsigned(std::distance(horizontalPixels.begin(), xEnd));
         col != endCol; col++) {
        for (auto row = as_unsigned(std::distance(verticalPixels.begin(), yBegin)),
                  endRow = as_unsigned(std::distance(verticalPixels.begin(), yEnd));
             row != endRow; row++) {
            auto optionalPage = pc.mapper.at({as_unsigned(col), as_unsigned(row)});
            if (optionalPage) {
                auto pos = this->getPixelCoordinatesOfEntryUnsafe(optionalPage.value());
                auto& pageView = this->view->getViewPages()[optionalPage.value()];
                double w = pageView->getWidth();
                double h = pageView->getHeight();
                Range pageRg(pos.x, pos.y, pos.x + w * zoom, pos.y + h * zoom);
                if (auto intersection = pageRg.intersect(rg); !intersection.empty()) {
                    fun(optionalPage.value(), intersection, pos);
                }
            }
        }
    }
}

void Layout::updateVisibility() {
    auto visibleRg = Range(getVisibleRect());
    xoj::util::Point<int> center(round_cast<int>(.5 * (visibleRg.minX + visibleRg.maxX)),
                                 round_cast<int>(.5 * (visibleRg.minY + visibleRg.maxY)));

    // Data to select page based on visibility
    std::optional<size_t> mostPageNr;
    double mostPagePercent = 0;

    std::vector<size_t> visiblePages;
    forEachEntriesIntersectingRange(visibleRg, [&](size_t index, const Range& intersection, xoj::util::Point<int> pos) {
        auto& pageView = this->view->getViewPages()[index];
        pageView->setIsVisible(true);
        visiblePages.emplace_back(index);

        // Set the selected page
        double percent =
                intersection.getWidth() * intersection.getHeight() / (visibleRg.getWidth() * visibleRg.getHeight());

        if (percent > mostPagePercent) {
            mostPageNr = index;
            mostPagePercent = percent;
        }
    });

    std::sort(visiblePages.begin(), visiblePages.end());
    xoj_assert(std::is_sorted(this->previouslyVisiblePages.begin(), this->previouslyVisiblePages.end()));

    auto it = visiblePages.begin();
    for (auto&& s: this->previouslyVisiblePages) {
        xoj_assert(s < this->view->getViewPages().size());
        while (it != visiblePages.end() && *it < s) {
            it++;
        }
        if (it == visiblePages.end() || *it != s) {
            // This page is no longer visible
            this->view->getViewPages()[s]->setIsVisible(false);
        }
    }
    this->previouslyVisiblePages = std::move(visiblePages);
    if (mostPageNr) {
        this->view->getControl()->firePageSelected(*mostPageNr);
    }

    // Keep preload work behind the current scroll burst, including movement within one page where
    // firePageSelected() is intentionally suppressed.
    this->view->scrollChanged();
}

auto Layout::getVisiblePages() const -> std::vector<size_t> {
    // We make a copy in case previouslyVisiblePages's iterators get invalidated. The vector is typically very small.
    return previouslyVisiblePages;
}

auto Layout::getVisibleRect() -> xoj::util::Rectangle<double> {
    return xoj::util::Rectangle<double>(gtk_adjustment_get_value(scrollHandling->getHorizontal()),
                                        gtk_adjustment_get_value(scrollHandling->getVertical()),
                                        gtk_adjustment_get_page_size(scrollHandling->getHorizontal()),
                                        gtk_adjustment_get_page_size(scrollHandling->getVertical()));
}

void Layout::computePrecalculated(std::optional<size_t> activePageOverride) {
    std::lock_guard g{pc.m};
    auto len = view->getViewPages().size();
    const size_t currentPage = activePageOverride.value_or(view->getCurrentPage());
    const size_t activePage = (currentPage != npos && currentPage < len) ? currentPage : 0;
    pc.mapper.configureFromSettings(len, view->getControl()->getSettings(), activePage);
    auto colCount = pc.mapper.getColumns();
    auto rowCount = pc.mapper.getRows();

    pc.widthCols.assign(colCount, 0);
    pc.heightRows.assign(rowCount, 0);

    // When we add/remove a page, the indices in previouslyVisiblePages are invalidated
    previouslyVisiblePages.clear();

    for (size_t pageIdx{}; pageIdx < len; ++pageIdx) {
        auto& v = view->viewPages[pageIdx];
        if (auto const raster_p = pc.mapper.at(pageIdx)) {
            auto const& c = raster_p->col;
            auto const& r = raster_p->row;
            pc.widthCols[c] = std::max(pc.widthCols[c], v->getWidth());
            pc.heightRows[r] = std::max(pc.heightRows[r], v->getHeight());
            v->setGridCoordinates({strict_cast<int>(c), strict_cast<int>(r)});
        } else {
            v->setGridCoordinates({-1, -1});
        }
        if (v->isVisible()) {
            // The page may no longer be visible after the relayout. That will be handled in updateVisibility() later
            previouslyVisiblePages.emplace_back(pageIdx);
        }
    }

    pc.stretchableHorizontalPixelsAfterColumn.clear();
    pc.stretchableHorizontalPixelsAfterColumn.reserve(colCount);
    pc.stretchableVerticalPixelsAfterRow.clear();
    pc.stretchableVerticalPixelsAfterRow.reserve(rowCount);

    std::partial_sum(pc.widthCols.begin(), pc.widthCols.end(),
                     std::back_inserter(pc.stretchableHorizontalPixelsAfterColumn));
    std::partial_sum(pc.heightRows.begin(), pc.heightRows.end(),
                     std::back_inserter(pc.stretchableVerticalPixelsAfterRow));

    auto* settings = view->getControl()->getSettings();
    const bool presentation = pc.mapper.isPresentationMode();
    pc.paddingTop = XOURNAL_PADDING;
    pc.paddingBottom = XOURNAL_PADDING;
    if (!presentation && settings->getUnlimitedScrolling()) {
        pc.paddingTop += round_cast<int>(gtk_adjustment_get_page_size(scrollHandling->getVertical()));
        pc.paddingBottom = pc.paddingTop;
    } else if (!presentation && settings->getAddVerticalSpace()) {
        pc.paddingTop += settings->getAddVerticalSpaceAmountAbove();
        pc.paddingBottom += settings->getAddVerticalSpaceAmountBelow();
    }

    pc.paddingLeft = XOURNAL_PADDING + leftInset;
    // Reserve the floating palette's strip on both sides so the pages sit exactly centered in the window
    pc.paddingRight = XOURNAL_PADDING + leftInset;
    if (!presentation && settings->getUnlimitedScrolling()) {
        pc.paddingLeft += round_cast<int>(gtk_adjustment_get_page_size(scrollHandling->getHorizontal()));
        pc.paddingRight = pc.paddingLeft;
    } else if (!presentation && settings->getAddHorizontalSpace()) {
        pc.paddingLeft += settings->getAddHorizontalSpaceAmountLeft();
        pc.paddingRight += settings->getAddHorizontalSpaceAmountRight();
    }

    recomputeCenteringPaddingUnsafe(gtk_widget_get_allocated_width(view->getWidget()),
                                    gtk_widget_get_allocated_height(view->getWidget()));
}

void Layout::recomputeCenteringPaddingUnsafe(int allocWidth, int allocHeight) {
    if (int w = getMinimalPixelWidthUnsafe(); w < allocWidth) {
        // We have more space than needed: add padding to center the content. Both paddings reserve the floating
        // palette's strip (leftInset), so the pages are centered in the whole window.
        pc.horizontalCenteringPadding = (allocWidth - w) / 2;
    } else {
        pc.horizontalCenteringPadding = 0;
    }

    if (int h = getMinimalPixelHeightUnsafe(); h < allocHeight) {
        // We have more space than needed: add padding to center the content
        pc.verticalCenteringPadding = (allocHeight - h) / 2;
    } else {
        pc.verticalCenteringPadding = 0;
    }
}

void Layout::recomputeCenteringPadding(int allocWidth, int allocHeight) {
    DelayUpdateGuard guard(*this);
    if (allocWidth == -1 || allocHeight == -1) {
        allocWidth = round_cast<int>(gtk_adjustment_get_page_size(scrollHandling->getHorizontal()));
        allocHeight = round_cast<int>(gtk_adjustment_get_page_size(scrollHandling->getVertical()));
    }
    std::unique_lock g{pc.m};
    recomputeCenteringPaddingUnsafe(allocWidth, allocHeight);
    auto width = getTotalPixelWidthUnsafe();
    auto height = getTotalPixelHeightUnsafe();
    g.unlock();
    gtk_adjustment_set_upper(scrollHandling->getHorizontal(), width);
    gtk_adjustment_set_upper(scrollHandling->getVertical(), height);
}

void Layout::setLeftInset(int px) {
    if (px == leftInset) {
        return;
    }
    leftInset = px;
    recalculate();
    // The fit-width zoom reserves the inset: it must follow the floating palette showing/hiding
    view->getControl()->getZoomControl()->updateZoomFitValue();
}

void Layout::recalculate() {
    DelayUpdateGuard guard(*this, /*fullRepaint=*/true);
    computePrecalculated();
    this->deferredUpdate = true;
    gtk_adjustment_set_upper(scrollHandling->getHorizontal(), getTotalPixelWidth());
    gtk_adjustment_set_upper(scrollHandling->getVertical(), getTotalPixelHeight());
}

bool Layout::isPresentationMode() const {
    std::lock_guard g{pc.m};
    return pc.mapper.isPresentationMode();
}

std::optional<size_t> Layout::getPresentedPage() const {
    std::lock_guard g{pc.m};
    return pc.mapper.getActivePage();
}

void Layout::setPresentedPage(size_t page) {
    {
        std::lock_guard g{pc.m};
        if (!pc.mapper.isPresentationMode() || pc.mapper.getActivePage() == page) {
            return;
        }
    }
    DelayUpdateGuard guard(*this, /*fullRepaint=*/true);
    computePrecalculated(page);
    this->deferredUpdate = true;
    gtk_adjustment_set_upper(scrollHandling->getHorizontal(), getTotalPixelWidth());
    gtk_adjustment_set_upper(scrollHandling->getVertical(), getTotalPixelHeight());
}

auto Layout::getFixedPaddingBeforePoint(const xoj::util::Point<double>& ref) const -> xoj::util::Point<int> {
    std::lock_guard g{pc.m};
    auto pos = getGridPositionAtUnsafe(ref);
    int paddingY = strict_cast<int>(pos.row) * XOURNAL_PADDING_BETWEEN + pc.paddingTop;
    int paddingX =
            [&](int col) {
                if (!pc.mapper.isPairedPages()) {
                    // No page pairing or we haven't rendered enough pages in the row for page pairing to have an effect
                    return col * XOURNAL_PADDING_BETWEEN;
                } else {
                    auto columnPadding = XOURNAL_PADDING_BETWEEN + col * XOURNAL_PADDING_BETWEEN;
                    if (col % 2 == 0) {
                        return columnPadding - XOURNAL_ROOM_FOR_SHADOW;
                    } else {
                        return columnPadding + XOURNAL_ROOM_FOR_SHADOW;
                    }
                }
            }(strict_cast<int>(pos.col)) +
            pc.paddingLeft;
    return {paddingX, paddingY};
}

auto Layout::getCenteringPadding() const -> xoj::util::Point<int> {
    std::lock_guard g{pc.m};
    return {pc.horizontalCenteringPadding, pc.verticalCenteringPadding};
}

void Layout::scrollRelative(double x, double y) {
    scrollAbs(gtk_adjustment_get_value(scrollHandling->getHorizontal()) + x,
              gtk_adjustment_get_value(scrollHandling->getVertical()) + y);
}

void Layout::scrollAbs(double x, double y) {
    if (isPresentationMode()) {
        return;
    }

    // We delay the update to avoid calling updateVisibility() twice
    DelayUpdateGuard guard(*this);
    gtk_adjustment_set_value(scrollHandling->getHorizontal(), x);
    gtk_adjustment_set_value(scrollHandling->getVertical(), y);
}

void Layout::ensureRectIsVisible(int x, int y, int width, int height) {
    // We delay the update to avoid calling updateVisibility() twice
    DelayUpdateGuard guard(*this);
    gtk_adjustment_clamp_page(scrollHandling->getHorizontal(), x - 5, x + width + 10);
    gtk_adjustment_clamp_page(scrollHandling->getVertical(), y - 5, y + height + 10);
}

void Layout::centerRectInView(int x, int y, int width, int height) {
    // We delay the update to avoid calling updateVisibility() twice. Values are clamped by the adjustments.
    DelayUpdateGuard guard(*this);
    auto* hadj = scrollHandling->getHorizontal();
    auto* vadj = scrollHandling->getVertical();
    gtk_adjustment_set_value(hadj, x + width / 2.0 - gtk_adjustment_get_page_size(hadj) / 2.0);
    gtk_adjustment_set_value(vadj, y + height / 2.0 - gtk_adjustment_get_page_size(vadj) / 2.0);
}

auto Layout::getGridPositionAtUnsafe(const xoj::util::Point<double>& p) const -> GridPosition {
    // We do a binary search to find the grid position
    double zoom = this->view->getZoom();
    auto verticalPixels = PixelCounter::makeVertical(this->pc, zoom);
    auto rit = std::lower_bound(verticalPixels.begin(), verticalPixels.end(), p.y);
    auto const foundRow = strict_cast<size_t>(std::distance(verticalPixels.begin(), rit));

    auto horizontalPixels = PixelCounter::makeHorizontal(this->pc, zoom);
    auto cit = std::lower_bound(horizontalPixels.begin(), horizontalPixels.end(), p.x);
    auto const foundCol = strict_cast<size_t>(std::distance(horizontalPixels.begin(), cit));
    return GridPosition{foundCol, foundRow};
}

auto Layout::getPageViewAt(int x, int y) const -> XojPageView* {
    auto optionalPage = [&]() {
        std::lock_guard g{pc.m};
        return pc.mapper.at(getGridPositionAtUnsafe(xoj::util::Point<double>(x, y)));
    }();

    if (optionalPage && this->view->getViewPages()[*optionalPage]->containsPoint(x, y, false)) {
        return this->view->getViewPages()[*optionalPage].get();
    }

    return nullptr;
}

auto Layout::getPageWithRelativePosition(size_t referencePageNumber, int columnOffset, int rowOffset) const
        -> std::optional<size_t> {
    std::lock_guard g{pc.m};
    return pc.mapper.getRelativePage(referencePageNumber, columnOffset, rowOffset);
}

auto Layout::getTotalPixelHeight() const -> int {
    std::lock_guard g{pc.m};
    return getTotalPixelHeightUnsafe();
}

auto Layout::getTotalPixelHeightUnsafe() const -> int {
    return getMinimalPixelHeightUnsafe() + 2 * pc.verticalCenteringPadding;
}

auto Layout::getMinimalPixelHeight() const -> int {
    std::lock_guard g{pc.m};
    return getMinimalPixelHeightUnsafe();
}

auto Layout::getMinimalPixelHeightUnsafe() const -> int {
    auto rowCount = pc.mapper.getRows();
    return pc.paddingTop + pc.paddingBottom + strict_cast<int>(rowCount - 1) * XOURNAL_PADDING_BETWEEN +
           ceil_cast<int>(pc.stretchableVerticalPixelsAfterRow.back() * view->getZoom());
}

auto Layout::getTotalPixelWidth() const -> int {
    std::lock_guard g{pc.m};
    return getTotalPixelWidthUnsafe();
}

auto Layout::getTotalPixelWidthUnsafe() const -> int {
    return getMinimalPixelWidthUnsafe() + 2 * pc.horizontalCenteringPadding;
}

auto Layout::getMinimalPixelWidth() const -> int {
    std::lock_guard g{pc.m};
    return getMinimalPixelWidthUnsafe();
}

auto Layout::getMinimalPixelWidthUnsafe() const -> int {
    auto colCount = pc.mapper.getColumns();
    return pc.paddingLeft + pc.paddingRight + strict_cast<int>(colCount - 1) * XOURNAL_PADDING_BETWEEN +
           ceil_cast<int>(pc.stretchableHorizontalPixelsAfterColumn.back() * view->getZoom());
}

auto Layout::getPixelCoordinatesOfEntry(xoj::util::Point<int> gridCoords) const -> xoj::util::Point<int> {
    std::lock_guard g{pc.m};
    return getPixelCoordinatesOfEntryUnsafe(gridCoords);
}

auto Layout::getPixelCoordinatesOfEntry(size_t n) const -> xoj::util::Point<int> {
    std::lock_guard g{pc.m};
    return getPixelCoordinatesOfEntryUnsafe(n);
}

static xoj::util::Point<int> getPixelCoords(const Layout::PreCalculated& pc, const GridPosition& pos, XojPageView& pv) {
    double zoom = pv.getZoom();
    return {floor_cast<int>(((pos.col == 0 ? 0. : pc.stretchableHorizontalPixelsAfterColumn[pos.col - 1]) +
                             .5 * (pc.widthCols[pos.col] - pv.getWidth())) *
                            zoom) +
                    strict_cast<int>(pos.col) * XOURNAL_PADDING_BETWEEN + pc.paddingLeft +
                    pc.horizontalCenteringPadding,
            floor_cast<int>(((pos.row == 0 ? 0. : pc.stretchableVerticalPixelsAfterRow[pos.row - 1]) +
                             .5 * (pc.heightRows[pos.row] - pv.getHeight())) *
                            zoom) +
                    strict_cast<int>(pos.row) * XOURNAL_PADDING_BETWEEN + pc.paddingTop + pc.verticalCenteringPadding};
}

auto Layout::getPixelCoordinatesOfEntryUnsafe(xoj::util::Point<int> gridCoords) const -> xoj::util::Point<int> {
    GridPosition pos{size_t(gridCoords.x), size_t(gridCoords.y)};

    auto optionalPage = pc.mapper.at(pos);
    const auto& pages = this->view->getViewPages();

    if (optionalPage && *optionalPage < pages.size() && pages[*optionalPage]) {
        return getPixelCoords(this->pc, pos, *pages[*optionalPage]);
    } else {
        return {0, 0};
    }
}

auto Layout::getPixelCoordinatesOfEntryUnsafe(size_t n) const -> xoj::util::Point<int> {
    const auto& pages = this->view->getViewPages();
    if (n < pages.size() && pages[n]) {
        if (auto pos = pc.mapper.at(n)) {
            return getPixelCoords(this->pc, *pos, *pages[n]);
        }
    }
    return {0, 0};
}
