/*
 * Xournal++
 *
 * Tests for Poppler-backed PDF page helpers.
 */

#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <cairo-pdf.h>
#include <cairo.h>
#include <config-test.h>
#include <gtest/gtest.h>
#include <poppler.h>

#include "pdf/popplerapi/PopplerGlibDocument.h"
#include "pdf/popplerapi/PopplerGlibPage.h"
#include "util/raii/CairoWrappers.h"

TEST(PopplerGlibPageTest, detectsGlyphsButNotPageMargins) {
    const auto filename = GET_TESTFILE(u8"packaged_xopp/pdfBackground/old.xopp.bg.pdf");
    GError* error = nullptr;
    gchar* uri = g_filename_to_uri(reinterpret_cast<const gchar*>(filename.c_str()), nullptr, &error);
    ASSERT_NE(uri, nullptr) << (error ? error->message : "could not create PDF URI");

    PopplerDocument* document = poppler_document_new_from_file(uri, nullptr, &error);
    g_free(uri);
    ASSERT_NE(document, nullptr) << (error ? error->message : "could not open PDF fixture");

    PopplerPage* page = poppler_document_get_page(document, 0);
    ASSERT_NE(page, nullptr);

    {
        PopplerGlibPage pdfPage(page, document, std::make_shared<std::mutex>());
        EXPECT_TRUE(pdfPage.hasTextAt(60.0, 65.0));
        EXPECT_FALSE(pdfPage.hasTextAt(10.0, 10.0));
    }

    g_object_unref(page);
    g_object_unref(document);
    if (error) {
        g_error_free(error);
    }
}

TEST(PopplerGlibPageTest, cachedLayoutSurvivesCopiesAndAssignmentDoesNotReuseAnotherPage) {
    const auto filename = GET_TESTFILE(u8"packaged_xopp/pdfBackground/old.xopp.bg.pdf");
    GError* error = nullptr;
    gchar* uri = g_filename_to_uri(reinterpret_cast<const gchar*>(filename.c_str()), nullptr, &error);
    ASSERT_NE(uri, nullptr);
    auto* document = poppler_document_new_from_file(uri, nullptr, &error);
    g_free(uri);
    ASSERT_NE(document, nullptr);
    auto* page = poppler_document_get_page(document, 0);
    {
        auto mutex = std::make_shared<std::mutex>();
        PopplerGlibPage original(page, document, mutex);
        ASSERT_TRUE(original.hasTextAt(60, 65));
        PopplerGlibPage copied(original);
        EXPECT_TRUE(copied.hasTextAt(60, 65));
        EXPECT_FALSE(copied.hasTextAt(10, 10));
        PopplerGlibPage empty(nullptr, document, mutex);
        copied = empty;
        EXPECT_FALSE(copied.hasTextAt(60, 65));
        copied = original;
        EXPECT_TRUE(copied.hasTextAt(60, 65));
    }
    g_object_unref(page);
    g_object_unref(document);
    g_clear_error(&error);
}

TEST(PopplerGlibPageTest, linksAreMemoizedAndConcurrentOperationsAreThreadSafe) {
    std::string pdfBytes;
    auto writeFunc = [](void* closure, const unsigned char* data, unsigned int length) -> cairo_status_t {
        static_cast<std::string*>(closure)->append(reinterpret_cast<const char*>(data), length);
        return CAIRO_STATUS_SUCCESS;
    };
    {
        xoj::util::CairoSurfaceSPtr surf(cairo_pdf_surface_create_for_stream(writeFunc, &pdfBytes, 300, 300),
                                         xoj::util::adopt);
        xoj::util::CairoSPtr cr(cairo_create(surf.get()), xoj::util::adopt);
        cairo_tag_begin(cr.get(), CAIRO_TAG_LINK, "uri='https://example.org/phase4'");
        cairo_select_font_face(cr.get(), "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr.get(), 16.0);
        cairo_move_to(cr.get(), 40.0, 80.0);
        cairo_show_text(cr.get(), "LinkTarget");
        cairo_tag_end(cr.get(), CAIRO_TAG_LINK);
        cairo_show_page(cr.get());
        cairo_surface_finish(surf.get());
    }

    PopplerGlibDocument doc;
    GError* error = nullptr;
    ASSERT_TRUE(doc.load(std::make_unique<std::string>(std::move(pdfBytes)), "", &error))
            << (error ? error->message : "load failed");
    g_clear_error(&error);

    auto page = doc.getPage(0);
    ASSERT_NE(page, nullptr);
    const auto links1 = page->getLinks();
    ASSERT_FALSE(links1.empty());
    ASSERT_TRUE(links1[0].action);
    ASSERT_TRUE(links1[0].action->getDestination());
    EXPECT_EQ(links1[0].action->getDestination()->getURI(), "https://example.org/phase4");

    const auto links2 = page->getLinks();
    ASSERT_EQ(links2.size(), links1.size());
    EXPECT_EQ(links2[0].action->getDestination()->getURI(), "https://example.org/phase4");

    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([docCopy = PopplerGlibDocument(doc), expectedSize = links1.size()]() {
            xoj::util::CairoSurfaceSPtr surf(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 150, 150),
                                             xoj::util::adopt);
            xoj::util::CairoSPtr cr(cairo_create(surf.get()), xoj::util::adopt);
            for (int i = 0; i < 20; ++i) {
                auto p = docCopy.getPage(0);
                ASSERT_NE(p, nullptr);
                EXPECT_DOUBLE_EQ(p->getWidth(), 300.0);
                EXPECT_DOUBLE_EQ(p->getHeight(), 300.0);
                EXPECT_EQ(p->getPageId(), 0);
                auto l = p->getLinks();
                EXPECT_EQ(l.size(), expectedSize);
                p->render(cr.get());
                (void)p->hasTextAt(50.0, 75.0);
                (void)p->findText("LinkTarget");
                (void)p->selectText({0.0, 0.0, 300.0, 300.0}, XojPdfPageSelectionStyle::Area);
            }
        });
    }
    for (auto& th: threads) {
        th.join();
    }
}
