#include "LayoutMapper.h"

#include <algorithm>  // for max, clamp, min
#include <map>        // for __alloc_traits<>::value_type

#include "control/settings/Settings.h"  // for Settings
#include "util/safe_casts.h"            // for as_signed, as_unsigned

constexpr auto calc_default_grid_pos = [](size_t page_nr, GridPosition grid_size,
                                          LayoutSettings::Orientation orientation) {
    return orientation == LayoutSettings::Orientation::Vertical ?
                   GridPosition{page_nr / grid_size.row, page_nr % grid_size.row} :
                   GridPosition{page_nr % grid_size.col, page_nr / grid_size.col};
};

constexpr auto map1 = [](LayoutSettings const& data, size_t page_nr) {
    GridPosition grid_pos{};
    auto new_nr = page_nr + static_cast<size_t>(data.offset);
    if (data.showPairedPages) {
        auto grid_size = GridPosition{data.cols / 2, data.rows};
        grid_pos = calc_default_grid_pos(new_nr / 2, grid_size, data.orientation);
        (grid_pos.col *= 2) += (new_nr % 2);
    } else {
        grid_pos = calc_default_grid_pos(new_nr, {data.cols, data.rows}, data.orientation);
    }
    decltype(grid_pos) grid_pos2 = {
            (data.horizontalDir == LayoutSettings::HorizontalDirection::RightToLeft ? data.cols - 1 - grid_pos.col :
                                                                                      grid_pos.col),
            (data.verticalDir == LayoutSettings::VerticalDirection::BottomToTop ? data.rows - 1 - grid_pos.row :
                                                                                  grid_pos.row)};
    return grid_pos2;
};

constexpr auto map2 = [](LayoutSettings const& data, GridPosition pos) -> std::optional<size_t> {
    auto isRightToLeft = [&]() { return data.horizontalDir == LayoutSettings::RightToLeft; };
    auto isBottomToTop = [&]() { return data.verticalDir == LayoutSettings::BottomToTop; };
    auto isVertical = [&]() { return data.orientation == LayoutSettings::Vertical; };

    if (isRightToLeft()) {  // reverse x
        pos.col = data.cols - 1 - pos.col;
    }
    if (isBottomToTop()) {  // reverse y
        pos.row = data.rows - 1 - pos.row;
    }
    size_t res{};
    if (isVertical()) {
        if (data.showPairedPages) {
            res = ((pos.row + data.rows * (pos.col / 2)) * 2) + pos.col % 2;
        } else {
            res = pos.row + data.rows * pos.col;
        }
    } else {  // Horizontal
        res = pos.col + data.cols * pos.row;
    }
    res -= data.offset;
    if (res >= data.actualPages) {
        return {};
    }
    return res;
};

// Testers

constexpr LayoutSettings my_data0{1, 91, 92, 1};
constexpr LayoutSettings my_data1{91, 1, 90, 1};
constexpr LayoutSettings my_data2{
        6, 6, 35, 1, true, LayoutSettings::Vertical, LayoutSettings::RightToLeft, LayoutSettings::BottomToTop};
constexpr GridPosition test_pos0{0, 3};
constexpr GridPosition test_pos1{3, 0};
constexpr GridPosition test_pos2{3, 3};

static_assert(map1(my_data0, *map2(my_data0, test_pos0)) == test_pos0);
static_assert(map1(my_data1, *map2(my_data1, test_pos1)) == test_pos1);
static_assert(map1(my_data2, *map2(my_data2, test_pos2)) == test_pos2);

template <typename T>
constexpr auto hash(T&& data_, GridPosition const& pos) {
    return pos.col + pos.row * data_.cols;
}


/**
 * calculate
 *
 * Set mapper to LayoutType with number of pages and of fixed rows or columns
 * @param data the data to be configured
 * @param numRows Number of rows ( used if useRows )
 * @param numCols  Number of columns ( used if !useRows )
 * @param useRows  use pages/rows to recalculate cols else recalculate rows
 * @param firstPageOffset  Pages to offset - usually one or zero in order to pair up properly
 */

void calculate(LayoutSettings& data, size_t numRows, size_t numCols, bool useRows, uint32_t firstPageOffset) {
    if (data.actualPages == 0) {
        // Happens in the early startup... It should rather not happen at all
        data.rows = 1;
        data.cols = 1;
        data.offset = 0;
        return;
    }
    if (useRows) {
        data.rows = std::clamp<size_t>(numRows, 1UL, data.actualPages);

        // using  + ( rows-1) to round up (int)pages/rows
        data.cols = std::max<size_t>(1UL, (data.actualPages + firstPageOffset + (data.rows - 1)) / data.rows);
        if (data.showPairedPages) {
            data.cols += data.cols % 2;  // make even
        }
    } else {
        data.cols = std::clamp<size_t>(numCols, 1UL, data.actualPages);
        if (data.showPairedPages) {
            data.cols += data.cols % 2;  // make even
        }
        data.rows = std::max<size_t>(1UL, (data.actualPages + firstPageOffset + (data.cols - 1)) / data.cols);
    }


    if (data.orientation == LayoutSettings::Vertical) {
        // Vertical Layout
        if (data.showPairedPages) {
            data.offset = firstPageOffset % static_cast<uint32_t>(2 * data.rows);
        } else {
            data.offset = firstPageOffset % static_cast<uint32_t>(data.rows);
        }
    } else {
        // Horizontal Layout
        data.offset = firstPageOffset % static_cast<uint32_t>(data.cols);
    }
}

void LayoutMapper::configureFromSettings(size_t numPages, Settings* settings, size_t activePage) {
    LayoutSettings data;
    // get from user settings:
    data.actualPages = numPages;
    data.presentationMode = settings->isPresentationMode();

    if (data.presentationMode) {
        data.cols = 1;
        data.rows = 1;
        data.offset = 0;
        data.showPairedPages = false;
        data.orientation = LayoutSettings::Vertical;
        data.horizontalDir = LayoutSettings::LeftToRight;
        data.verticalDir = LayoutSettings::TopToBottom;
        data.activePage = numPages > 0 ? std::min(activePage, numPages - 1) : 0;
    } else {
        data.showPairedPages = settings->isShowPairedPages();
        auto const& pairsOffset = data.showPairedPages ? static_cast<uint32_t>(settings->getPairsOffset()) : 0U;

        auto const& fixRows = settings->isViewFixedRows();
        auto const& numCols = size_t(settings->getViewColumns());
        auto const& numRows = size_t(settings->getViewRows());

        // assemble bitflags for LayoutType
        data.orientation = settings->getViewLayoutVert() ? LayoutSettings::Vertical : LayoutSettings::Horizontal;
        data.horizontalDir = settings->getViewLayoutR2L() ? LayoutSettings::RightToLeft : LayoutSettings::LeftToRight;
        data.verticalDir = settings->getViewLayoutB2T() ? LayoutSettings::BottomToTop : LayoutSettings::TopToBottom;
        data.activePage = 0;

        calculate(data, numRows, numCols, fixRows, pairsOffset);
    }

    if (data == data_) {
        return;
    }
    data_ = data;
    precalculateMappers();
}

bool LayoutMapper::setActivePage(size_t activePage) {
    if (!data_.presentationMode) {
        return false;
    }
    const size_t clamped = data_.actualPages > 0 ? std::min(activePage, data_.actualPages - 1) : 0;
    if (data_.activePage == clamped) {
        return false;
    }
    data_.activePage = clamped;
    precalculateMappers();
    return true;
}

void LayoutMapper::precalculateMappers() {
    this->pageToRaster.clear();
    this->rasterToPage.clear();
    if (data_.presentationMode) {
        this->rasterToPage.resize(1, size_t(-1));
        if (data_.actualPages > 0) {
            this->rasterToPage[0] = data_.activePage;
        }
        return;
    }
    this->pageToRaster.resize(data_.actualPages);
    this->rasterToPage.resize(data_.rows * data_.cols, size_t(-1));

    for (size_t i = 0; i != data_.actualPages; ++i) {
        auto&& val = map1(data_, i);
        this->pageToRaster[i] = val;
        this->rasterToPage[hash(data_, val)] = i;
    }
}

auto LayoutMapper::getColumns() const -> size_t { return data_.cols; }

auto LayoutMapper::getRows() const -> size_t { return data_.rows; }

auto LayoutMapper::isPairedPages() const -> bool { return data_.showPairedPages; }

auto LayoutMapper::isPresentationMode() const -> bool { return data_.presentationMode; }

auto LayoutMapper::getActivePage() const -> std::optional<size_t> {
    if (!data_.presentationMode || data_.actualPages == 0) {
        return std::nullopt;
    }
    return data_.activePage;
}

auto LayoutMapper::at(size_t page) const -> std::optional<GridPosition> {
    if (data_.presentationMode) {
        if (data_.actualPages > 0 && page == data_.activePage) {
            return GridPosition{0, 0};
        }
        return std::nullopt;
    }
    if (page >= pageToRaster.size()) {
        return std::nullopt;
    }
    return pageToRaster[page];
}

auto LayoutMapper::at(GridPosition const& rasterXY) const -> std::optional<size_t> {
    if (rasterXY.col >= data_.cols || rasterXY.row >= data_.rows) {
        return std::nullopt;
    }
    auto index = hash(data_, rasterXY);
    if (index >= rasterToPage.size()) {
        return std::nullopt;
    }
    auto val = rasterToPage[index];
    return val >= data_.actualPages ? std::nullopt : std::optional<size_t>(val);
}

auto LayoutMapper::getRelativePage(size_t referencePageNumber, int columnOffset, int rowOffset) const
        -> std::optional<size_t> {
    if (referencePageNumber >= data_.actualPages) {
        return std::nullopt;
    }
    if (data_.presentationMode) {
        if (columnOffset != 0) {
            return std::nullopt;
        }
        const auto target = as_signed(referencePageNumber) + rowOffset;
        if (target < 0 || target >= as_signed(data_.actualPages)) {
            return std::nullopt;
        }
        return as_unsigned(target);
    }
    auto pos = at(referencePageNumber);
    if (!pos) {
        return std::nullopt;
    }
    const auto targetCol = as_signed(pos->col) + columnOffset;
    const auto targetRow = as_signed(pos->row) + rowOffset;
    if (targetCol < 0 || targetRow < 0) {
        return std::nullopt;
    }
    return at(GridPosition{as_unsigned(targetCol), as_unsigned(targetRow)});
}
