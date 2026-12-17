/*
 * Xournal++
 *
 * Unit tests for ImageCodec probe, format registry, memory caps, and monotonic animation playback
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "model/ImageCodec.h"

namespace {

void appendLE16(std::string& out, uint16_t v) {
    out.push_back(static_cast<char>(v & 0xFFU));
    out.push_back(static_cast<char>((v >> 8) & 0xFFU));
}

void appendLE32(std::string& out, uint32_t v) {
    out.push_back(static_cast<char>(v & 0xFFU));
    out.push_back(static_cast<char>((v >> 8) & 0xFFU));
    out.push_back(static_cast<char>((v >> 16) & 0xFFU));
    out.push_back(static_cast<char>((v >> 24) & 0xFFU));
}

void appendBE32(std::string& out, uint32_t v) {
    out.push_back(static_cast<char>((v >> 24) & 0xFFU));
    out.push_back(static_cast<char>((v >> 16) & 0xFFU));
    out.push_back(static_cast<char>((v >> 8) & 0xFFU));
    out.push_back(static_cast<char>(v & 0xFFU));
}

/// Encodes `pixelCount` identical pixels of palette index `colorIndex` (0 or 1) into GIF LZW sub-blocks.
void appendSolidGifImageData(std::string& out, uint64_t pixelCount, uint8_t colorIndex) {
    out.push_back(0x02);  // LZW minimum code size = 2

    std::vector<uint8_t> encoded;
    uint32_t bitBuf = 0;
    int bitCount = 0;
    auto emitCode = [&](uint16_t code, int width) {
        bitBuf |= (static_cast<uint32_t>(code) << bitCount);
        bitCount += width;
        while (bitCount >= 8) {
            encoded.push_back(static_cast<uint8_t>(bitBuf & 0xFFU));
            bitBuf >>= 8;
            bitCount -= 8;
        }
    };

    int codeWidth = 3;
    uint16_t nextCode = 6;
    emitCode(4, codeWidth);  // Clear code

    if (pixelCount > 0) {
        emitCode(colorIndex, codeWidth);
        uint64_t prevLen = 1;
        std::vector<uint16_t> codeForLen{0, colorIndex};  // codeForLen[1] = colorIndex
        uint64_t rem = pixelCount - 1;
        while (rem > 0) {
            const uint64_t maxLen = codeForLen.size() - 1;
            const uint64_t take = std::min(rem, maxLen);
            emitCode(codeForLen[take], codeWidth);
            rem -= take;
            if (rem == 0) {
                break;
            }
            if (nextCode < 4095) {
                const uint64_t newLen = prevLen + 1;
                if (newLen >= codeForLen.size()) {
                    codeForLen.resize(newLen + 1, 0);
                }
                if (codeForLen[newLen] == 0) {
                    codeForLen[newLen] = nextCode;
                }
                prevLen = take;
                ++nextCode;
                if (nextCode == (1U << codeWidth) && codeWidth < 12) {
                    ++codeWidth;
                }
            } else {
                emitCode(4, codeWidth);  // Clear
                codeWidth = 3;
                nextCode = 6;
                codeForLen.assign({0, colorIndex});
                emitCode(colorIndex, codeWidth);
                prevLen = 1;
                --rem;
            }
        }
    }
    emitCode(5, codeWidth);  // EOI
    if (bitCount > 0) {
        encoded.push_back(static_cast<uint8_t>(bitBuf & 0xFFU));
    }

    size_t pos = 0;
    while (pos < encoded.size()) {
        const uint8_t chunk = static_cast<uint8_t>(std::min<size_t>(255, encoded.size() - pos));
        out.push_back(static_cast<char>(chunk));
        out.append(reinterpret_cast<const char*>(encoded.data() + pos), chunk);
        pos += chunk;
    }
    out.push_back(0x00);  // Sub-block terminator
}

std::string makeTestGifWithLogicalAndFrameSizes(uint16_t logicalW, uint16_t logicalH, uint16_t frameW, uint16_t frameH,
                                                size_t frameCount, uint16_t delayCs = 10) {
    using namespace std::string_view_literals;
    std::string gif;
    gif += "GIF89a";
    appendLE16(gif, logicalW);
    appendLE16(gif, logicalH);
    gif.push_back(static_cast<char>(0x80));  // GCT present, 2 colors
    gif.push_back(0x00);
    gif.push_back(0x00);
    // GCT: color 0 = red, color 1 = blue
    gif.push_back(static_cast<char>(0xFF));
    gif.push_back(0x00);
    gif.push_back(0x00);
    gif.push_back(0x00);
    gif.push_back(0x00);
    gif.push_back(static_cast<char>(0xFF));

    if (frameCount > 1) {
        // NETSCAPE2.0 looping application extension
        gif += "\x21\xFF\x0BNETSCAPE2.0\x03\x01\x00\x00\x00"sv;
    }

    for (size_t i = 0; i < frameCount; ++i) {
        // Graphic Control Extension
        gif.push_back(0x21);
        gif.push_back(static_cast<char>(0xF9));
        gif.push_back(0x04);
        gif.push_back(0x00);
        appendLE16(gif, delayCs);
        gif.push_back(0x00);
        gif.push_back(0x00);

        // Frame 0 uses logicalW x logicalH when logicalW/H are small? Caller controls frameW/frameH;
        // for crafted-bypass tests, frame 0 can be 1x1 while frames 1..N are oversized, or all frameW x frameH.
        const uint16_t w = (i == 0 && logicalW > 0 && logicalH > 0 && (logicalW < frameW || logicalH < frameH)) ?
                                   logicalW :
                                   frameW;
        const uint16_t h = (i == 0 && logicalW > 0 && logicalH > 0 && (logicalW < frameW || logicalH < frameH)) ?
                                   logicalH :
                                   frameH;
        gif.push_back(0x2C);
        appendLE16(gif, 0);
        appendLE16(gif, 0);
        appendLE16(gif, w);
        appendLE16(gif, h);
        gif.push_back(0x00);

        const uint64_t pixels = static_cast<uint64_t>(w) * static_cast<uint64_t>(h);
        appendSolidGifImageData(gif, pixels, static_cast<uint8_t>(i % 2));
    }

    gif.push_back(0x3B);  // Trailer
    return gif;
}

std::string makeTestGif(uint16_t width, uint16_t height, size_t frameCount, uint16_t delayCs = 10) {
    return makeTestGifWithLogicalAndFrameSizes(width, height, width, height, frameCount, delayCs);
}

std::string makeMinimalPngHeader(uint32_t width, uint32_t height, uint32_t apngFrames = 0) {
    std::string png = "\x89PNG\r\n\x1a\n";
    // IHDR
    appendBE32(png, 13);
    png += "IHDR";
    appendBE32(png, width);
    appendBE32(png, height);
    png.append(5, '\x08');
    appendBE32(png, 0);  // dummy CRC

    if (apngFrames > 0) {
        appendBE32(png, 8);
        png += "acTL";
        appendBE32(png, apngFrames);
        appendBE32(png, 0);
        appendBE32(png, 0);
    }

    appendBE32(png, 0);
    png += "IDAT";
    appendBE32(png, 0);
    return png;
}

std::string makeMinimalWebp(uint32_t width, uint32_t height, bool animated) {
    std::string webp = "RIFF";
    appendLE32(webp, 4 + 18 + (animated ? 14 : 0));
    webp += "WEBP";
    webp += "VP8X";
    appendLE32(webp, 10);
    webp.push_back(animated ? 0x02 : 0x00);
    webp.append(3, '\x00');
    const uint32_t wMinus1 = width - 1;
    const uint32_t hMinus1 = height - 1;
    webp.push_back(static_cast<char>(wMinus1 & 0xFFU));
    webp.push_back(static_cast<char>((wMinus1 >> 8) & 0xFFU));
    webp.push_back(static_cast<char>((wMinus1 >> 16) & 0xFFU));
    webp.push_back(static_cast<char>(hMinus1 & 0xFFU));
    webp.push_back(static_cast<char>((hMinus1 >> 8) & 0xFFU));
    webp.push_back(static_cast<char>((hMinus1 >> 16) & 0xFFU));
    if (animated) {
        webp += "ANIM";
        appendLE32(webp, 6);
        webp.append(6, '\x00');
    }
    return webp;
}

}  // namespace

TEST(ImageCodec, registryLookupsAreCaseInsensitiveAndUnified) {
    auto gifByMime = xoj::media::findFormatByMime("IMAGE/GIF; charset=binary");
    ASSERT_TRUE(gifByMime.has_value());
    EXPECT_EQ(gifByMime->format, xoj::media::ImageFormat::Gif);
    EXPECT_EQ(gifByMime->name, "gif");

    auto jpgByExt = xoj::media::findFormatByExtension("photo.JPEG");
    ASSERT_TRUE(jpgByExt.has_value());
    EXPECT_EQ(jpgByExt->format, xoj::media::ImageFormat::Jpeg);
    EXPECT_EQ(jpgByExt->mimeType, "image/jpeg");

    auto webpByExt = xoj::media::findFormatByExtension("/tmp/anim.WebP");
    ASSERT_TRUE(webpByExt.has_value());
    EXPECT_EQ(webpByExt->format, xoj::media::ImageFormat::Webp);

    EXPECT_TRUE(xoj::media::isSupportedImageExtension("clip.PNG"));
    EXPECT_TRUE(xoj::media::isSupportedImageExtension("clip.gif"));
    EXPECT_TRUE(xoj::media::isSupportedImageExtension("clip.webp"));
    EXPECT_FALSE(xoj::media::isSupportedImageExtension("notes.txt"));
    EXPECT_FALSE(xoj::media::isSupportedImageExtension(""));
}

TEST(ImageCodec, probeDetectsFormatsAndAnimationWithoutDecoding) {
    // Empty / unknown
    EXPECT_FALSE(xoj::media::probeEncodedImage("").isKnown());
    EXPECT_FALSE(xoj::media::probeEncodedImage("not an image").isKnown());

    // Static GIF vs animated GIF
    const auto staticGif = makeTestGif(16, 12, 1);
    const auto staticGifInfo = xoj::media::probeEncodedImage(staticGif);
    EXPECT_EQ(staticGifInfo.format, xoj::media::ImageFormat::Gif);
    EXPECT_EQ(staticGifInfo.formatName, "gif");
    EXPECT_EQ(staticGifInfo.mimeType, "image/gif");
    EXPECT_FALSE(staticGifInfo.isAnimated);
    EXPECT_EQ(staticGifInfo.width, 16U);
    EXPECT_EQ(staticGifInfo.height, 12U);

    const auto animGif = makeTestGif(24, 18, 3);
    const auto animGifInfo = xoj::media::probeEncodedImage(animGif);
    EXPECT_EQ(animGifInfo.format, xoj::media::ImageFormat::Gif);
    EXPECT_TRUE(animGifInfo.isAnimated);
    EXPECT_EQ(animGifInfo.width, 24U);
    EXPECT_EQ(animGifInfo.height, 18U);

    // Truncated GIF must not crash or read out of bounds
    const auto truncatedGif = animGif.substr(0, 22);
    const auto truncInfo = xoj::media::probeEncodedImage(truncatedGif);
    EXPECT_EQ(truncInfo.format, xoj::media::ImageFormat::Gif);
    EXPECT_FALSE(truncInfo.isAnimated);

    // PNG vs APNG
    const auto pngInfo = xoj::media::probeEncodedImage(makeMinimalPngHeader(64, 32, 0));
    EXPECT_EQ(pngInfo.format, xoj::media::ImageFormat::Png);
    EXPECT_EQ(pngInfo.mimeType, "image/png");
    EXPECT_FALSE(pngInfo.isAnimated);
    EXPECT_EQ(pngInfo.width, 64U);
    EXPECT_EQ(pngInfo.height, 32U);

    const auto apng1Info = xoj::media::probeEncodedImage(makeMinimalPngHeader(64, 32, 1));
    EXPECT_EQ(apng1Info.format, xoj::media::ImageFormat::Png);
    EXPECT_FALSE(apng1Info.isAnimated);

    const auto apng3Info = xoj::media::probeEncodedImage(makeMinimalPngHeader(64, 32, 3));
    EXPECT_EQ(apng3Info.format, xoj::media::ImageFormat::Png);
    EXPECT_EQ(apng3Info.mimeType, "image/apng");
    EXPECT_TRUE(apng3Info.isAnimated);

    // WebP static vs animated
    const auto webpStatic = xoj::media::probeEncodedImage(makeMinimalWebp(100, 50, false));
    EXPECT_EQ(webpStatic.format, xoj::media::ImageFormat::Webp);
    EXPECT_EQ(webpStatic.mimeType, "image/webp");
    EXPECT_FALSE(webpStatic.isAnimated);
    EXPECT_EQ(webpStatic.width, 100U);
    EXPECT_EQ(webpStatic.height, 50U);

    const auto webpAnim = xoj::media::probeEncodedImage(makeMinimalWebp(100, 50, true));
    EXPECT_EQ(webpAnim.format, xoj::media::ImageFormat::Webp);
    EXPECT_TRUE(webpAnim.isAnimated);

    // JPEG, BMP, SVG
    using namespace std::string_view_literals;
    const auto jpgInfo = xoj::media::probeEncodedImage("\xFF\xD8\xFF\xE0\x00\x10JFIF"sv);
    EXPECT_EQ(jpgInfo.format, xoj::media::ImageFormat::Jpeg);
    EXPECT_EQ(jpgInfo.mimeType, "image/jpeg");

    std::string bmp(26, '\0');
    bmp[0] = 'B';
    bmp[1] = 'M';
    const auto bmpInfo = xoj::media::probeEncodedImage(bmp);
    EXPECT_EQ(bmpInfo.format, xoj::media::ImageFormat::Bmp);

    const auto svgInfo =
            xoj::media::probeEncodedImage("  <?xml version=\"1.0\"?><svg xmlns=\"http://www.w3.org/2000/svg\"/>");
    EXPECT_EQ(svgInfo.format, xoj::media::ImageFormat::Svg);
    EXPECT_EQ(svgInfo.mimeType, "image/svg+xml");
}

TEST(ImageCodec, zeroFrameAndCorruptImagesFailSafelyWithoutAbort) {
    // 0-frame GIF: valid header + LSD + trailer, zero image descriptors
    const auto zeroFrameGif = std::make_shared<const std::string>(makeTestGif(4, 4, 0));
    const auto zeroProbe = xoj::media::probeEncodedImage(*zeroFrameGif);
    const auto zeroRes = xoj::media::decodeEncodedImage(zeroFrameGif, zeroProbe);
    EXPECT_TRUE(zeroRes.error.has_value());
    EXPECT_EQ(zeroRes.firstFrame.get(), nullptr);

    // Corrupt bytes
    const auto corrupt = std::make_shared<const std::string>("GIF89a\x04\x00\x04\x00\x00\x00\x00garbage");
    const auto corruptRes = xoj::media::decodeEncodedImage(corrupt, xoj::media::probeEncodedImage(*corrupt));
    EXPECT_TRUE(corruptRes.error.has_value());
    EXPECT_EQ(corruptRes.firstFrame.get(), nullptr);
}

TEST(ImageCodec, oversizedMultiFrameGifDegradesSafelyToStaticFirstFrame) {
    // 20 frames of 1000x1000 => ~80 MB uncompressed (> 64 MiB default budget)
    const auto hugeAnim = std::make_shared<const std::string>(makeTestGif(1000, 1000, 20, 10));
    const auto probe = xoj::media::probeEncodedImage(*hugeAnim);
    ASSERT_TRUE(probe.isAnimated);

    const auto res = xoj::media::decodeEncodedImage(hugeAnim, probe);
    EXPECT_FALSE(res.error.has_value()) << (res.error ? *res.error : "");
    ASSERT_NE(res.firstFrame.get(), nullptr);
    EXPECT_EQ(res.animationSession, nullptr) << "Oversized multi-frame GIF should degrade to static first frame";
    EXPECT_EQ(cairo_image_surface_get_width(res.firstFrame.get()), 1000);
    EXPECT_EQ(cairo_image_surface_get_height(res.firstFrame.get()), 1000);
}

TEST(ImageCodec, smallLogicalScreenWithOversizedFrameDescriptorsCannotBypassBudget) {
    // 1x1 logical screen with frame 0 = 1x1 and frames 1..5 = 2000x2000 (5 frames * 16MB > 64 MiB).
    const auto crafted =
            std::make_shared<const std::string>(makeTestGifWithLogicalAndFrameSizes(1, 1, 2000, 2000, 6, 10));
    const auto probe = xoj::media::probeEncodedImage(*crafted);
    ASSERT_TRUE(probe.isAnimated);
    EXPECT_EQ(probe.width, 1U);
    EXPECT_EQ(probe.height, 1U);

    const auto res = xoj::media::decodeEncodedImage(crafted, probe);
    EXPECT_FALSE(res.error.has_value()) << (res.error ? *res.error : "");
    ASSERT_NE(res.firstFrame.get(), nullptr);
    EXPECT_EQ(res.animationSession, nullptr)
            << "1x1 LSD multi-frame GIF with oversized frame descriptors must degrade to static first frame";
    EXPECT_EQ(cairo_image_surface_get_width(res.firstFrame.get()), 1);
    EXPECT_EQ(cairo_image_surface_get_height(res.firstFrame.get()), 1);
}

TEST(ImageCodec, animationSessionUsesSingleMonotonicClockAndNeverSpinsZeroDelay) {
    const auto animGif = std::make_shared<const std::string>(makeTestGif(4, 4, 2, 10));  // 100ms per frame
    const auto probe = xoj::media::probeEncodedImage(*animGif);
    ASSERT_TRUE(probe.isAnimated);

    constexpr gint64 t0 = 1'000'000;
    const auto res = xoj::media::decodeEncodedImage(animGif, probe, xoj::media::DEFAULT_MAX_SINGLE_FRAME_PIXELS,
                                                    xoj::media::DEFAULT_MAX_ANIMATION_BYTES, t0);
    ASSERT_FALSE(res.error.has_value());
    ASSERT_NE(res.animationSession, nullptr);
    ASSERT_NE(res.firstFrame.get(), nullptr);

    // Early wakeup at t0 + 50ms: does not change frame, returns ~50ms
    const auto [changedEarly, delayEarly] = res.animationSession->advance(t0 + 50'000);
    EXPECT_FALSE(changedEarly);
    EXPECT_GT(delayEarly, 0);
    EXPECT_LE(delayEarly, 50);

    // Exact deadline at t0 + 100ms: advances to frame 1 on monotonic clock!
    const auto [changedDue, delayDue] = res.animationSession->advance(t0 + 100'000);
    EXPECT_TRUE(changedDue);
    EXPECT_GT(delayDue, 0);

    // Deterministic first frame stays untouched even after advancing
    EXPECT_EQ(res.animationSession->getFirstFrame().get(), res.firstFrame.get());
    EXPECT_NE(res.animationSession->getCurrentFrame().get(), res.firstFrame.get());
}
