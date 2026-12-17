/*
 * Xournal++
 *
 * Phase C4 unit tests for Settings migration/parsing/debounced atomic persistence,
 * PDF export null/bounds safety, PopplerGlib RAII/merging, PageTemplateSettings,
 * and Plugin/Lua safety fixes.
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#include <chrono>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include <cairo-pdf.h>
#include <cairo.h>
#include <config-features.h>
#include <config-test.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib.h>
#include <gtest/gtest.h>
#include <poppler.h>

#include "control/Control.h"
#include "control/RecentManager.h"
#include "control/settings/PageTemplateSettings.h"
#include "control/settings/Settings.h"
#include "control/settings/SettingsEnums.h"
#include "gui/GladeSearchpath.h"
#include "model/Document.h"
#include "model/PageType.h"
#include "model/XojPage.h"
#include "pdf/base/HybridPdfExport.h"
#include "pdf/base/XojCairoPdfExport.h"
#include "pdf/popplerapi/PopplerGlibDocument.h"
#include "pdf/popplerapi/PopplerGlibPage.h"
#include "undo/UndoRedoHandler.h"
#include "util/ElementRange.h"
#include "util/raii/CairoWrappers.h"

#ifdef ENABLE_PLUGINS
#include "plugin/Plugin.h"
extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}
#endif

#include "filesystem.h"

namespace {

struct ScopedTempDir {
    fs::path dir;
    ScopedTempDir() {
        gchar* raw = g_dir_make_tmp("xpp-phasec4-unit-XXXXXX", nullptr);
        EXPECT_NE(raw, nullptr);
        if (raw) {
            dir = fs::path(raw);
            g_free(raw);
        }
    }
    ~ScopedTempDir() {
        if (!dir.empty()) {
            std::error_code ec;
            fs::remove_all(dir, ec);
        }
    }
};

std::string makeInMemoryPdfWithText(const std::vector<std::pair<double, std::string>>& items) {
    std::string pdfBytes;
    auto writeFunc = [](void* closure, const unsigned char* data, unsigned int length) -> cairo_status_t {
        static_cast<std::string*>(closure)->append(reinterpret_cast<const char*>(data), length);
        return CAIRO_STATUS_SUCCESS;
    };
    xoj::util::CairoSurfaceSPtr surf(cairo_pdf_surface_create_for_stream(writeFunc, &pdfBytes, 300, 300),
                                     xoj::util::adopt);
    xoj::util::CairoSPtr cr(cairo_create(surf.get()), xoj::util::adopt);
    cairo_select_font_face(cr.get(), "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr.get(), 16.0);
    for (const auto& [x, text]: items) {
        cairo_move_to(cr.get(), x, 80.0);
        cairo_show_text(cr.get(), text.c_str());
    }
    cairo_show_page(cr.get());
    cairo_surface_finish(surf.get());
    return pdfBytes;
}

std::string makePngBytes(int width, int height) {
    std::string out;
    xoj::util::CairoSurfaceSPtr surf(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height), xoj::util::adopt);
    cairo_surface_write_to_png_stream(
            surf.get(),
            +[](void* closure, const unsigned char* data, unsigned int length) -> cairo_status_t {
                static_cast<std::string*>(closure)->append(reinterpret_cast<const char*>(data), length);
                return CAIRO_STATUS_SUCCESS;
            },
            &out);
    return out;
}

void pumpMainContext(int ms) {
    const gint64 end = g_get_monotonic_time() + static_cast<gint64>(ms) * 1000;
    do {
        while (g_main_context_iteration(nullptr, false)) {}
        if (ms > 0) {
            g_usleep(5000);
        }
    } while (g_get_monotonic_time() < end);
}

std::unique_ptr<Control> makeHeadlessControl() {
    GladeSearchpath paths;
    paths.addSearchDirectory(fs::path(PROJECT_BINARY_DIR) / "ui");
    paths.addSearchDirectory(fs::path(PROJECT_SOURCE_DIR) / "ui");
    return std::make_unique<Control>(nullptr, &paths);
}

TEST(PhaseC4SettingsPdfPluginTest, AddVerticalSpaceAmountMigratesToAboveAndBelowOnly) {
    ScopedTempDir tmp;
    const fs::path path = tmp.dir / "settings.xml";
    {
        std::ofstream out(path);
        out << R"(<settings><property name="addVerticalSpaceAmount" value="240"/></settings>)";
    }

    Settings s(path);
    ASSERT_TRUE(s.load());
    EXPECT_EQ(s.getAddVerticalSpaceAmountAbove(), 240);
    EXPECT_EQ(s.getAddVerticalSpaceAmountBelow(), 240);
    EXPECT_EQ(s.getAddHorizontalSpaceAmountLeft(), 150);
    EXPECT_EQ(s.getAddHorizontalSpaceAmountRight(), 150);
}

TEST(PhaseC4SettingsPdfPluginTest, InvalidSidebarNumberingStyleDoesNotThrow) {
    ScopedTempDir tmp;
    const fs::path path = tmp.dir / "settings.xml";
    for (const char* badValue: {"not_a_number", "99999999999999999999999", "99", "1abc", ""}) {
        {
            std::ofstream out(path);
            out << "<settings><property name=\"sidebarNumberingStyle\" value=\"" << badValue << "\"/></settings>";
        }
        Settings s(path);
        EXPECT_NO_THROW(EXPECT_TRUE(s.load()));
        EXPECT_EQ(s.getSidebarNumberingStyle(), SidebarNumberingStyle::DEFAULT);
    }
}

TEST(PhaseC4SettingsPdfPluginTest, MissingXmlAttributesAndTypoElseBranchDoNotCrash) {
    ScopedTempDir tmp;
    const fs::path path = tmp.dir / "settings.xml";
    {
        std::ofstream out(path);
        out << R"(<settings>)"
               R"(<property/>)"
               R"(<property name="font"/>)"
               R"(<property name="sidebarWidth"/>)"
               R"(<property name="presureSensitivity" value="false"/>)"
               R"(<property name="pressureSensitivity" value="true"/>)"
               R"(<data/>)"
               R"(<data name="buttonConfig">)"
               R"(  <data/>)"
               R"(  <attribute/>)"
               R"(  <attribute name="a"/>)"
               R"(  <attribute name="b" type="int"/>)"
               R"(  <attribute name="c" type="hex" value=""/>)"
               R"(  <attribute name="d" type="hex" value="nothex"/>)"
               R"(</data>)"
               R"(</settings>)";
    }

    Settings s(path);
    EXPECT_NO_THROW(EXPECT_TRUE(s.load()));
    EXPECT_TRUE(s.isPressureSensitivity());
}

TEST(PhaseC4SettingsPdfPluginTest, EmptyColorPaletteSurvivesSaveLoadRoundTrip) {
    ScopedTempDir tmp;
    const fs::path path = tmp.dir / "settings.xml";

    Settings s(path);
    s.setColorPaletteSetting(fs::path{});
    s.save();
    EXPECT_FALSE(s.isDirty());

    Settings reloaded(path);
    ASSERT_TRUE(reloaded.load());
    EXPECT_TRUE(reloaded.getColorPaletteSetting().empty());
}

TEST(PhaseC4SettingsPdfPluginTest, DebouncedSaveCoalescesBurstsAndAtomicSaveLeavesNoTempFiles) {
    ScopedTempDir tmp;
    const fs::path path = tmp.dir / "settings.xml";

    {
        Settings s(path);
        // Burst of individual setters must mark dirty without writing synchronously on every call.
        s.setZoomGesturesEnabled(false);
        s.setSidebarOnRight(true);
        s.setScrollbarOnLeft(true);
        s.setShowPairedPages(true);
        s.setViewColumns(3);
        s.setAutosaveTimeout(12);
        EXPECT_TRUE(s.isDirty());
        EXPECT_FALSE(fs::exists(path));

        // Pump GLib main loop past debounce interval (200 ms) so one coalesced atomic write runs.
        for (int i = 0; i < 40 && s.isDirty(); ++i) {
            pumpMainContext(20);
        }
        EXPECT_FALSE(s.isDirty());
        EXPECT_TRUE(fs::exists(path));

        // No leftover .tmp files in the settings directory.
        for (const auto& entry: fs::directory_iterator(tmp.dir)) {
            EXPECT_EQ(entry.path().filename().string().find(".tmp."), std::string::npos);
        }
    }

    Settings reloaded(path);
    ASSERT_TRUE(reloaded.load());
    EXPECT_FALSE(reloaded.isZoomGesturesEnabled());
    EXPECT_TRUE(reloaded.isSidebarOnRight());
    EXPECT_TRUE(reloaded.isScrollbarOnLeft());
    EXPECT_TRUE(reloaded.isShowPairedPages());
    EXPECT_EQ(reloaded.getViewColumns(), 3);
    EXPECT_EQ(reloaded.getAutosaveTimeout(), 12);

    // Destructor must cancel pending timer and flush dirty state immediately without UAF.
    {
        Settings s2(path);
        ASSERT_TRUE(s2.load());
        s2.setAutosaveTimeout(42);
        EXPECT_TRUE(s2.isDirty());
    }
    pumpMainContext(250);

    Settings reloaded2(path);
    ASSERT_TRUE(reloaded2.load());
    EXPECT_EQ(reloaded2.getAutosaveTimeout(), 42);
}

TEST(PhaseC4SettingsPdfPluginTest, PageTemplateSettingsMalformedNumbersDoNotThrow) {
    PageTemplateSettings tp;
    const double defaultW = tp.getPageWidth();
    const double defaultH = tp.getPageHeight();
    const Color defaultColor = tp.getBackgroundColor();

    EXPECT_NO_THROW(EXPECT_TRUE(tp.parse("xoj/template\n"
                                         "size=bad\n"
                                         "size=100\n"
                                         "size=abcxdef\n"
                                         "size=-10x20\n"
                                         "size=100xnan\n"
                                         "backgroundColor=\n"
                                         "backgroundColor=#\n"
                                         "backgroundColor=#zzzzzz\n"
                                         "backgroundColor=#1234567890abcdef\n")));

    EXPECT_DOUBLE_EQ(tp.getPageWidth(), defaultW);
    EXPECT_DOUBLE_EQ(tp.getPageHeight(), defaultH);
    EXPECT_EQ(tp.getBackgroundColor(), defaultColor);
}

TEST(PhaseC4SettingsPdfPluginTest, PdfExportHandlesZeroPageDocOutOfRangeAndNullPdfPage) {
    ScopedTempDir tmp;

    Document emptyDoc(nullptr);
    ASSERT_EQ(emptyDoc.getPageCount(), 0U);
    {
        XojCairoPdfExport cairoExport(&emptyDoc, nullptr);
        EXPECT_FALSE(cairoExport.createPdf(tmp.dir / "empty1.pdf", false));
        EXPECT_FALSE(cairoExport.createPdf(tmp.dir / "empty2.pdf", PageRangeVector{{0, 0}}, false));

        struct StubHybridPdfExport final: public HybridPdfExport {
            using HybridPdfExport::HybridPdfExport;
            bool overlayAndSave(const fs::path&, std::stringstream&, const std::vector<OutputPageInfo>&) override {
                return true;
            }
        };
        StubHybridPdfExport hybridExport(&emptyDoc, nullptr);
        EXPECT_FALSE(hybridExport.createPdf(tmp.dir / "empty3.pdf", false));
        EXPECT_FALSE(hybridExport.createPdf(tmp.dir / "empty4.pdf", PageRangeVector{{0, 0}}, false));
    }

    Document onePageDoc(nullptr);
    auto page = std::make_shared<XojPage>(200.0, 200.0);
    page->setBackgroundPdfPageNr(0);  // PDF page 0 does not exist -> doc->getPdfPage(0) == nullptr
    onePageDoc.addPage(page);

    XojCairoPdfExport cairoExport(&onePageDoc, nullptr);
    const fs::path outPdf = tmp.dir / "clamped.pdf";
    EXPECT_TRUE(cairoExport.createPdf(outPdf, PageRangeVector{{0, 5}, {3, 6}}, false));
    EXPECT_TRUE(fs::exists(outPdf));
}

TEST(PhaseC4SettingsPdfPluginTest, PopplerDocumentAssignAndPageSelectTextLinesSafety) {
    PopplerGlibDocument doc;
    // Uniform-height uppercase glyphs on one line so Poppler emits matching y1/y2 and selectTextLines merges them.
    std::string bytes = makeInMemoryPdfWithText({{40.0, "AAAA BBBB"}});
    GError* err = nullptr;
    ASSERT_TRUE(doc.load(std::make_unique<std::string>(std::move(bytes)), "", &err))
            << (err ? err->message : "load failed");
    g_clear_error(&err);

    // Self-assignment, null assignment, and null equals must not crash or drop document.
    doc.assign(&doc);
    EXPECT_TRUE(doc.isLoaded());
    doc.assign(nullptr);
    EXPECT_TRUE(doc.isLoaded());
    EXPECT_FALSE(doc.equals(nullptr));
    EXPECT_TRUE(doc.equals(&doc));

    auto page = doc.getPage(0);
    ASSERT_NE(page, nullptr);
    EXPECT_NO_THROW((void)page->getPageLabel());

    // Empty area selection must not crash or leak rectArray.
    EXPECT_EQ(page->selectText({0.0, 0.0, 1.0, 1.0}, XojPdfPageSelectionStyle::Area), "");
    auto emptyLines = page->selectTextLines({0.0, 0.0, 1.0, 1.0}, XojPdfPageSelectionStyle::Area);
    EXPECT_TRUE(emptyLines.rects.empty());

    // Area and Linear selections spanning "AAAA BBBB" on the same line: merged rect must span [~40, >110].
    auto selection = page->selectTextLines({30.0, 60.0, 180.0, 100.0}, XojPdfPageSelectionStyle::Area);
    ASSERT_EQ(selection.rects.size(), 1U);
    EXPECT_LT(selection.rects[0].x1, 50.0);
    EXPECT_GT(selection.rects[0].x2, 110.0);

    auto linearSelection = page->selectTextLines({30.0, 75.0, 180.0, 80.0}, XojPdfPageSelectionStyle::Linear);
    ASSERT_FALSE(linearSelection.rects.empty());
    EXPECT_LT(linearSelection.rects[0].x1, 50.0);
}

#ifdef ENABLE_PLUGINS
TEST(PhaseC4SettingsPdfPluginTest, PluginCallFunctionWithNullLuaStateReturnsFalse) {
    ScopedTempDir tmp;
    {
        std::ofstream ini(tmp.dir / "plugin.ini");
        ini << "[about]\nauthor=Test\nversion=1.0\ndescription=NullLua\n"
               "[default]\nenabled=true\n"
               "[plugin]\nmainfile=\n";
    }

    auto ctrl = makeHeadlessControl();
    Plugin plugin(ctrl.get(), "NullLuaTest", tmp.dir);
    plugin.loadScript();
    EXPECT_FALSE(plugin.isValid());
    EXPECT_FALSE(plugin.callFunction("missingFn"));
    EXPECT_FALSE(plugin.callFunction("missingFn", "arg"));
}

TEST(PhaseC4SettingsPdfPluginTest, LuaAddImagesFailureKeepsStackBalancedAndOrderChangeAndPngHeightWork) {
    ScopedTempDir tmp;
    const fs::path pngInputPath = tmp.dir / "in.png";
    const fs::path missingPath = tmp.dir / "does_not_exist.png";
    const fs::path exportedPng = tmp.dir / "out.png";
    {
        const std::string pngBytes = makePngBytes(16, 16);
        std::ofstream pngOut(pngInputPath, std::ios::binary);
        pngOut.write(pngBytes.data(), static_cast<std::streamsize>(pngBytes.size()));
    }
    {
        std::ofstream ini(tmp.dir / "plugin.ini");
        ini << "[about]\nauthor=Test\nversion=1.0\ndescription=LuaTest\n"
               "[default]\nenabled=true\n"
               "[plugin]\nmainfile=main.lua\n";
    }
    {
        std::ofstream luaFile(tmp.dir / "main.lua");
        luaFile << "local pngFile = nil\n"
                   "do\n"
                   "  local f = assert(io.open([["
                << pngInputPath.string()
                << "]], 'rb'))\n"
                   "  pngFile = f:read('*all')\n"
                   "  f:close()\n"
                   "end\n"
                   "function runTests()\n"
                   "  assert(app.C.OrderChange ~= nil)\n"
                   "  assert(app.C.OrderChange.bringToFront == 0)\n"
                   "  assert(app.C.OrderChange.bringForward == 1)\n"
                   "  assert(app.C.OrderChange.sendBackward == 2)\n"
                   "  assert(app.C.OrderChange.sendToBack == 3)\n"
                   "  assert(app.C.OrderChange_bringForward == 1)\n"
                   "  local res, sentinel = app.addImages({\n"
                   "    images = {\n"
                   "      { data = pngFile, x = 10, y = 10 },\n"
                   "      { path = [["
                << missingPath.string()
                << "]], x = 20, y = 20 },\n"
                   "      { path = [["
                << pngInputPath.string()
                << "]], x = 30, y = 30 },\n"
                   "    },\n"
                   "    allowUndoRedoAction = 'grouped'\n"
                   "  }), 'ok'\n"
                   "  assert(sentinel == 'ok')\n"
                   "  assert(type(res) == 'table')\n"
                   "  assert(#res == 3)\n"
                   "  assert(type(res[1]) == 'string')\n"
                   "  assert(type(res[2]) == 'string')\n"
                   "  assert(type(res[3]) == 'string')\n"
                   "  app.export({ outputFile = [["
                << exportedPng.string()
                << "]], pngHeight = 64 })\n"
                   "end\n";
    }

    auto ctrl = makeHeadlessControl();
    auto page = std::make_shared<XojPage>(200.0, 400.0);
    ctrl->getDocument()->addPage(page);

    Plugin plugin(ctrl.get(), "LuaSafetyTest", tmp.dir);
    plugin.loadScript();
    ASSERT_TRUE(plugin.isValid());
    ASSERT_TRUE(plugin.callFunction("runTests"));
    EXPECT_FALSE(ctrl->getUndoRedoHandler()->canUndo());

    const fs::path produced = fs::exists(exportedPng) ? exportedPng : (tmp.dir / "out-1.png");
    ASSERT_TRUE(fs::exists(produced));
    GError* pixErr = nullptr;
    GdkPixbuf* pix = gdk_pixbuf_new_from_file(produced.string().c_str(), &pixErr);
    ASSERT_NE(pix, nullptr) << (pixErr ? pixErr->message : "load png failed");
    EXPECT_EQ(gdk_pixbuf_get_height(pix), 64);
    g_object_unref(pix);
    g_clear_error(&pixErr);

    // Verify getPluginFromLua pops stack cleanly when registry value is not lightuserdata.
    lua_State* L = luaL_newstate();
    ASSERT_NE(L, nullptr);
    lua_pushstring(L, "not-lightuserdata");
    lua_setfield(L, LUA_REGISTRYINDEX, "Xournalpp_Plugin");
    const int topBeforeBadPlugin = lua_gettop(L);
    EXPECT_EQ(Plugin::getPluginFromLua(L), nullptr);
    EXPECT_EQ(lua_gettop(L), topBeforeBadPlugin);
    lua_close(L);
}
#endif

TEST(PhaseC4SettingsPdfPluginTest, RecentManagerSortsNewestBeforeTruncatingToMaxRecent) {
    // Write recently-used.xbel in the isolated XDG_DATA_HOME BEFORE gtk_recent_manager_get_default() is instantiated
    // in this test process, placing 10 older (2024) entries first and 2 newer (2025) entries at the tail.
    const fs::path xbelPath = fs::path(g_get_user_data_dir()) / "recently-used.xbel";
    std::error_code ec;
    fs::create_directories(xbelPath.parent_path(), ec);

    std::vector<std::string> uris;
    {
        std::ofstream xbel(xbelPath);
        xbel << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                "<xbel version=\"1.0\" xmlns:bookmark=\"http://www.freedesktop.org/standards/desktop-bookmarks\" "
                "xmlns:mime=\"http://www.freedesktop.org/standards/shared-mime-info\">\n";
        for (int i = 1; i <= 12; ++i) {
            const std::string uri = "file:///tmp/phasec4-recent-" + std::to_string(i) + ".xopp";
            uris.push_back(uri);
            const std::string ts = i <= 10 ? ("2024-01-" + (i < 10 ? std::string("0") : std::string()) +
                                              std::to_string(i) + "T12:00:00Z") :
                                             ("2025-06-0" + std::to_string(i - 10) + "T12:00:00Z");
            xbel << "  <bookmark href=\"" << uri << "\" added=\"" << ts << "\" modified=\"" << ts << "\" visited=\""
                 << ts << "\">\n"
                 << "    <info><metadata owner=\"http://freedesktop.org\">\n"
                 << "      <mime:mime-type type=\"application/x-xoj\"/>\n"
                 << "      <bookmark:applications><bookmark:application name=\"xournalpp\" exec=\"&apos;xournalpp "
                    "%u&apos;\" "
                    "modified=\""
                 << ts << "\" count=\"1\"/></bookmark:applications>\n"
                 << "    </metadata></info>\n"
                 << "  </bookmark>\n";
        }
        xbel << "</xbel>\n";
    }

    auto recent = RecentManager::getRecentFiles();
    ASSERT_EQ(recent.recentXoppFiles.size(), static_cast<size_t>(RecentManager::MAX_RECENT));
    EXPECT_EQ(std::string(gtk_recent_info_get_uri(recent.recentXoppFiles[0].get())), uris[11]);
    EXPECT_EQ(std::string(gtk_recent_info_get_uri(recent.recentXoppFiles[1].get())), uris[10]);

    RecentManager::clearRecentFiles();
}

}  // namespace
