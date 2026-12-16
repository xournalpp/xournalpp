#include "PopplerGlibPage.h"

#include <algorithm>  // for max, min
#include <cstdlib>    // for abs, NULL, ptrdiff_t
#include <memory>     // for make_unique
#include <sstream>    // for operator<<, ostringstream, bas...

#include <glib.h>          // for g_free, g_utf8_offset_to_pointer
#include <poppler-page.h>  // for _PopplerRectangle, _PopplerLin...
#include <poppler.h>       // for PopplerRectangle, g_object_ref

#include "pdf/base/XojPdfAction.h"     // for XojPdfAction
#include "pdf/base/XojPdfPage.h"       // for XojPdfRectangle, XojPdfPage::Link
#include "util/Assert.h"               // for xoj_assert
#include "util/GListView.h"            // for GListView, GListView<>::GListV...
#include "util/raii/CLibrariesSPtr.h"  // for adopt
#include "util/raii/CairoWrappers.h"   // for CairoRegionSPtr

#include "PopplerGlibAction.h"  // for PopplerGlibAction
#include "cairo.h"              // for cairo_region_create, cairo_reg...

PopplerGlibPage::PopplerGlibPage(PopplerPage* page, PopplerDocument* parentDoc, std::shared_ptr<std::mutex> mutex,
                                 bool lockAlreadyHeld):
        page(page), document(parentDoc), mutex(mutex ? std::move(mutex) : std::make_shared<std::mutex>()) {
    if (page != nullptr) {
        std::unique_lock<std::mutex> lock;
        if (!lockAlreadyHeld) {
            lock = std::unique_lock<std::mutex>(*this->mutex);
        }
        g_object_ref(page);
    }
}

PopplerGlibPage::PopplerGlibPage(const PopplerGlibPage& other):
        textLayout(other.textLayout),
        linksCache(other.linksCache),
        page(other.page),
        document(other.document),
        mutex(other.mutex) {
    if (page != nullptr) {
        std::lock_guard guard(*mutex);
        g_object_ref(page);
    }
}

PopplerGlibPage::~PopplerGlibPage() {
    if (page) {
        std::lock_guard guard(*mutex);
        g_object_unref(page);
        page = nullptr;
    }
}

PopplerGlibPage& PopplerGlibPage::operator=(const PopplerGlibPage& other) {
    if (&other == this) {
        return *this;
    }
    if (page) {
        std::lock_guard guard(*mutex);
        g_object_unref(page);
        page = nullptr;
    }

    document = other.document;
    mutex = other.mutex;
    textLayout = other.textLayout;
    linksCache = other.linksCache;
    page = other.page;
    if (page != nullptr) {
        std::lock_guard guard(*mutex);
        g_object_ref(page);
    }

    return *this;
}

auto PopplerGlibPage::getWidthUnlocked() const -> double {
    if (page == nullptr) {
        return 0.0;
    }
    double width = 0;
    poppler_page_get_size(const_cast<PopplerPage*>(page), &width, nullptr);

    return width;
}

auto PopplerGlibPage::getHeightUnlocked() const -> double {
    if (page == nullptr) {
        return 0.0;
    }
    double height = 0;
    poppler_page_get_size(const_cast<PopplerPage*>(page), nullptr, &height);

    return height;
}

auto PopplerGlibPage::getWidth() const -> double {
    std::lock_guard guard(*mutex);
    return getWidthUnlocked();
}

auto PopplerGlibPage::getHeight() const -> double {
    std::lock_guard guard(*mutex);
    return getHeightUnlocked();
}

void PopplerGlibPage::render(cairo_t* cr) const {
    if (page == nullptr) {
        return;
    }
    std::lock_guard guard(*mutex);
    cairo_save(cr);
    cairo_set_source_rgb(cr, 1., 1., 1.);
    cairo_paint(cr);
    poppler_page_render(page, cr);
    cairo_restore(cr);
}

void PopplerGlibPage::renderForPrinting(cairo_t* cr) const {
    if (page == nullptr) {
        return;
    }
    std::lock_guard guard(*mutex);
    poppler_page_render_for_printing(page, cr);
}

auto PopplerGlibPage::getPageId() const -> int {
    if (page == nullptr) {
        return -1;
    }
    std::lock_guard guard(*mutex);
    return poppler_page_get_index(page);
}

auto PopplerGlibPage::getPageLabel() const -> std::string {
    if (page == nullptr) {
        return "";
    }
    std::lock_guard guard(*mutex);
    gchar* label{poppler_page_get_label(page)};
    std::string cpp_label{label ? label : ""};
    g_free(label);
    return cpp_label;
}

auto PopplerGlibPage::findText(const std::string& text) -> std::vector<XojPdfRectangle> {
    std::vector<XojPdfRectangle> findings;
    if (page == nullptr) {
        return findings;
    }

    std::lock_guard guard(*mutex);
    double height = getHeightUnlocked();
    GList* matches = poppler_page_find_text(page, text.c_str());
    for (auto& rect: GListView<PopplerRectangle>(matches)) {
        findings.emplace_back(rect.x1, height - rect.y2, rect.x2, height - rect.y1);
        poppler_rectangle_free(&rect);
    }
    g_list_free(matches);

    return findings;
}

bool PopplerGlibPage::hasTextAt(double x, double y) {
    if (this->page == nullptr) {
        return false;
    }

    // Pointer motion can query this hundreds of times per second. Poppler's
    // layout is immutable for a page; extract it once, under the render lock.
    // Copies share the cache, and even a page without text is cached.
    std::call_once(textLayout->initialized, [this] {
        std::lock_guard guard(*mutex);
        PopplerRectangle* rectArray = nullptr;
        guint numRects = 0;
        if (poppler_page_get_text_layout(this->page, &rectArray, &numRects) && rectArray && numRects) {
            textLayout->rectangles.assign(rectArray, rectArray + numRects);
        }
        g_free(rectArray);
    });
    return std::any_of(textLayout->rectangles.begin(), textLayout->rectangles.end(),
                       [x, y](const PopplerRectangle& rect) {
                           return std::min(rect.x1, rect.x2) <= x && x <= std::max(rect.x1, rect.x2) &&
                                  std::min(rect.y1, rect.y2) <= y && y <= std::max(rect.y1, rect.y2);
                       });
}

auto getPopplerSelectionStyle(XojPdfPageSelectionStyle style) -> PopplerSelectionStyle {
    switch (style) {
        case XojPdfPageSelectionStyle::Word:
            return POPPLER_SELECTION_WORD;
        case XojPdfPageSelectionStyle::Line:
            return POPPLER_SELECTION_LINE;
        case XojPdfPageSelectionStyle::Linear:
        case XojPdfPageSelectionStyle::Area:
            return POPPLER_SELECTION_GLYPH;
        default:
            xoj_assert_message(false, "unimplemented");
    }
    return POPPLER_SELECTION_GLYPH;
}

auto PopplerGlibPage::selectText(const XojPdfRectangle& rect, XojPdfPageSelectionStyle style) -> std::string {
    if (page == nullptr) {
        return "";
    }
    std::lock_guard guard(*mutex);
    PopplerRectangle pRect = {rect.x1, rect.y1, rect.x2, rect.y2};
    const auto pStyle = getPopplerSelectionStyle(style);
    if (style == XojPdfPageSelectionStyle::Area) {
        PopplerRectangle* rawRectArray = nullptr;
        guint numRects = 0;
        const bool ok = poppler_page_get_text_layout_for_area(this->page, &pRect, &rawRectArray, &numRects);
        std::unique_ptr<PopplerRectangle[], decltype(&g_free)> rectArray(rawRectArray, g_free);
        if (!ok || !rectArray || numRects == 0) {
            return "";
        }
        std::unique_ptr<char, decltype(&g_free)> textBytes(poppler_page_get_text_for_area(page, &pRect), g_free);
        if (!textBytes) {
            return "";
        }

        double y = rectArray[0].y2;
        std::ostringstream ss;
        for (guint i = 0; i < numRects; i++) {
            // do not copy characters whose bounding box has a non-empty intersection with rect
            const auto& r = rectArray[i];
            {
                auto x1 = std::max(rect.x1, r.x1);
                auto y1 = std::max(rect.y1, r.y1);
                auto x2 = std::min(rect.x2, r.x2);
                auto y2 = std::min(rect.y2, r.y2);

                bool inBounds = x2 > x1 && y2 > y1;
                if (!inBounds)
                    continue;
            }

            const auto eps = 1e-5;
            if (std::abs(y - r.y2) > eps) {
                // new line
                ss << '\n';
                y = rectArray[i].y2;
            }

            char* const startPos = g_utf8_offset_to_pointer(textBytes.get(), i);
            char* const endPos = g_utf8_offset_to_pointer(textBytes.get(), i + 1);
            for (long j = 0; j < static_cast<ptrdiff_t>(endPos - startPos); ++j) {
                ss << startPos[j];
            }
        }
        return ss.str();
    } else {
        char* text = poppler_page_get_selected_text(page, pStyle, &pRect);
        if (text) {
            std::string ret(text);
            g_free(text);
            return ret;
        } else {
            return "";
        }
    }
}

auto PopplerGlibPage::selectTextRegionUnlocked(const XojPdfRectangle& rect, XojPdfPageSelectionStyle style)
        -> cairo_region_t* {
    if (page == nullptr) {
        return cairo_region_create();
    }
    PopplerRectangle pRect = {rect.x1, rect.y1, rect.x2, rect.y2};
    const auto pStyle = getPopplerSelectionStyle(style);
    // The computed region is technically wrong for
    // XojPdfPageSelectionStyle::Area, but there is no selection preview with
    // area select.
    cairo_region_t* region = poppler_page_get_selected_region(page, 1.0, pStyle, &pRect);
    return region;
}

auto PopplerGlibPage::selectTextRegion(const XojPdfRectangle& rect, XojPdfPageSelectionStyle style) -> cairo_region_t* {
    std::lock_guard guard(*mutex);
    return selectTextRegionUnlocked(rect, style);
}

namespace {
cairo_rectangle_int_t cairoRectFromDouble(double x1, double y1, double width, double height) {
    return {static_cast<int>(x1), static_cast<int>(y1), static_cast<int>(width), static_cast<int>(height)};
}
}  // namespace

auto PopplerGlibPage::selectTextLines(const XojPdfRectangle& selectRect, XojPdfPageSelectionStyle style)
        -> TextSelection {
    std::vector<XojPdfRectangle> textRects;
    if (page == nullptr) {
        return {xoj::util::CairoRegionSPtr(cairo_region_create(), xoj::util::adopt), textRects};
    }

    std::lock_guard guard(*mutex);

    // The selection rectangle may be "improper" by having x2 <= x1 or y1 <= y2 (e.g., if user
    // selects from right to left or from bottom to top). This is incompatible with cairo, so
    // construct a proper rectangle satisfying x1 <= x2 and y1 <= y2.
    PopplerRectangle rect{std::min(selectRect.x1, selectRect.x2), std::min(selectRect.y1, selectRect.y2),
                          std::max(selectRect.x1, selectRect.x2), std::max(selectRect.y1, selectRect.y2)};

    PopplerRectangle* rawRectArray = nullptr;
    guint numRects = 0;
    if (style == XojPdfPageSelectionStyle::Area) {
        // We always want to select in the "proper" rectangle.
        PopplerRectangle area{rect.x1, rect.y1, rect.x2, rect.y2};
        const bool ok = poppler_page_get_text_layout_for_area(this->page, &area, &rawRectArray, &numRects);
        if (!ok) {
            g_free(rawRectArray);
            rawRectArray = nullptr;
        }
    } else {
        const bool ok = poppler_page_get_text_layout(this->page, &rawRectArray, &numRects);
        if (!ok) {
            g_free(rawRectArray);
            rawRectArray = nullptr;
        }
    }
    std::unique_ptr<PopplerRectangle[], decltype(&g_free)> rectArray(rawRectArray, g_free);
    if (!rectArray || numRects == 0) {
        return {xoj::util::CairoRegionSPtr(cairo_region_create(), xoj::util::adopt), textRects};
    }

    // construct the region later for area selection, but use poppler's region
    // for other selection styles
    cairo_region_t* region = nullptr;
    if (style != XojPdfPageSelectionStyle::Area) {
        // do not use the "proper" rectangle here as it may be different from the actual selection.
        region = selectTextRegionUnlocked(selectRect, style);
    }

    const auto isSameLine = [&](const auto& r1, const auto& r2) {
        const auto eps = 1e-5;
        return std::abs(r1.y1 - r2.y1) < eps && std::abs(r1.y2 - r2.y2) < eps;
    };

    PopplerRectangle prevRect = rectArray[0];
    if (style == XojPdfPageSelectionStyle::Area) {
        // helper to add only those rectangles that have nonempty intersection with the selected area
        const auto addTextRectsInArea = [&](const PopplerRectangle& r) {
            auto x1 = std::max(rect.x1, r.x1);
            auto y1 = std::max(rect.y1, r.y1);
            auto x2 = std::min(rect.x2, r.x2);
            auto y2 = std::min(rect.y2, r.y2);

            bool inBounds = x2 > x1 && y2 > y1;
            if (inBounds) {
                textRects.emplace_back(r.x1, r.y1, r.x2, r.y2);
            }
        };

        // construct the text rectangles
        for (guint i = 1; i < numRects; i++) {
            PopplerRectangle nextRect = rectArray[i];
            if (isSameLine(prevRect, nextRect)) {
                // Merge if both prev & next rectangles are in bounds. Note that
                // only x is checked since rectArray was constructed for the
                // selected area.
                bool shouldMerge = (rect.x1 <= prevRect.x1 && prevRect.x2 <= rect.x2 && rect.x1 <= nextRect.x1 &&
                                    nextRect.x2 <= rect.x2);
                if (shouldMerge) {
                    prevRect.x1 = std::min(prevRect.x1, nextRect.x1);
                    prevRect.x2 = std::max(prevRect.x2, nextRect.x2);
                    continue;
                }
            }

            addTextRectsInArea(prevRect);
            prevRect = nextRect;
        }
        addTextRectsInArea(prevRect);

        region = cairo_region_create();
        for (const XojPdfRectangle& r: textRects) {
            const auto x1 = std::min(r.x1, r.x2);
            const auto x2 = std::max(r.x1, r.x2);
            const auto y1 = std::min(r.y1, r.y2);
            const auto y2 = std::max(r.y1, r.y2);
            cairo_rectangle_int_t crect = cairoRectFromDouble(x1, y1, x2 - x1, y2 - y1);
            cairo_region_union_rectangle(region, &crect);
        }
    } else {
        // this is for all other styles (e.g., linear)

        // helper to add only those rectangles that are contained in the selection region
        const auto addTextRectsInRegion = [&](const PopplerRectangle& r) {
            auto crect = cairoRectFromDouble(r.x1, r.y1, r.x2 - r.x1, r.y2 - r.y1);
            if (cairo_region_contains_rectangle(region, &crect) == CAIRO_REGION_OVERLAP_IN) {
                textRects.emplace_back(r.x1, r.y1, r.x2, r.y2);
            }
        };

        // construct the text rectangles
        for (guint i = 1; i < numRects; i++) {
            PopplerRectangle nextRect = rectArray[i];
            if (isSameLine(prevRect, nextRect)) {
                // merge the rectangles if they, when combined, are contained in the selection region
                auto x1 = std::min(prevRect.x1, nextRect.x1);
                auto x2 = std::max(prevRect.x2, nextRect.x2);
                auto crect = cairoRectFromDouble(x1, prevRect.y1, x2 - x1, prevRect.y2 - prevRect.y1);
                if (cairo_region_contains_rectangle(region, &crect) == CAIRO_REGION_OVERLAP_IN) {
                    prevRect.x1 = x1;
                    prevRect.x2 = x2;
                    continue;
                }
            }
            addTextRectsInRegion(prevRect);
            prevRect = nextRect;
        }
        addTextRectsInRegion(prevRect);
    }

    if (!region) {
        region = cairo_region_create();
    }
    return {xoj::util::CairoRegionSPtr(region, xoj::util::adopt), textRects};
}

auto PopplerGlibPage::getLinks() -> std::vector<Link> {
    std::vector<Link> results;
    if (this->page == nullptr) {
        return results;
    }

    std::call_once(linksCache->initialized, [this] {
        std::lock_guard guard(*mutex);
        const double height = getHeightUnlocked();

        GList* links = poppler_page_get_link_mapping(this->page);
        for (GList* l = links; l != NULL; l = g_list_next(l)) {
            const auto& link = *static_cast<PopplerLinkMapping*>(l->data);

            if (link.action) {
                XojPdfRectangle rect{link.area.x1, height - link.area.y2, link.area.x2, height - link.area.y1};
                PopplerGlibAction resolved(link.action, document, mutex, true);
                linksCache->links.push_back({rect, resolved.getDestination(), resolved.getTitle()});
            }
        }
        poppler_page_free_link_mapping(links);
    });

    results.reserve(linksCache->links.size());
    for (const auto& cached: linksCache->links) {
        results.emplace_back(
                Link{cached.bounds, std::make_unique<PopplerGlibAction>(cached.destination, cached.title)});
    }
    return results;
}
