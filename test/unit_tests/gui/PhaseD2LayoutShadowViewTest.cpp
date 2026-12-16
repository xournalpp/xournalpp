/*
 * Xournal++
 *
 * Phase D2 unit tests for LayoutMapper presentation mode policy,
 * Shadow direct pixel-buffer rendering, ElementView & BackgroundView zero-alloc dispatch.
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include <cairo.h>
#include <gtest/gtest.h>

#include "control/settings/Settings.h"
#include "gui/LayoutMapper.h"
#include "gui/Shadow.h"
#include "model/Image.h"
#include "model/Link.h"
#include "model/PageType.h"
#include "model/Point.h"
#include "model/Stroke.h"
#include "model/TexImage.h"
#include "model/Text.h"
#include "util/Color.h"
#include "util/Matrix.h"
#include "util/raii/CairoWrappers.h"
#include "view/View.h"
#include "view/background/BackgroundView.h"

#include "filesystem.h"

namespace {

#include "gui/ShadowCode.c"

std::string makeSolidPngBytes(int w, int h, double r, double g, double b) {
    xoj::util::CairoSurfaceSPtr surf(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h), xoj::util::adopt);
    xoj::util::CairoSPtr cr(cairo_create(surf.get()), xoj::util::adopt);
    cairo_set_source_rgb(cr.get(), r, g, b);
    cairo_paint(cr.get());

    std::string out;
    cairo_surface_write_to_png_stream(
            surf.get(),
            +[](void* closure, const unsigned char* data, unsigned int length) -> cairo_status_t {
                auto* buf = static_cast<std::string*>(closure);
                buf->append(reinterpret_cast<const char*>(data), length);
                return CAIRO_STATUS_SUCCESS;
            },
            &out);
    return out;
}

uint32_t readPixel(cairo_surface_t* surf, int x, int y) {
    cairo_surface_flush(surf);
    const auto* row = reinterpret_cast<const uint32_t*>(cairo_image_surface_get_data(surf) +
                                                     static_cast<std::ptrdiff_t>(y) *
                                                             cairo_image_surface_get_stride(surf));
    return row[x];
}

size_t countNonZeroPixels(cairo_surface_t* surf) {
    cairo_surface_flush(surf);
    const int w = cairo_image_surface_get_width(surf);
    const int h = cairo_image_surface_get_height(surf);
    const int stride = cairo_image_surface_get_stride(surf);
    const uint8_t* data = cairo_image_surface_get_data(surf);
    size_t count = 0;
    for (int y = 0; y < h; ++y) {
        const auto* row = reinterpret_cast<const uint32_t*>(data + static_cast<std::ptrdiff_t>(y) * stride);
        for (int x = 0; x < w; ++x) {
            if (row[x] != 0) {
                ++count;
            }
        }
    }
    return count;
}

TEST(PhaseD2LayoutShadowViewTest, LayoutMapperPresentationVsGridPolicies) {
    Settings settings(fs::path{});
    settings.setPresentationMode(false);
    settings.setViewFixedRows(false);
    settings.setViewColumns(2);
    settings.setViewLayoutVert(false);
    settings.setViewLayoutR2L(false);
    settings.setViewLayoutB2T(false);
    settings.setShowPairedPages(false);

    LayoutMapper mapper;
    mapper.configureFromSettings(5, &settings, 2);
    EXPECT_FALSE(mapper.isPresentationMode());
    EXPECT_EQ(mapper.getActivePage(), std::nullopt);
    EXPECT_EQ(mapper.getColumns(), 2U);
    EXPECT_EQ(mapper.getRows(), 3U);
    EXPECT_EQ(mapper.at(0), (GridPosition{0, 0}));
    EXPECT_EQ(mapper.at(1), (GridPosition{1, 0}));
    EXPECT_EQ(mapper.at(2), (GridPosition{0, 1}));
    EXPECT_EQ(mapper.at(4), (GridPosition{0, 2}));
    EXPECT_EQ(mapper.at(5), std::nullopt);
    EXPECT_EQ(mapper.at(GridPosition{1, 2}), std::nullopt);
    EXPECT_EQ(mapper.at(GridPosition{2, 0}), std::nullopt);  // must not wrap to next row
    EXPECT_EQ(mapper.getRelativePage(1, 1, 0), std::nullopt);
    EXPECT_EQ(mapper.getRelativePage(1, -1, 0), 0U);
    EXPECT_EQ(mapper.getRelativePage(1, 0, 1), 3U);

    // Paired pages + vertical layout
    settings.setShowPairedPages(true);
    settings.setViewLayoutVert(true);
    settings.setViewFixedRows(true);
    settings.setViewRows(2);
    mapper.configureFromSettings(5, &settings, 0);
    EXPECT_TRUE(mapper.isPairedPages());
    EXPECT_EQ(mapper.getColumns(), 4U);
    EXPECT_EQ(mapper.getRows(), 2U);

    // Presentation mode overrides grid, paired pages, and maps only activePage to (0, 0)
    settings.setPresentationMode(true);
    mapper.configureFromSettings(5, &settings, 2);
    EXPECT_TRUE(mapper.isPresentationMode());
    EXPECT_FALSE(mapper.isPairedPages());
    EXPECT_EQ(mapper.getColumns(), 1U);
    EXPECT_EQ(mapper.getRows(), 1U);
    EXPECT_EQ(mapper.getActivePage(), 2U);
    EXPECT_EQ(mapper.at(2), (GridPosition{0, 0}));
    EXPECT_EQ(mapper.at(0), std::nullopt);
    EXPECT_EQ(mapper.at(1), std::nullopt);
    EXPECT_EQ(mapper.at(GridPosition{0, 0}), 2U);
    EXPECT_EQ(mapper.at(GridPosition{1, 0}), std::nullopt);
    EXPECT_EQ(mapper.at(GridPosition{0, 1}), std::nullopt);
    EXPECT_EQ(mapper.getRelativePage(2, 0, 1), 3U);
    EXPECT_EQ(mapper.getRelativePage(2, 0, -1), 1U);
    EXPECT_EQ(mapper.getRelativePage(2, 1, 0), std::nullopt);
    EXPECT_EQ(mapper.getRelativePage(0, 0, -1), std::nullopt);
    EXPECT_EQ(mapper.getRelativePage(4, 0, 1), std::nullopt);

    // Switching presented page updates mappings cleanly
    EXPECT_TRUE(mapper.setActivePage(4));
    EXPECT_FALSE(mapper.setActivePage(4));
    EXPECT_EQ(mapper.getActivePage(), 4U);
    EXPECT_EQ(mapper.at(4), (GridPosition{0, 0}));
    EXPECT_EQ(mapper.at(2), std::nullopt);
    EXPECT_EQ(mapper.at(GridPosition{0, 0}), 4U);

    // Out-of-bounds active page clamps safely
    mapper.configureFromSettings(3, &settings, 99);
    EXPECT_EQ(mapper.getActivePage(), 2U);

    // Empty document in presentation mode
    mapper.configureFromSettings(0, &settings, 0);
    EXPECT_TRUE(mapper.isPresentationMode());
    EXPECT_EQ(mapper.getColumns(), 1U);
    EXPECT_EQ(mapper.getRows(), 1U);
    EXPECT_EQ(mapper.getActivePage(), std::nullopt);
    EXPECT_EQ(mapper.at(GridPosition{0, 0}), std::nullopt);
}

TEST(PhaseD2LayoutShadowViewTest, ShadowDirectPixelBufferMatchesAlphaCurveWithoutRgbCorruption) {
    const int sTl = Shadow::getShadowTopLeftSize();
    const int sBr = Shadow::getShadowBottomRightSize();
    EXPECT_EQ(sTl, shadowTopLeftSize);
    EXPECT_EQ(sBr, shadowBottomRightSize);

    constexpr int surfW = 140;
    constexpr int surfH = 140;
    constexpr int px = 30;
    constexpr int py = 30;
    constexpr int pw = 60;
    constexpr int ph = 60;

    xoj::util::CairoSurfaceSPtr surf(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, surfW, surfH), xoj::util::adopt);
    {
        xoj::util::CairoSPtr cr(cairo_create(surf.get()), xoj::util::adopt);
        Shadow::drawShadow(cr.get(), px, py, pw, ph);
    }

    // Top strip (outside top-left/top-right corner widths): x = px + sTl .. px + pw - 3 - sTl
    const int topSampleX = px + pw / 2;
    for (int dy = 0; dy < sTl; ++dy) {
        const uint32_t expected = static_cast<uint32_t>(shadowTopLeft[dy]) << 24;
        EXPECT_EQ(readPixel(surf.get(), topSampleX, py - sTl + dy), expected) << "top dy=" << dy;
    }

    // Bottom strip
    const int bottomSampleX = px - 4 + pw / 2;
    for (int dy = 0; dy < sBr; ++dy) {
        const uint32_t expected = static_cast<uint32_t>(shadowBottomRight[dy]) << 24;
        EXPECT_EQ(readPixel(surf.get(), bottomSampleX, py + ph + dy), expected) << "bottom dy=" << dy;
    }

    // Left strip
    const int leftSampleY = py + ph / 2;
    for (int dx = 0; dx < sTl; ++dx) {
        const uint32_t expected = static_cast<uint32_t>(shadowTopLeft[dx]) << 24;
        EXPECT_EQ(readPixel(surf.get(), px - sTl + dx, leftSampleY), expected) << "left dx=" << dx;
    }

    // Right strip
    const int rightSampleY = py - 4 + ph / 2;
    for (int dx = 0; dx < sBr; ++dx) {
        const uint32_t expected = static_cast<uint32_t>(shadowBottomRight[dx]) << 24;
        EXPECT_EQ(readPixel(surf.get(), px + pw + dx, rightSampleY), expected) << "right dx=" << dx;
    }

    // Top-left corner (2*sTl x 2*sTl centered at (px, py))
    for (int u = 0; u < sTl * 2; ++u) {
        for (int i = 0; i < sTl * 2; ++i) {
            const uint32_t expected = static_cast<uint32_t>(shadowEdge1[u][i]) << 24;
            EXPECT_EQ(readPixel(surf.get(), px - sTl + i, py - sTl + u), expected)
                    << "top-left corner (" << i << "," << u << ")";
        }
    }

    // Bottom-right corner (2*sBr x 2*sBr centered at (px + pw + 1, py + ph + 1))
    for (int u = 0; u < sBr * 2; ++u) {
        for (int i = 0; i < sBr * 2; ++i) {
            const uint32_t expected = static_cast<uint32_t>(shadowEdge3[u][i]) << 24;
            EXPECT_EQ(readPixel(surf.get(), px + pw + 1 - sBr + i, py + ph + 1 - sBr + u), expected)
                    << "bottom-right corner (" << i << "," << u << ")";
        }
    }

    // Pixels far outside shadow bounds remain untouched transparent zero
    EXPECT_EQ(readPixel(surf.get(), 0, 0), 0U);
    EXPECT_EQ(readPixel(surf.get(), surfW - 1, surfH - 1), 0U);
}

TEST(PhaseD2LayoutShadowViewTest, ElementViewZeroAllocDispatchRendersAllElementTypes) {
    // Stroke
    {
        xoj::util::CairoSurfaceSPtr surf(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 64, 64), xoj::util::adopt);
        xoj::util::CairoSPtr cr(cairo_create(surf.get()), xoj::util::adopt);
        auto ctx = xoj::view::Context::createDefault(cr.get());

        Stroke stroke;
        stroke.setToolType(StrokeTool::PEN);
        stroke.setColor(Colors::red);
        stroke.setWidth(3.0);
        stroke.addPoint(Point(8.0, 8.0));
        stroke.addPoint(Point(52.0, 52.0));

        xoj::view::ElementView::drawElement(&stroke, ctx);
        EXPECT_GT(countNonZeroPixels(surf.get()), 0U);
    }

    // Text
    {
        xoj::util::CairoSurfaceSPtr surf(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 128, 64), xoj::util::adopt);
        xoj::util::CairoSPtr cr(cairo_create(surf.get()), xoj::util::adopt);
        auto ctx = xoj::view::Context::createDefault(cr.get());

        Text text;
        text.setTransformation(xoj::util::Matrix::TRANSLATION(8.0, 8.0));
        text.setColor(Colors::black);
        text.setText("PhaseD2");

        xoj::view::ElementView::drawElement(&text, ctx);
        EXPECT_GT(countNonZeroPixels(surf.get()), 0U);
    }

    // Image
    {
        xoj::util::CairoSurfaceSPtr surf(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 64, 64), xoj::util::adopt);
        xoj::util::CairoSPtr cr(cairo_create(surf.get()), xoj::util::adopt);
        auto ctx = xoj::view::Context::createDefault(cr.get());

        Image image;
        image.setTransformation(xoj::util::Matrix::TRANSLATION(4.0, 4.0));
        image.setImage(makeSolidPngBytes(16, 16, 0.0, 0.8, 0.2));
        ASSERT_FALSE(image.renderBuffer().has_value());

        xoj::view::ElementView::drawElement(&image, ctx);
        EXPECT_GT(countNonZeroPixels(surf.get()), 0U);
    }

    // TexImage (PNG-backed path)
    {
        xoj::util::CairoSurfaceSPtr surf(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 64, 64), xoj::util::adopt);
        xoj::util::CairoSPtr cr(cairo_create(surf.get()), xoj::util::adopt);
        auto ctx = xoj::view::Context::createDefault(cr.get());

        TexImage tex;
        tex.setTransformation(xoj::util::Matrix::TRANSLATION(4.0, 4.0));
        ASSERT_TRUE(tex.loadData(makeSolidPngBytes(16, 16, 0.9, 0.4, 0.0)));

        xoj::view::ElementView::drawElement(&tex, ctx);
        EXPECT_GT(countNonZeroPixels(surf.get()), 0U);
    }

    // Link
    {
        xoj::util::CairoSurfaceSPtr surf(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 128, 64), xoj::util::adopt);
        xoj::util::CairoSPtr cr(cairo_create(surf.get()), xoj::util::adopt);
        auto ctx = xoj::view::Context::createDefault(cr.get());

        Link link;
        link.setTransformation(xoj::util::Matrix::TRANSLATION(6.0, 6.0));
        link.setColor(Colors::black);
        link.setText("Xournal++");
        link.setUrl("https://xournalpp.github.io");

        xoj::view::ElementView::drawElement(&link, ctx);
        EXPECT_GT(countNonZeroPixels(surf.get()), 0U);
    }
}

TEST(PhaseD2LayoutShadowViewTest, BackgroundViewZeroAllocDispatchHandlesRuledAndUnknownTypes) {
    for (PageTypeFormat fmt: {PageTypeFormat::Plain, PageTypeFormat::Ruled, PageTypeFormat::Lined,
                              PageTypeFormat::Graph, PageTypeFormat::Staves, PageTypeFormat::Dotted,
                              PageTypeFormat::IsoGraph, PageTypeFormat::IsoDotted}) {
        PageType pt(fmt);
        EXPECT_TRUE(xoj::view::BackgroundView::isSupportedRuledFormat(pt));
        xoj::util::CairoSurfaceSPtr surf(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 64, 64), xoj::util::adopt);
        xoj::util::CairoSPtr cr(cairo_create(surf.get()), xoj::util::adopt);
        EXPECT_TRUE(xoj::view::BackgroundView::drawRuled(cr.get(), 64.0, 64.0, Colors::white, pt, 1.0));
        EXPECT_GT(countNonZeroPixels(surf.get()), 0U);
    }

    EXPECT_FALSE(xoj::view::BackgroundView::isSupportedRuledFormat(PageType(PageTypeFormat::Image)));
    EXPECT_FALSE(xoj::view::BackgroundView::isSupportedRuledFormat(PageType(PageTypeFormat::Pdf)));
}

}  // namespace
