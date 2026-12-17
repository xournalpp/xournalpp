/*
 * Xournal++
 *
 * Phase D3 unit tests for buffered XML writes, single-pass Recolor,
 * thumbnailer bounds/XDG parsing, and hot util perf & safety fixes
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <cairo.h>
#include <glib.h>
#include <gtest/gtest.h>

#include "control/xml/XmlPointNode.h"
#include "control/xojfile/SaveHandler.h"
#include "model/Point.h"
#include "model/Stroke.h"
#include "util/Color.h"
#include "util/ElementRange.h"
#include "util/GtkUtil.h"
#include "util/OutputStream.h"
#include "util/PathUtil.h"
#include "util/Recolor.h"
#include "util/Util.h"
#include "util/logger/Logger.h"
#include "util/raii/CStringWrapper.h"
#include "util/raii/CairoWrappers.h"
#include "xoj-preview-extractor/ThumbnailerHelpers.h"

#include "filesystem.h"

namespace {

using namespace std::string_view_literals;

class TestSaveHandler final: public SaveHandler {
public:
    using SaveHandler::visitStroke;
};

class MemoryOutputStream final: public OutputStream {
public:
    void write(const char* data, size_t len) override {
        if (data && len > 0) {
            buffer.append(data, len);
        }
        ++writeCalls;
    }
    void close() override {}

    std::string buffer;
    size_t writeCalls = 0;
};

std::string formatCoordGlib(double val) {
    std::array<char, G_ASCII_DTOSTR_BUF_SIZE> buf{};
    g_ascii_formatd(buf.data(), G_ASCII_DTOSTR_BUF_SIZE, Util::PRECISION_FORMAT_STRING, val);
    return buf.data();
}

uint32_t referenceCairoThreePass(const Recolor& recolor, uint32_t premulPx) {
    xoj::util::CairoSurfaceSPtr surf(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1), xoj::util::adopt);
    *reinterpret_cast<uint32_t*>(cairo_image_surface_get_data(surf.get())) = premulPx;
    cairo_surface_mark_dirty(surf.get());

    xoj::util::CairoSPtr cr(cairo_create(surf.get()), xoj::util::adopt);
    const ColorU8 light = recolor.getLight();
    const ColorU8 dark = recolor.getDark();
    const ColorU8 ref{
            static_cast<uint8_t>(light.red < dark.red ? 255 : 0),
            static_cast<uint8_t>(light.green < dark.green ? 255 : 0),
            static_cast<uint8_t>(light.blue < dark.blue ? 255 : 0),
    };
    const ColorU8 diff{
            static_cast<uint8_t>(std::abs(static_cast<int>(dark.red) - static_cast<int>(light.red))),
            static_cast<uint8_t>(std::abs(static_cast<int>(dark.green) - static_cast<int>(light.green))),
            static_cast<uint8_t>(std::abs(static_cast<int>(dark.blue) - static_cast<int>(light.blue))),
    };
    const ColorU8 off{std::min(dark.red, light.red), std::min(dark.green, light.green),
                      std::min(dark.blue, light.blue)};

    if (ref.red != 0 || ref.green != 0 || ref.blue != 0) {
        cairo_set_operator(cr.get(), CAIRO_OPERATOR_DIFFERENCE);
        Util::cairo_set_source_rgbi(cr.get(), ref);
        cairo_paint(cr.get());
    }
    if (diff.red != 255 || diff.green != 255 || diff.blue != 255) {
        cairo_set_operator(cr.get(), CAIRO_OPERATOR_MULTIPLY);
        Util::cairo_set_source_rgbi(cr.get(), diff);
        cairo_paint(cr.get());
    }
    if (off.red != 0 || off.green != 0 || off.blue != 0) {
        cairo_set_operator(cr.get(), CAIRO_OPERATOR_ADD);
        Util::cairo_set_source_rgbi(cr.get(), off);
        cairo_paint(cr.get());
    }
    cairo_surface_flush(surf.get());
    return *reinterpret_cast<const uint32_t*>(cairo_image_surface_get_data(surf.get()));
}

}  // namespace

TEST(PhaseD3UtilBuildPerf, xmlPointNodeBufferedWriteMatchesExactOutput) {
    // 1. Empty points (must not crash or emit dangling spaces)
    {
        XmlPointNode node(u8"stroke"sv);
        node.setAttrib(u8"tool", "pen");
        MemoryOutputStream out;
        node.writeOut(&out);
        EXPECT_EQ(out.buffer, "<stroke tool=\"pen\"></stroke>\n");
    }

    // 2. Single point
    {
        XmlPointNode node(u8"stroke"sv);
        node.setAttrib(u8"tool", "pen");
        node.setPoints({Point(12.5, 34.25)});
        MemoryOutputStream out;
        node.writeOut(&out);
        EXPECT_EQ(out.buffer, "<stroke tool=\"pen\">12.5 34.25</stroke>\n");
    }

    // 3. Constant-width multi-chunk stroke (> 16 KiB to exercise chunk flushing)
    {
        Stroke s;
        s.setToolType(StrokeTool::PEN);
        s.setColor(Colors::black);
        s.setWidth(2.5);
        std::vector<Point> pts;
        pts.reserve(1500);
        std::string expectedCoords;
        for (int i = 0; i < 1500; ++i) {
            const double x = 0.00012345 + static_cast<double>(i) * 1.375;
            const double y = 9876.54321 - static_cast<double>(i) * 0.25;
            pts.emplace_back(x, y);
            if (i > 0) {
                expectedCoords.push_back(' ');
            }
            expectedCoords += formatCoordGlib(x) + " " + formatCoordGlib(y);
        }
        s.setPointVector(pts);

        XmlPointNode node(u8"stroke"sv);
        TestSaveHandler saver;
        saver.visitStroke(&node, &s);

        MemoryOutputStream out;
        node.writeOut(&out);

        const std::string expectedXml = "<stroke tool=\"pen\" color=\"#000000ff\" width=\"2.5\" capStyle=\"round\">" +
                                        expectedCoords + "</stroke>\n";
        EXPECT_EQ(out.buffer, expectedXml);
        // Header + 4 attributes + closing tag (~22 writes) + ~2 chunk flushes for 1500 points (vs 6000+ unbuffered)
        EXPECT_LT(out.writeCalls, 40U);
    }

    // 4. Variable-width stroke
    {
        Stroke s;
        s.setToolType(StrokeTool::PEN);
        s.setColor(Colors::red);
        s.setWidth(1.5);
        s.setPointVector({Point(1.0, 2.0, 0.5), Point(3.0, 4.0, 0.8), Point(5.0, 6.0, Point::NO_PRESSURE)});

        XmlPointNode node(u8"stroke"sv);
        TestSaveHandler saver;
        saver.visitStroke(&node, &s);

        MemoryOutputStream out;
        node.writeOut(&out);

        const std::string expectedXml =
                "<stroke tool=\"pen\" color=\"#ff0000ff\" width=\"1.5 0.5 0.8\" capStyle=\"round\">"
                "1 2 3 4 5 6</stroke>\n";
        EXPECT_EQ(out.buffer, expectedXml);
    }
}

TEST(PhaseD3UtilBuildPerf, recolorSinglePassMatchesThreePassAcrossOpaqueTransparentAndClipped) {
    const std::vector<Recolor> palettes{
            Recolor(ColorU8{245, 240, 230}, ColorU8{20, 30, 40}),
            Recolor(ColorU8{0x1e, 0x1e, 0x2e}, ColorU8{0xe6, 0xe6, 0xee}),
            Recolor(ColorU8{20, 240, 128}, ColorU8{220, 30, 128}),
            Recolor(ColorU8{255, 255, 255}, ColorU8{0, 0, 0}),
            Recolor(ColorU8{0, 0, 0}, ColorU8{255, 255, 255}),
            Recolor(ColorU8{255, 255, 255}, ColorU8{0, 0, 1}),
    };

    const std::vector<uint32_t> testPixels{
            0x00000000U,  // fully transparent
            0x40402010U,  // 25% alpha premultiplied
            0x80402010U,  // 50% alpha premultiplied
            0xc0906030U,  // 75% alpha premultiplied
            0xff000000U,  // opaque black
            0xffffffffU,  // opaque white
            0xff804020U,  // opaque color
    };

    for (const auto& palette: palettes) {
        for (const uint32_t srcPx: testPixels) {
            const uint32_t expectedPx = referenceCairoThreePass(palette, srcPx);

            // Surface with 2x device scale, device offset, translate, scale, and sub-rect clip
            xoj::util::CairoSurfaceSPtr surf(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 8, 8), xoj::util::adopt);
            auto* data = reinterpret_cast<uint32_t*>(cairo_image_surface_get_data(surf.get()));
            std::fill_n(data, 64, srcPx);
            cairo_surface_mark_dirty(surf.get());

            cairo_surface_set_device_scale(surf.get(), 2.0, 2.0);
            cairo_surface_set_device_offset(surf.get(), 2.0, 2.0);

            xoj::util::CairoSPtr cr(cairo_create(surf.get()), xoj::util::adopt);
            cairo_translate(cr.get(), 1.0, 1.0);
            cairo_scale(cr.get(), 0.5, 0.5);
            // User rect (0,0,2,2) -> device (1,1)->(2,2) -> pixels (4,4)->(6,6)
            cairo_rectangle(cr.get(), 0.0, 0.0, 2.0, 2.0);
            cairo_clip(cr.get());

            palette.recolorCurrentCairoRegion(cr.get());
            cairo_surface_flush(surf.get());

            for (int y = 0; y < 8; ++y) {
                for (int x = 0; x < 8; ++x) {
                    const uint32_t actualPx = data[y * 8 + x];
                    if (x >= 4 && x < 6 && y >= 4 && y < 6) {
                        for (int shift: {0, 8, 16}) {
                            const int a = static_cast<int>((actualPx >> shift) & 0xffU);
                            const int e = static_cast<int>((expectedPx >> shift) & 0xffU);
                            EXPECT_LE(std::abs(a - e), 1);
                        }
                        EXPECT_EQ((actualPx >> 24) & 0xffU, (expectedPx >> 24) & 0xffU);
                    } else {
                        EXPECT_EQ(actualPx, srcPx) << "Pixel outside clip (" << x << "," << y << ") modified";
                    }
                }
            }
        }
    }
}

TEST(PhaseD3UtilBuildPerf, elementRangeParsesEdgesAndRejectsOverflow) {
    auto res = ElementRange::parse(" 1 ; 2 - : -3 , 4 - 5 , - , 7,", 10);
    ASSERT_EQ(res.size(), 6U);
    EXPECT_EQ(res[0].first, 0U);
    EXPECT_EQ(res[0].last, 0U);
    EXPECT_EQ(res[1].first, 1U);
    EXPECT_EQ(res[1].last, 9U);
    EXPECT_EQ(res[2].first, 0U);
    EXPECT_EQ(res[2].last, 2U);
    EXPECT_EQ(res[3].first, 3U);
    EXPECT_EQ(res[3].last, 4U);
    EXPECT_EQ(res[4].first, 0U);
    EXPECT_EQ(res[4].last, 9U);
    EXPECT_EQ(res[5].first, 6U);
    EXPECT_EQ(res[5].last, 6U);

    // Overflowing integers must throw invalid_argument (not silently parse as 0!)
    EXPECT_THROW(ElementRange::parse("999999999999999999999999999999", 10), std::invalid_argument);
    EXPECT_THROW(ElementRange::parse("1-999999999999999999999999999999", 10), std::invalid_argument);
    EXPECT_THROW(ElementRange::parse("999999999999999999999999999999-1", 10), std::invalid_argument);
    EXPECT_THROW(ElementRange::parse("1--2", 10), std::invalid_argument);
    EXPECT_THROW(ElementRange::parse("+1", 10), std::invalid_argument);
    EXPECT_THROW(ElementRange::parse("1, , 2", 10), std::invalid_argument);
    EXPECT_THROW(ElementRange::parse(",1", 10), std::invalid_argument);
}

TEST(PhaseD3UtilBuildPerf, colorHexClampingAndStreamRoundTrip) {
    EXPECT_EQ(Util::rgb_to_hex_string(Color{0x00000000U}), "#000000");
    EXPECT_EQ(Util::rgb_to_hex_string(Color{0xff010a0fU}), "#010a0f");
    EXPECT_EQ(Util::rgb_to_hex_string(Color{0x12abcdefU}), "#abcdef");
    EXPECT_EQ(Util::rgb_to_hex_string(Color{0xffffffffU}), "#ffffff");

    EXPECT_EQ(Util::floatToUIntColor(-1.0), 0U);
    EXPECT_EQ(Util::floatToUIntColor(0.0), 0U);
    EXPECT_EQ(Util::floatToUIntColor(1.0), 255U);
    EXPECT_EQ(Util::floatToUIntColor(2.5), 255U);
    EXPECT_EQ(Util::floatToUIntColor(std::numeric_limits<double>::quiet_NaN()), 0U);

    const GdkRGBA oob{-0.5f, 1.5f, std::numeric_limits<float>::quiet_NaN(), 2.0f};
    const Color c = Util::GdkRGBA_to_argb(oob);
    EXPECT_EQ(c.red, 0U);
    EXPECT_EQ(c.green, 255U);
    EXPECT_EQ(c.blue, 0U);
    EXPECT_EQ(c.alpha, 255U);

    const ColorU16 c16 = Util::GdkRGBA_to_ColorU16(oob);
    EXPECT_EQ(c16.red, 0U);
    EXPECT_EQ(c16.green, 65535U);
    EXPECT_EQ(c16.blue, 0U);
    EXPECT_EQ(c16.alpha, 65535U);

    const ColorU16 streamIn{123, 4567, 8910, 65535};
    std::stringstream ss;
    ss << streamIn;
    ColorU16 streamOut{};
    ss >> streamOut;
    EXPECT_EQ(streamOut.red, streamIn.red);
    EXPECT_EQ(streamOut.green, streamIn.green);
    EXPECT_EQ(streamOut.blue, streamIn.blue);
    EXPECT_EQ(streamOut.alpha, streamIn.alpha);
}

TEST(PhaseD3UtilBuildPerf, pathUtilSecureTmpSafeRenameAndGettextNullGuard) {
    const fs::path tmpDir = Util::getTmpDirSubfolder("phase_d3_test");
    ASSERT_TRUE(fs::exists(tmpDir));
    const std::string tmpStr = tmpDir.string();
    EXPECT_EQ(tmpStr.find("xournalpp-" + std::to_string(Util::getPid())), std::string::npos);

#ifndef _WIN32
    const fs::perms rootPerms = fs::status(tmpDir.parent_path()).permissions() & fs::perms::mask;
    EXPECT_EQ(rootPerms, fs::perms::owner_all);
#endif

    // safeRenameFile: missing source must preserve destination `to`
    const fs::path dst = tmpDir / "dest.txt";
    {
        std::ofstream ofs(dst);
        ofs << "original-content";
    }
    const fs::path missingSrc = tmpDir / "missing.txt";
    EXPECT_FALSE(Util::safeRenameFile(missingSrc, dst));
    ASSERT_TRUE(fs::exists(dst));
    {
        std::ifstream ifs(dst);
        std::string content;
        std::getline(ifs, content);
        EXPECT_EQ(content, "original-content");
    }

    // safeRenameFile: directory source must preserve destination `to`
    const fs::path dirSrc = tmpDir / "subdir";
    fs::create_directories(dirSrc);
    EXPECT_FALSE(Util::safeRenameFile(dirSrc, dst));
    EXPECT_TRUE(fs::exists(dst));

    // safeRenameFile: valid source replaces destination `to` cleanly
    const fs::path validSrc = tmpDir / "source.txt";
    {
        std::ofstream ofs(validSrc);
        ofs << "updated-content";
    }
    EXPECT_TRUE(Util::safeRenameFile(validSrc, dst));
    EXPECT_FALSE(fs::exists(validSrc));
    ASSERT_TRUE(fs::exists(dst));
    {
        std::ifstream ifs(dst);
        std::string content;
        std::getline(ifs, content);
        EXPECT_EQ(content, "updated-content");
    }

    // getGettextFilepath handles unset TEXTDOMAINDIR safely
    const char* prevTextDomain = g_getenv("TEXTDOMAINDIR");
    std::string savedTextDomain = prevTextDomain ? prevTextDomain : "";
    g_unsetenv("TEXTDOMAINDIR");
    const fs::path fallback("/tmp/fallback-locale");
    EXPECT_EQ(Util::getGettextFilepath(fallback), fallback);
    if (prevTextDomain) {
        g_setenv("TEXTDOMAINDIR", savedTextDomain.c_str(), TRUE);
    }

    fs::remove(dst);
    fs::remove(dirSrc);
    fs::remove(tmpDir);
}

TEST(PhaseD3UtilBuildPerf, ownedCStringSelfMovePreservesData) {
    auto s = xoj::util::OwnedCString::assumeOwnership(g_strdup("xournalpp-phase-d3"));
    auto* selfAlias = &s;
    s = std::move(*selfAlias);
    ASSERT_NE(s.get(), nullptr);
    EXPECT_STREQ(s.get(), "xournalpp-phase-d3");
}

TEST(PhaseD3UtilBuildPerf, loggerConcurrentWritesAreSynchronizedAndComplete) {
    const fs::path tmpDir = Util::getTmpDirSubfolder("phase_d3_logger");
    const fs::path logPath = tmpDir / "concurrent.log";
    fs::remove(logPath);

    Log::initlog(logPath);

    constexpr int numThreads = 4;
    constexpr int linesPerThread = 100;
    std::vector<std::thread> threads;
    threads.reserve(numThreads);
    for (int t = 0; t < numThreads; ++t) {
        threads.emplace_back([t]() {
            for (int i = 0; i < linesPerThread; ++i) {
                Log::trace("CALL", "TestClass", "testFn", static_cast<long>(t * 1000 + i));
            }
        });
    }
    for (auto& th: threads) {
        th.join();
    }
    Log::closelog();

    int count = 0;
    {
        std::ifstream ifs(logPath);
        ASSERT_TRUE(ifs.is_open());
        std::string line;
        while (std::getline(ifs, line)) {
            EXPECT_NE(line.find(" - CALL TestClass:testFn ("), std::string::npos);
            ++count;
        }
    }
    EXPECT_EQ(count, numThreads * linesPerThread);

    fs::remove(logPath);
    fs::remove(tmpDir);
}

TEST(PhaseD3UtilBuildPerf, thumbnailerXdgDataDirsAndClosureBounds) {
    std::vector<fs::path> dirs;
    xoj::thumbnailer::appendXdgIconDirs(dirs, "/usr/local/share:/usr/share");
    ASSERT_EQ(dirs.size(), 2U);
    EXPECT_EQ(dirs[0], fs::path("/usr/local/share/icons"));
    EXPECT_EQ(dirs[1], fs::path("/usr/share/icons"));

    dirs.clear();
    xoj::thumbnailer::appendXdgIconDirs(dirs, "/custom/share:");
    ASSERT_EQ(dirs.size(), 1U);
    EXPECT_EQ(dirs[0], fs::path("/custom/share/icons"));

    dirs.clear();
    xoj::thumbnailer::appendXdgIconDirs(dirs, nullptr);
    EXPECT_TRUE(dirs.empty());

    // Bounds overflow check: pos + length would wrap 32-bit unsigned int
    const std::array<unsigned char, 8> payload{1, 2, 3, 4, 5, 6, 7, 8};
    std::array<unsigned char, 8> outBuf{};

    xoj::thumbnailer::ReadClosure wrapClosure{std::numeric_limits<unsigned int>::max() - 2U, payload.data(), 8};
    EXPECT_EQ(xoj::thumbnailer::readFromPngClosure(&wrapClosure, outBuf.data(), 10U), CAIRO_STATUS_READ_ERROR);

    xoj::thumbnailer::ReadClosure lenWrapClosure{2U, payload.data(), 8};
    EXPECT_EQ(xoj::thumbnailer::readFromPngClosure(&lenWrapClosure, outBuf.data(),
                                                   std::numeric_limits<unsigned int>::max()),
              CAIRO_STATUS_READ_ERROR);

    xoj::thumbnailer::ReadClosure okClosure{0U, payload.data(), payload.size()};
    EXPECT_EQ(xoj::thumbnailer::readFromPngClosure(&okClosure, outBuf.data(), 4U), CAIRO_STATUS_SUCCESS);
    EXPECT_EQ(okClosure.pos, 4U);
    EXPECT_EQ(outBuf[0], 1U);
    EXPECT_EQ(outBuf[3], 4U);
}

TEST(PhaseD3UtilBuildPerf, gtkUtilCairoSurfaceToGdkTextureHandlesFormats) {
    EXPECT_FALSE(xoj::util::gtk::cairoSurfaceToGdkTexture(nullptr));

    xoj::util::CairoSurfaceSPtr surf(cairo_image_surface_create(CAIRO_FORMAT_RGB24, 4, 4), xoj::util::adopt);
    xoj::util::CairoSPtr cr(cairo_create(surf.get()), xoj::util::adopt);
    cairo_set_source_rgb(cr.get(), 1.0, 0.0, 0.0);
    cairo_paint(cr.get());

    auto tex = xoj::util::gtk::cairoSurfaceToGdkTexture(surf.get());
    ASSERT_TRUE(static_cast<bool>(tex));
    EXPECT_EQ(gdk_texture_get_width(tex.get()), 4);
    EXPECT_EQ(gdk_texture_get_height(tex.get()), 4);
}
