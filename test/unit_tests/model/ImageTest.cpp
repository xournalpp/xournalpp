/*
 * Xournal++
 *
 * This file is part of the Xournal UnitTests
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#include <atomic>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <cairo.h>
#include <config-test.h>
#include <gtest/gtest.h>

#include "control/xml/XmlImageNode.h"
#include "control/xojfile/LoadHandler.h"
#include "control/xojfile/SaveHandler.h"
#include "control/xojfile/XmlTags.h"
#include "control/xojfile/XojExportHandler.h"
#include "model/Document.h"
#include "model/DocumentHandler.h"
#include "model/Image.h"
#include "model/Layer.h"
#include "model/PageRef.h"
#include "model/XojPage.h"
#include "util/PathUtil.h"
#include "util/raii/GObjectSPtr.h"

#include "filesystem.h"

namespace {

/// Builds a valid 2x2 2-frame animated GIF: frame 0 is solid red, frame 1 is solid blue.
std::string makeTwoFrameRedBlueGif(uint16_t delayCs = 10) {
    // 2x2 solid color LZW with minCodeSize=2 (Clear=4, c, c, code6(len 2), EOI=5)
    // Wait: simpler exact 4-pixel stream: Clear(4), c, c, code6(len=2), EOI(5):
    // 3-bit codes: 4 (100), c, c, 6 (110), 5 (101) => 15 bits = 2 bytes.
    auto make4PxBlock = [](uint8_t c) {
        const uint32_t bits =
                4U | (static_cast<uint32_t>(c) << 3U) | (static_cast<uint32_t>(c) << 6U) | (6U << 9U) | (5U << 12U);
        std::string blk;
        blk.push_back(0x02);  // min code size
        blk.push_back(0x02);  // sub-block len = 2
        blk.push_back(static_cast<char>(bits & 0xFFU));
        blk.push_back(static_cast<char>((bits >> 8U) & 0xFFU));
        blk.push_back(0x00);  // terminator
        return blk;
    };

    using namespace std::string_view_literals;
    std::string gif;
    gif += "GIF89a"sv;
    gif += "\x02\x00\x02\x00"sv;  // 2x2
    gif.push_back(static_cast<char>(0x80));
    gif.push_back(0x00);
    gif.push_back(0x00);
    // GCT: color 0 = red (255,0,0), color 1 = blue (0,0,255)
    gif += "\xFF\x00\x00\x00\x00\xFF"sv;
    // Loop extension
    gif += "\x21\xFF\x0BNETSCAPE2.0\x03\x01\x00\x00\x00"sv;

    for (uint8_t frame = 0; frame < 2; ++frame) {
        gif.push_back(0x21);
        gif.push_back(static_cast<char>(0xF9));
        gif.push_back(0x04);
        gif.push_back(0x00);
        gif.push_back(static_cast<char>(delayCs & 0xFFU));
        gif.push_back(static_cast<char>((delayCs >> 8U) & 0xFFU));
        gif.push_back(0x00);
        gif.push_back(0x00);

        gif += "\x2C\x00\x00\x00\x00\x02\x00\x02\x00\x00"sv;
        gif += make4PxBlock(frame);
    }
    gif.push_back(0x3B);
    return gif;
}

uint32_t sampleTopLeftArgb(cairo_surface_t* surf) {
    cairo_surface_flush(surf);
    const unsigned char* data = cairo_image_surface_get_data(surf);
    uint32_t px = 0;
    std::memcpy(&px, data, sizeof(px));
    return px;
}

}  // namespace

TEST(Image, testGetImageApplyOrientation) {
    auto image = Image();

    // Image width is 500px and height 130px - but has exif data saying image should be
    // rotated 90 deg CW to have correct orientation.
    std::ifstream imageFile{fs::path(GET_TESTFILE(u8"images/r90.jpg")), std::ios::binary};
    auto imageData = std::string(std::istreambuf_iterator<char>(imageFile), {});

    GdkPixbufLoader* loader = gdk_pixbuf_loader_new();
    gdk_pixbuf_loader_write(loader, reinterpret_cast<const guchar*>(imageData.c_str()), imageData.length(), nullptr);
    gdk_pixbuf_loader_close(loader, nullptr);

    GdkPixbuf* pixbuf = gdk_pixbuf_loader_get_pixbuf(loader);

    // Image size before  orientation
    auto origImageSize = xoj::util::Size<double>(gdk_pixbuf_get_width(pixbuf), gdk_pixbuf_get_height(pixbuf));
    auto rotatedImageSize = xoj::util::Size<double>(origImageSize.height, origImageSize.width);
    g_object_unref(loader);

    image.setImage(imageData);

    // getImage render the image in a cairo surface
    auto surface = image.getImage();

    // Test image now have the correct size - which is the image has been rotated.
    EXPECT_EQ(image.getNaturalSize(), rotatedImageSize);
    EXPECT_EQ(image.getNaturalSize(), xoj::util::Size<double>(130, 500));
    EXPECT_EQ(xoj::util::Size<double>(cairo_image_surface_get_width(surface.get()),
                                      cairo_image_surface_get_height(surface.get())),
              rotatedImageSize);
}

TEST(Image, lazyAnimatedGifDetectedBeforeDecodeAndClonesAreZeroCopyIndependent) {
    Image img;
    img.setImage(makeTwoFrameRedBlueGif(10));
    img.setNaturalSize({2.0, 2.0});

    // Animated flag must be known immediately without decoding pixels
    EXPECT_FALSE(img.isDecoded());
    EXPECT_TRUE(img.isAnimated());
    EXPECT_EQ(img.getImageFormatName(), "gif");
    EXPECT_EQ(img.getMimeType(), "image/gif");

    // Clone shares immutable payload without eager decode
    auto clonedElem = img.clone();
    auto* cloneImg = dynamic_cast<Image*>(clonedElem.get());
    ASSERT_NE(cloneImg, nullptr);
    EXPECT_EQ(cloneImg->getSharedData().get(), img.getSharedData().get());
    EXPECT_FALSE(cloneImg->isDecoded());
    EXPECT_TRUE(cloneImg->isAnimated());
    EXPECT_EQ(cloneImg->getImageFormatName(), "gif");

    // XmlImageNode shares payload with zero deep copy
    XmlImageNode xmlNode(xoj::xml_tags::NAMES[xoj::xml_tags::Type::IMAGE]);
    xmlNode.setImageData(img.getSharedData());
    EXPECT_GE(img.getSharedData().use_count(), 3L);

    // Advancing original does not advance clone's independent playback session
    constexpr gint64 t0 = 5'000'000;
    EXPECT_GE(img.getAnimationDelayAt(t0), 0);
    EXPECT_TRUE(img.isDecoded());
    EXPECT_FALSE(cloneImg->isDecoded());

    const auto [changed, nextDelay] = img.advanceAnimationAt(t0 + 100'000);
    EXPECT_TRUE(changed);
    EXPECT_GT(nextDelay, 0);

    // Original current frame is blue (frame 1), static frame is red (frame 0), clone starts at red (frame 0)
    const uint32_t origCurrentPx = sampleTopLeftArgb(img.getImage().get());
    const uint32_t origStaticPx = sampleTopLeftArgb(img.getStaticImage().get());
    const uint32_t clonePx = sampleTopLeftArgb(cloneImg->getImage().get());
    EXPECT_EQ(origStaticPx & 0x00FFFFFFU, 0x00FF0000U);   // Red
    EXPECT_EQ(origCurrentPx & 0x00FFFFFFU, 0x000000FFU);  // Blue
    EXPECT_EQ(clonePx & 0x00FFFFFFU, 0x00FF0000U);        // Clone still at frame 0 (Red)
}

TEST(Image, setImagePixbufAndClonePreserveFormatMetadata) {
    xoj::util::GObjectSPtr<GdkPixbuf> pb(gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 8, 8), xoj::util::adopt);
    gdk_pixbuf_fill(pb.get(), 0x112233FF);

    Image img;
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    img.setImage(pb.get());
    G_GNUC_END_IGNORE_DEPRECATIONS

    EXPECT_EQ(img.getImageFormatName(), "png");
    ASSERT_NE(img.getImageFormat(), nullptr);
    gchar* fmtName = gdk_pixbuf_format_get_name(img.getImageFormat());
    EXPECT_STREQ(fmtName, "png");
    g_free(fmtName);

    auto cloned = img.clone();
    auto* cloneImg = dynamic_cast<Image*>(cloned.get());
    ASSERT_NE(cloneImg, nullptr);
    EXPECT_EQ(cloneImg->getImageFormatName(), "png");
    ASSERT_NE(cloneImg->getImageFormat(), nullptr);
}

TEST(Image, saveHandlerSavesLazyAnimatedGifWithoutDecodingAndXojExportUsesFrameZero) {
    DocumentHandler docHandler;
    Document doc(&docHandler);
    auto page = std::make_shared<XojPage>(595.0, 842.0);
    auto* layer = page->getSelectedLayer();

    auto img = std::make_unique<Image>();
    img->setImage(makeTwoFrameRedBlueGif(10));
    img->setTransformation(xoj::util::Matrix::SCALING(10.0, 10.0));
    img->setNaturalSize({2.0, 2.0});
    const Image* imgPtr = img.get();
    layer->addElement(std::move(img));
    doc.addPage(page);

    ASSERT_FALSE(imgPtr->isDecoded());

    const fs::path xoppPath = Util::getTmpDirSubfolder() / "lazy-animated-save-test.xopp";
    fs::remove(xoppPath);
    {
        SaveHandler saver;
        saver.prepareSave(&doc, xoppPath);
        saver.saveTo(xoppPath);
    }
    EXPECT_FALSE(imgPtr->isDecoded()) << "SaveHandler must not decode lazy images with known naturalSize";

    auto reloaded = LoadHandler{}.loadDocument(xoppPath);
    fs::remove(xoppPath);
    ASSERT_TRUE(reloaded);
    ASSERT_EQ(reloaded->getPageCount(), 1U);
    const auto* reloadedImg =
            dynamic_cast<const Image*>(reloaded->getPage(0)->getLayersView()[0]->getElementsView()[0]);
    ASSERT_NE(reloadedImg, nullptr);
    EXPECT_FALSE(reloadedImg->isDecoded());
    EXPECT_TRUE(reloadedImg->isAnimated());
    EXPECT_EQ(reloadedImg->getNaturalSize(), (xoj::util::Size<double>{2.0, 2.0}));

    // Advance animated image to frame 1 (blue), then verify XojExportHandler deterministically exports frame 0 (red)
    constexpr gint64 t0 = 10'000'000;
    EXPECT_GE(imgPtr->getAnimationDelayAt(t0), 0);
    const auto [changed, delay] = imgPtr->advanceAnimationAt(t0 + 100'000);
    ASSERT_TRUE(changed);
    EXPECT_GT(delay, 0);
    ASSERT_EQ(sampleTopLeftArgb(imgPtr->getImage().get()) & 0x00FFFFFFU, 0x000000FFU);

    const fs::path xojPath = Util::getTmpDirSubfolder() / "deterministic-frame0-export.xoj";
    fs::remove(xojPath);
    {
        XojExportHandler exporter;
        exporter.prepareSave(&doc, xojPath);
        exporter.saveTo(xojPath);
    }
    auto exported = LoadHandler{}.loadDocument(xojPath);
    fs::remove(xojPath);
    ASSERT_TRUE(exported);
    const auto* exportedImg =
            dynamic_cast<const Image*>(exported->getPage(0)->getLayersView()[0]->getElementsView()[0]);
    ASSERT_NE(exportedImg, nullptr);
    EXPECT_EQ(exportedImg->getImageFormatName(), "png");
    EXPECT_EQ(sampleTopLeftArgb(exportedImg->getImage().get()) & 0x00FFFFFFU, 0x00FF0000U);
}

TEST(Image, concurrentLazyBoundsAndNaturalSizeAreThreadSafe) {
    Image img;
    img.setImage(makeTwoFrameRedBlueGif(10));
    img.setTransformation({2.0, 0.0, 0.0, 3.0, {10.0, 20.0}});

    std::atomic<bool> start{false};
    std::vector<std::thread> threads;
    std::vector<xoj::util::Rectangle<double>> boxes(4);
    std::vector<xoj::util::Size<double>> sizes(4);

    for (size_t i = 0; i < 4; ++i) {
        threads.emplace_back([&, i]() {
            while (!start.load(std::memory_order_acquire)) {}
            boxes[i] = img.getBoundingBox();
            sizes[i] = img.getNaturalSize();
        });
    }
    start.store(true, std::memory_order_release);
    for (auto& t: threads) {
        t.join();
    }

    for (size_t i = 0; i < 4; ++i) {
        EXPECT_EQ(boxes[i], (xoj::util::Rectangle<double>{10.0, 20.0, 4.0, 6.0}));
        EXPECT_EQ(sizes[i], (xoj::util::Size<double>{2.0, 2.0}));
    }
}
