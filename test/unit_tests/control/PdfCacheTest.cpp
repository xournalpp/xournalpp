/*
 * Xournal++
 *
 * Tests for PdfCache: LRU promotion, zoom-out downscale, and concurrent access.
 */

#include <atomic>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include <cairo-pdf.h>
#include <cairo.h>
#include <gtest/gtest.h>

#include "control/PdfCache.h"
#include "control/settings/Settings.h"
#include "pdf/base/XojPdfDocument.h"
#include "util/raii/CairoWrappers.h"

#include "filesystem.h"

namespace {

XojPdfDocument createInMemoryPdf(int pageCount, double width = 400.0, double height = 400.0) {
    auto pdfData = std::make_unique<std::string>();
    auto writeFunc = [](void* closure, const unsigned char* data, unsigned int length) -> cairo_status_t {
        auto* buf = static_cast<std::string*>(closure);
        buf->append(reinterpret_cast<const char*>(data), length);
        return CAIRO_STATUS_SUCCESS;
    };

    {
        xoj::util::CairoSurfaceSPtr surf(cairo_pdf_surface_create_for_stream(writeFunc, pdfData.get(), width, height),
                                         xoj::util::adopt);
        xoj::util::CairoSPtr cr(cairo_create(surf.get()), xoj::util::adopt);
        for (int i = 0; i < pageCount; ++i) {
            cairo_set_source_rgb(cr.get(), 0.1 * ((i + 1) % 5), 0.2 * ((i + 2) % 4), 0.3);
            cairo_rectangle(cr.get(), 20.0 + i * 10.0, 20.0, 100.0, 100.0);
            cairo_fill(cr.get());
            cairo_show_page(cr.get());
        }
        cairo_surface_finish(surf.get());
    }

    XojPdfDocument doc;
    GError* err = nullptr;
    EXPECT_TRUE(doc.load(std::move(pdfData), "", &err)) << (err ? err->message : "unknown PDF load error");
    g_clear_error(&err);
    return doc;
}

std::pair<xoj::util::CairoSurfaceSPtr, xoj::util::CairoSPtr> makeTarget(int w = 400, int h = 400) {
    xoj::util::CairoSurfaceSPtr surf(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h), xoj::util::adopt);
    xoj::util::CairoSPtr cr(cairo_create(surf.get()), xoj::util::adopt);
    return {std::move(surf), std::move(cr)};
}

struct TempSettingsFile {
    fs::path path;
    Settings settings;
    explicit TempSettingsFile(const char* name): path(fs::temp_directory_path() / name), settings(path) {}
    ~TempSettingsFile() {
        std::error_code ec;
        fs::remove(path, ec);
    }
};

}  // namespace

TEST(PdfCacheTest, TrueLruPromotionOnLookup) {
    XojPdfDocument doc = createInMemoryPdf(4);
    ASSERT_TRUE(doc.isLoaded());
    ASSERT_EQ(doc.getPageCount(), 4U);

    TempSettingsFile tmp("xopp_pdfcache_test_lru.xml");
    Settings& settings = tmp.settings;
    settings.setPdfPageCacheSize(2);
    settings.setPDFPageRerenderThreshold(0.0);

    PdfCache cache(doc, &settings);
    auto [surf, cr] = makeTarget();

    cache.render(cr.get(), 0, 1.0, 400.0, 400.0);
    cache.render(cr.get(), 1, 1.0, 400.0, 400.0);
    ASSERT_EQ(cache.getEntryCount(), 2U);

    // Promote page 0 to MRU; page 1 becomes LRU.
    cache.render(cr.get(), 0, 1.0, 400.0, 400.0);
    // Insert page 2 -> must evict page 1, keeping page 0.
    cache.render(cr.get(), 2, 1.0, 400.0, 400.0);

    EXPECT_EQ(cache.getEntryCount(), 2U);
    EXPECT_TRUE(cache.getCachedZoom(0).has_value());
    EXPECT_FALSE(cache.getCachedZoom(1).has_value());
    EXPECT_TRUE(cache.getCachedZoom(2).has_value());
}

TEST(PdfCacheTest, ZoomOutDownscaleReleasesMemory) {
    XojPdfDocument doc = createInMemoryPdf(2);
    ASSERT_TRUE(doc.isLoaded());

    TempSettingsFile tmp("xopp_pdfcache_test_downscale.xml");
    Settings& settings = tmp.settings;
    settings.setPdfPageCacheSize(4);
    settings.setPDFPageRerenderThreshold(5.0);

    PdfCache cache(doc, &settings);
    // 400x400 ARGB32 at zoom 4.0 = 1600*1600*4 = 10.24 MB > maxBytes / 4 (512 KB)
    cache.setMaxBytes(2U * 1024U * 1024U);
    auto [surf, cr] = makeTarget();

    cache.render(cr.get(), 0, 4.0, 400.0, 400.0);
    const size_t highZoomBytes = cache.getCurrentBytes();
    ASSERT_TRUE(cache.getCachedZoom(0).has_value());
    EXPECT_DOUBLE_EQ(*cache.getCachedZoom(0), 4.0);
    EXPECT_GT(highZoomBytes, 2U * 1024U * 1024U);

    // Zoom back out to 1.0 (4.0 > 1.0 * 2.0 and entryBytes > maxBytes / 4) -> must downscale and release bytes.
    cache.render(cr.get(), 0, 1.0, 400.0, 400.0);
    const size_t lowZoomBytes = cache.getCurrentBytes();
    ASSERT_TRUE(cache.getCachedZoom(0).has_value());
    EXPECT_DOUBLE_EQ(*cache.getCachedZoom(0), 1.0);
    EXPECT_LT(lowZoomBytes, highZoomBytes / 4);
}

TEST(PdfCacheTest, ConcurrentUpdateSettingsEvictAndRender) {
    XojPdfDocument doc = createInMemoryPdf(4);
    ASSERT_TRUE(doc.isLoaded());

    TempSettingsFile tmp("xopp_pdfcache_test_concurrent.xml");
    Settings& settings = tmp.settings;
    settings.setPdfPageCacheSize(3);
    settings.setPDFPageRerenderThreshold(10.0);

    PdfCache cache(doc, &settings);
    std::atomic<bool> stop{false};
    std::vector<std::thread> workers;

    for (int t = 0; t < 4; ++t) {
        workers.emplace_back([&cache, t]() {
            auto [surf, cr] = makeTarget(200, 200);
            const double zooms[] = {0.8, 1.0, 1.5, 2.5};
            for (int i = 0; i < 25; ++i) {
                const size_t pageNo = static_cast<size_t>((t + i) % 4);
                const double zoom = zooms[(t + i) % 4];
                cache.render(cr.get(), pageNo, zoom, 400.0, 400.0);
            }
        });
    }

    std::thread updater([&cache, &stop]() {
        TempSettingsFile tmpUpdater("xopp_pdfcache_test_updater.xml");
        Settings& tmpSettings = tmpUpdater.settings;
        for (int i = 0; !stop.load() && i < 40; ++i) {
            tmpSettings.setPdfPageCacheSize(2 + (i % 3));
            tmpSettings.setPDFPageRerenderThreshold(5.0 + (i % 10));
            cache.updateSettings(&tmpSettings);
            cache.setMaxBytes(8U * 1024U * 1024U + static_cast<size_t>(i % 4) * 1024U * 1024U);
            cache.evictAllExcept({static_cast<size_t>(i % 4)});
        }
    });

    for (auto& w: workers) {
        w.join();
    }
    stop.store(true);
    updater.join();

    EXPECT_LE(cache.getEntryCount(), 4U);
}
