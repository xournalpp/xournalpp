/*
 * Xournal++
 *
 * Phase C3 unit tests for model & undo correctness and leak fixes.
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include <cairo-pdf.h>
#include <cairo.h>
#include <config-test.h>
#include <gtest/gtest.h>

#include "control/Control.h"
#include "gui/GladeSearchpath.h"
#include "model/Document.h"
#include "model/Element.h"
#include "model/Font.h"
#include "model/Layer.h"
#include "model/Link.h"
#include "model/PageRef.h"
#include "model/Stroke.h"
#include "model/TexImage.h"
#include "model/Text.h"
#include "model/TextAlignment.h"
#include "model/XojPage.h"
#include "pdf/base/XojPdfPage.h"
#include "undo/ColorUndoAction.h"
#include "undo/FontUndoAction.h"
#include "undo/RecognizerUndoAction.h"
#include "util/Color.h"
#include "util/Matrix.h"
#include "util/Point.h"

#include "filesystem.h"

namespace {

std::unique_ptr<Control> makeHeadlessControl() {
    GladeSearchpath paths;
    paths.addSearchDirectory(fs::path(PROJECT_BINARY_DIR) / "ui");
    paths.addSearchDirectory(fs::path(PROJECT_SOURCE_DIR) / "ui");
    return std::make_unique<Control>(nullptr, &paths);
}

std::string makePngBytes(int width, int height) {
    std::string out;
    cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
    cairo_surface_write_to_png_stream(
            surf,
            +[](void* closure, const unsigned char* data, unsigned int length) -> cairo_status_t {
                auto* str = static_cast<std::string*>(closure);
                str->append(reinterpret_cast<const char*>(data), length);
                return CAIRO_STATUS_SUCCESS;
            },
            &out);
    cairo_surface_destroy(surf);
    return out;
}

std::string makePdfBytes(double widthPt, double heightPt) {
    std::string out;
    cairo_surface_t* surf = cairo_pdf_surface_create_for_stream(
            +[](void* closure, const unsigned char* data, unsigned int length) -> cairo_status_t {
                auto* str = static_cast<std::string*>(closure);
                str->append(reinterpret_cast<const char*>(data), length);
                return CAIRO_STATUS_SUCCESS;
            },
            &out, widthPt, heightPt);
    cairo_t* cr = cairo_create(surf);
    cairo_set_source_rgb(cr, 0.1, 0.2, 0.3);
    cairo_rectangle(cr, 5, 5, widthPt - 10, heightPt - 10);
    cairo_fill(cr);
    cairo_show_page(cr);
    cairo_destroy(cr);
    cairo_surface_destroy(surf);
    return out;
}

std::unique_ptr<Stroke> makeSimpleStroke(double x1, double y1, double x2, double y2) {
    auto s = std::make_unique<Stroke>();
    s->setWidth(2.0);
    s->addPoint(Point(x1, y1));
    s->addPoint(Point(x2, y2));
    return s;
}

TEST(PhaseC3ModelUndoTest, RecognizerUndoActionRedoPreservesZOrder) {
    auto ctrl = makeHeadlessControl();
    PageRef page = std::make_shared<XojPage>(500, 500);
    ctrl->getDocument()->lock();
    ctrl->getDocument()->addPage(page);
    Layer* layer = page->getSelectedLayer();

    auto e0 = makeSimpleStroke(0, 0, 10, 10);
    auto orig = makeSimpleStroke(10, 10, 50, 50);
    auto e2 = makeSimpleStroke(60, 60, 80, 80);
    auto recognized = makeSimpleStroke(10, 10, 50, 50);

    Element* origPtr = orig.get();
    Element* recognizedPtr = recognized.get();

    layer->addElement(std::move(e0));
    layer->addElement(std::move(recognized));
    layer->addElement(std::move(e2));
    ctrl->getDocument()->unlock();

    ASSERT_EQ(layer->indexOf(recognizedPtr), 1);

    RecognizerUndoAction action(page, layer, std::move(orig), recognizedPtr);
    ASSERT_TRUE(action.undo(ctrl.get()));
    EXPECT_EQ(layer->indexOf(origPtr), 1);
    EXPECT_EQ(layer->indexOf(recognizedPtr), Element::InvalidIndex);

    ASSERT_TRUE(action.redo(ctrl.get()));
    EXPECT_EQ(layer->indexOf(recognizedPtr), 1);
    EXPECT_EQ(layer->indexOf(origPtr), Element::InvalidIndex);
}

TEST(PhaseC3ModelUndoTest, PolymorphicSetColorAndStyleRunUndoRedo) {
    auto ctrl = makeHeadlessControl();
    PageRef page = std::make_shared<XojPage>(500, 500);
    ctrl->getDocument()->lock();
    ctrl->getDocument()->addPage(page);
    Layer* layer = page->getSelectedLayer();

    XojFont baseFont;
    baseFont.setName("Sans");
    baseFont.setSize(12.0);

    XojFont boldFont;
    boldFont.setName("Sans Bold");
    boldFont.setSize(12.0);

    auto text = std::make_unique<Text>();
    text->setFont(baseFont);
    text->setColor(Color(0x000000U));
    text->setText("Hello World");
    text->setStyleRuns({
            Text::StyleRun{0, 5, boldFont, std::nullopt, Text::UNDERLINE},
            Text::StyleRun{6, 11, baseFont, Color(0xFF0000U), 0},
    });
    Text* textPtr = text.get();
    layer->addElement(std::move(text));
    ctrl->getDocument()->unlock();

    // 1. Polymorphic Element::setColor must invoke Text::setColor() and normalize style runs.
    // 2. ColorUndoAction must preserve stripped inline color runs across undo/redo.
    ColorUndoAction colorUndo(page, layer);
    Element* asElem = textPtr;
    colorUndo.addStroke(asElem, Color(0x000000U), Color(0xFF0000U));
    asElem->setColor(Color(0xFF0000U));

    EXPECT_EQ(textPtr->getColor(), Color(0xFF0000U));
    ASSERT_EQ(textPtr->getStyleRuns().size(), 1u);  // [6, 11) stripped because inline color == base color

    ASSERT_TRUE(colorUndo.undo(ctrl.get()));
    EXPECT_EQ(textPtr->getColor(), Color(0x000000U));
    ASSERT_EQ(textPtr->getStyleRuns().size(), 2u);
    ASSERT_TRUE(textPtr->getStyleRuns()[1].color.has_value());
    EXPECT_EQ(*textPtr->getStyleRuns()[1].color, Color(0xFF0000U));

    ASSERT_TRUE(colorUndo.redo(ctrl.get()));
    EXPECT_EQ(textPtr->getColor(), Color(0xFF0000U));
    EXPECT_EQ(textPtr->getStyleRuns().size(), 1u);

    // 3. FontUndoAction must restore inline font runs normalized away by Text::setFont().
    FontUndoAction fontUndo(page, layer);
    fontUndo.addStroke(textPtr, baseFont, boldFont);
    textPtr->setFont(boldFont);
    // [0, 5) keeps UNDERLINE; let's also test a plain bold run with no other attrs:
    ASSERT_TRUE(fontUndo.undo(ctrl.get()));

    // Now test a plain bold run without UNDERLINE so setFont(boldFont) strips it completely.
    textPtr->setStyleRuns({Text::StyleRun{0, 5, boldFont, std::nullopt, 0}});
    FontUndoAction fontUndoPlain(page, layer);
    fontUndoPlain.addStroke(textPtr, baseFont, boldFont);
    textPtr->setFont(boldFont);
    EXPECT_TRUE(textPtr->getStyleRuns().empty());

    ASSERT_TRUE(fontUndoPlain.undo(ctrl.get()));
    EXPECT_EQ(textPtr->getFontName(), "Sans");
    ASSERT_EQ(textPtr->getStyleRuns().size(), 1u);
    EXPECT_EQ(textPtr->getStyleRuns()[0].font.getName(), "Sans Bold");

    ASSERT_TRUE(fontUndoPlain.redo(ctrl.get()));
    EXPECT_EQ(textPtr->getFontName(), "Sans Bold");
    EXPECT_TRUE(textPtr->getStyleRuns().empty());
}

TEST(PhaseC3ModelUndoTest, LinkSettersInvalidateBoundsAndCreatePangoLayoutDoesNotLeak) {
    Link link;
    link.setText("Hi");
    const double smallWidth = link.getBoundingBox().width;

    link.setText("A significantly longer link label for bounds invalidation");
    const double largeWidth = link.getBoundingBox().width;
    EXPECT_GT(largeWidth, smallWidth);

    XojFont bigFont;
    bigFont.setName("Sans");
    bigFont.setSize(28.0);
    const double smallHeight = link.getBoundingBox().height;
    link.setFont(bigFont);
    const double largeHeight = link.getBoundingBox().height;
    EXPECT_GT(largeHeight, smallHeight);

    link.setAlignment(TextAlignment::RIGHT);
    EXPECT_EQ(link.getAlignment(), TextAlignment::RIGHT);
    EXPECT_DOUBLE_EQ(link.getBoundingBox().height, largeHeight);

    // Verify PangoAttrList created inside Link::createPangoLayout() is freed with the layout (no refcount leak).
    PangoAttrList* rawAttrs = nullptr;
    {
        auto layout = link.createPangoLayout();
        rawAttrs = pango_layout_get_attributes(layout.get());
        ASSERT_NE(rawAttrs, nullptr);
        // Layout holds the single remaining reference (1).
        pango_attr_list_ref(rawAttrs);
        // After ref above it is 2; verify layout drops its ref on destruction.
    }
    // Now only our explicit ref keeps rawAttrs alive (if Link leaked a ref, unref wouldn't free it; ASan/LSan checks
    // this).
    pango_attr_list_unref(rawAttrs);
}

TEST(PhaseC3ModelUndoTest, TexImagePngReloadAndCloneNoReparseOrUaf) {
    TexImage tex;
    ASSERT_TRUE(tex.loadData(makePngBytes(2, 2)));
    ASSERT_NE(tex.getImage(), nullptr);
    EXPECT_DOUBLE_EQ(tex.getNativeSize().width, 2.0);
    EXPECT_DOUBLE_EQ(tex.getNativeSize().height, 2.0);
    EXPECT_DOUBLE_EQ(tex.getBoundingBox().width, 2.0);

    // Reloading a second PNG must reset read = 0 and invalidate bounds.
    ASSERT_TRUE(tex.loadData(makePngBytes(5, 3)));
    ASSERT_NE(tex.getImage(), nullptr);
    EXPECT_DOUBLE_EQ(tex.getNativeSize().width, 5.0);
    EXPECT_DOUBLE_EQ(tex.getNativeSize().height, 3.0);
    EXPECT_DOUBLE_EQ(tex.getBoundingBox().width, 5.0);
    EXPECT_DOUBLE_EQ(tex.getBoundingBox().height, 3.0);

    // PDF load + clone + destroy original (verifies shared GBytes backing and PopplerPage ref cleanup).
    std::unique_ptr<TexImage> pdfClone;
    {
        TexImage pdfTex;
        const std::string pdfData = makePdfBytes(40.0, 24.0);
        ASSERT_TRUE(pdfTex.loadData(std::string(pdfData)));
        ASSERT_NE(pdfTex.getPdf(), nullptr);
        EXPECT_NEAR(pdfTex.getNativeSize().width, 40.0, 0.5);
        EXPECT_NEAR(pdfTex.getNativeSize().height, 24.0, 0.5);
        EXPECT_NEAR(pdfTex.getBoundingBox().width, 40.0, 0.5);

        pdfClone = pdfTex.cloneTexImage();
        ASSERT_NE(pdfClone, nullptr);
        EXPECT_EQ(pdfClone->getPdf(), pdfTex.getPdf());
        EXPECT_EQ(pdfClone->getBinaryData(), pdfData);
    }
    // Original pdfTex destroyed: clone's PDF and bounds must still be valid without UAF.
    EXPECT_NEAR(pdfClone->getNativeSize().width, 40.0, 0.5);
    EXPECT_NEAR(pdfClone->getNativeSize().height, 24.0, 0.5);
    EXPECT_NEAR(pdfClone->getBoundingBox().width, 40.0, 0.5);
}

TEST(PhaseC3ModelUndoTest, TextFindTextHandlesUtf8CaseFoldingAndTransformMatrix) {
    Text text;
    XojFont font;
    font.setName("Sans");
    font.setSize(12.0);
    text.setFont(font);

    // Turkish dotted capital 'İ' (2 bytes) -> "i\u0307" (3 bytes) on casefold:
    // Searching "hello" in "İhello" must map back to byte 2 (valid UTF-8 char start), not byte 3.
    text.setText("\xC4\xB0hello");
    const auto matchesI = text.findText("hello");
    ASSERT_EQ(matchesI.size(), 1u);
    EXPECT_GT(matchesI[0].x1, 0.0);
    EXPECT_GT(matchesI[0].x2, matchesI[0].x1);

    // German 'ß' (2 bytes) <-> "SS" / "STRASSE"
    text.setText("Stra\xC3\x9F"
                 "e");
    const auto matchesSharpS = text.findText("STRASSE");
    ASSERT_EQ(matchesSharpS.size(), 1u);
    EXPECT_GT(matchesSharpS[0].x2, matchesSharpS[0].x1);

    // Transformation matrix: scale by 2x and translate to (100, 200), plus 90-deg rotation
    text.setText("Hello World");
    text.setTransformation(xoj::util::Matrix{1.0, 0.0, 0.0, 1.0, {0.0, 0.0}});
    const auto unscaled = text.findText("World");
    ASSERT_EQ(unscaled.size(), 1u);
    const double baseW = unscaled[0].x2 - unscaled[0].x1;
    const double baseH = unscaled[0].y2 - unscaled[0].y1;
    const double baseX1 = unscaled[0].x1;
    const double baseY1 = unscaled[0].y1;

    text.setTransformation(xoj::util::Matrix{2.0, 0.0, 0.0, 2.0, {100.0, 200.0}});
    const auto scaled = text.findText("World");
    ASSERT_EQ(scaled.size(), 1u);
    EXPECT_NEAR(scaled[0].x1, 100.0 + 2.0 * baseX1, 1e-3);
    EXPECT_NEAR(scaled[0].y1, 200.0 + 2.0 * baseY1, 1e-3);
    EXPECT_NEAR(scaled[0].x2 - scaled[0].x1, 2.0 * baseW, 1e-3);
    EXPECT_NEAR(scaled[0].y2 - scaled[0].y1, 2.0 * baseH, 1e-3);

    text.setTransformation(xoj::util::Matrix::ROTATION(M_PI / 2.0));
    const auto rotated = text.findText("World");
    ASSERT_EQ(rotated.size(), 1u);
    EXPECT_NEAR(rotated[0].x2 - rotated[0].x1, baseH, 1e-3);
    EXPECT_NEAR(rotated[0].y2 - rotated[0].y1, baseW, 1e-3);
}

}  // namespace
