/*
 * Xournal++
 *
 * Phase D1 unit tests for declarative ToolSpec registry, ToolHandler bounds safety,
 * XojPdfDocument dependency injection, Control::loadViewMode, and signal-safe CrashHandler.
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#include <csignal>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <config-test.h>
#include <gtest/gtest.h>

#include "control/CrashHandler.h"
#include "control/Tool.h"
#include "control/ToolEnums.h"
#include "control/ToolHandler.h"
#include "control/settings/Settings.h"
#include "enums/Action.enum.h"
#include "pdf/base/XojPdfDocument.h"
#include "pdf/base/XojPdfDocumentInterface.h"
#include "pdf/base/XojPdfPage.h"

namespace {

class StubToolListener: public ToolListener {
public:
    void toolColorChanged() override {}
    void changeColorOfSelection() override {}
    void toolSizeChanged() override {}
    void toolFillChanged() override {}
    void toolLineStyleChanged() override {}
    void eraserTypeChanged() override {}
    void toolChanged() override {}
};

class MockPdfPage: public XojPdfPage {
public:
    MockPdfPage(int id, double w, double h, std::string label): id(id), w(w), h(h), label(std::move(label)) {}
    double getWidth() const override { return w; }
    double getHeight() const override { return h; }
    void render(cairo_t*) const override {}
    void renderForPrinting(cairo_t*) const override {}
    std::vector<XojPdfRectangle> findText(const std::string&) override { return {}; }
    std::string selectText(const XojPdfRectangle&, XojPdfPageSelectionStyle) override { return {}; }
    cairo_region_t* selectTextRegion(const XojPdfRectangle&, XojPdfPageSelectionStyle) override { return nullptr; }
    TextSelection selectTextLines(const XojPdfRectangle&, XojPdfPageSelectionStyle) override { return {}; }
    std::vector<Link> getLinks() override { return {}; }
    int getPageId() const override { return id; }
    std::string getPageLabel() const override { return label; }

private:
    int id;
    double w;
    double h;
    std::string label;
};

class MockPdfDoc: public XojPdfDocumentInterface {
public:
    explicit MockPdfDoc(size_t pages = 3, bool loaded = true): pages(pages), loaded(loaded) {}

    std::unique_ptr<XojPdfDocumentInterface> clone() const override {
        auto copy = std::make_unique<MockPdfDoc>(pages, loaded);
        copy->cloneCount = cloneCount + 1;
        return copy;
    }

    void assign(XojPdfDocumentInterface* doc) override {
        if (auto* m = dynamic_cast<MockPdfDoc*>(doc)) {
            pages = m->pages;
            loaded = m->loaded;
        }
    }

    bool equals(XojPdfDocumentInterface* doc) const override {
        auto* m = dynamic_cast<MockPdfDoc*>(doc);
        return m && m->pages == pages && m->loaded == loaded;
    }

    bool save(fs::path const&, GError**) const override { return loaded; }
    bool load(fs::path const&, std::string, GError**) override {
        loaded = true;
        return true;
    }
    bool load(std::unique_ptr<std::string>, std::string, GError**) override {
        loaded = true;
        return true;
    }
    bool isLoaded() const override { return loaded; }
    void reset() override {
        loaded = false;
        pages = 0;
    }
    XojPdfPageSPtr getPage(size_t page) const override {
        if (!loaded || page >= pages) {
            return nullptr;
        }
        return std::make_shared<MockPdfPage>(static_cast<int>(page), 100.0 + static_cast<double>(page), 200.0,
                                             "MockPage-" + std::to_string(page));
    }
    size_t getPageCount() const override { return loaded ? pages : 0; }
    XojPdfBookmarkIterator* getContentsIter() const override { return nullptr; }

    size_t pages;
    bool loaded;
    int cloneCount = 0;
};

}  // namespace

TEST(PhaseD1CoreArchTest, toolSpecRegistryCoversAllToolTypesAndPredicates) {
    const auto& specs = xoj::tool::allToolSpecs();
    EXPECT_EQ(specs.size(), static_cast<size_t>(TOOL_END_ENTRY));

    EXPECT_FALSE(xoj::tool::isValidToolType(TOOL_NONE));
    EXPECT_FALSE(xoj::tool::isValidToolType(TOOL_END_ENTRY));
    EXPECT_FALSE(xoj::tool::isValidToolType(static_cast<ToolType>(TOOL_END_ENTRY + 5)));
    EXPECT_EQ(toolTypeToString(TOOL_NONE), "none");
    EXPECT_EQ(toolTypeToString(TOOL_END_ENTRY), "none");

    for (unsigned int i = TOOL_PEN; i < TOOL_END_ENTRY; ++i) {
        const auto type = static_cast<ToolType>(i);
        EXPECT_TRUE(xoj::tool::isValidToolType(type));
        const auto& spec = xoj::tool::getToolSpec(type);
        EXPECT_EQ(spec.type, type);
        EXPECT_FALSE(spec.name.empty());
        EXPECT_NE(spec.displayName, nullptr);
        EXPECT_FALSE(std::string_view(spec.displayName).empty());
        EXPECT_EQ(toolTypeToString(type), spec.name);
        EXPECT_EQ(toolTypeFromString(std::string(spec.name)), type);
        EXPECT_EQ(xoj::tool::typeToCapabilities(type), static_cast<ToolCapabilities>(spec.capabilities));
    }

    EXPECT_TRUE(requiresClearedSelection(TOOL_PEN));
    EXPECT_TRUE(requiresClearedSelection(TOOL_SELECT_PDF_TEXT_RECT));
    EXPECT_FALSE(requiresClearedSelection(TOOL_SELECT_PDF_TEXT_LINEAR));
    EXPECT_FALSE(requiresClearedSelection(TOOL_SMART_SELECT));
    EXPECT_FALSE(requiresClearedSelection(TOOL_NONE));

    for (unsigned int i = DRAWING_TYPE_DONT_CHANGE; i < xoj::tool::DRAWING_TYPE_COUNT; ++i) {
        const auto dt = static_cast<DrawingType>(i);
        const auto& dspec = xoj::tool::getDrawingTypeSpec(dt);
        EXPECT_EQ(dspec.type, dt);
        EXPECT_FALSE(dspec.name.empty());
        EXPECT_EQ(drawingTypeToString(dt), dspec.name);
        EXPECT_EQ(drawingTypeFromString(std::string(dspec.name)), dt);
    }
    EXPECT_EQ(xoj::tool::drawingTypeAction(DRAWING_TYPE_RECTANGLE), Action::TOOL_DRAW_RECTANGLE);
    EXPECT_EQ(xoj::tool::drawingTypeAction(DRAWING_TYPE_SPLINE), Action::TOOL_DRAW_SPLINE);
    EXPECT_EQ(xoj::tool::drawingTypeAction(DRAWING_TYPE_DEFAULT), Action::ENUMERATOR_COUNT);
}

TEST(PhaseD1CoreArchTest, toolHandlerGuardsInvalidAndNoneToolLookups) {
    Settings settings{fs::path{}};
    StubToolListener listener;
    ToolHandler tools(&listener, &settings);

    // Must never underflow tools[type - TOOL_PEN] on TOOL_NONE or out-of-range values.
    Tool& noneTool = tools.getTool(TOOL_NONE);
    EXPECT_EQ(noneTool.getToolType(), TOOL_NONE);
    EXPECT_EQ(noneTool.getName(), "none");
    EXPECT_FALSE(noneTool.hasCapability(TOOL_CAP_COLOR));

    Tool& oobTool = tools.getTool(TOOL_END_ENTRY);
    EXPECT_EQ(oobTool.getToolType(), TOOL_NONE);

    Tool& oobHighTool = tools.getTool(static_cast<ToolType>(TOOL_END_ENTRY + 10));
    EXPECT_EQ(oobHighTool.getToolType(), TOOL_NONE);

    EXPECT_EQ(tools.getToolThickness(TOOL_NONE), nullptr);
    EXPECT_EQ(tools.getToolThickness(static_cast<ToolType>(TOOL_END_ENTRY + 1)), nullptr);
    EXPECT_EQ(tools.getToolThickness(TOOL_END_ENTRY), nullptr);
    EXPECT_EQ(tools.getToolThickness(TOOL_TEXT), nullptr);
    ASSERT_NE(tools.getToolThickness(TOOL_PEN), nullptr);
    EXPECT_DOUBLE_EQ(tools.getToolThickness(TOOL_PEN)[TOOL_SIZE_VERY_FINE], 0.42);

    tools.selectTool(TOOL_PEN);
    EXPECT_FALSE(tools.pointActiveToolToToolType(TOOL_NONE));
    EXPECT_EQ(tools.getToolType(), TOOL_PEN);
    tools.selectTool(TOOL_NONE);
    EXPECT_EQ(tools.getToolType(), TOOL_PEN);

    tools.resetButtonTool(TOOL_NONE, Button::BUTTON_MOUSE_LEFT);
    tools.resetButtonTool(TOOL_END_ENTRY, Button::BUTTON_MOUSE_LEFT);

    tools.setSelectionEditTools(false, true, false, true);
    EXPECT_FALSE(tools.getTool(TOOL_SELECT_RECT).hasCapability(TOOL_CAP_COLOR));
    EXPECT_TRUE(tools.getTool(TOOL_SELECT_RECT).hasCapability(TOOL_CAP_SIZE));
    EXPECT_TRUE(tools.getTool(TOOL_SMART_SELECT).hasCapability(TOOL_CAP_COLOR));
    EXPECT_TRUE(tools.getTool(TOOL_SMART_SELECT).hasCapability(TOOL_CAP_LINE_STYLE));
}

TEST(PhaseD1CoreArchTest, xojPdfDocumentSupportsDependencyInjectionAndCloning) {
    XojPdfDocument injected(std::make_unique<MockPdfDoc>(4, true));
    EXPECT_TRUE(injected.isLoaded());
    EXPECT_EQ(injected.getPageCount(), 4u);
    auto page = injected.getPage(2);
    ASSERT_NE(page, nullptr);
    EXPECT_DOUBLE_EQ(page->getWidth(), 102.0);
    EXPECT_EQ(page->getPageLabel(), "MockPage-2");

    // Copy construction & copy assignment must preserve the injected backend via clone().
    XojPdfDocument copied(injected);
    EXPECT_TRUE(copied.isLoaded());
    EXPECT_EQ(copied.getPageCount(), 4u);
    EXPECT_TRUE(copied == injected);

    XojPdfDocument assigned;
    assigned = injected;
    EXPECT_TRUE(assigned.isLoaded());
    EXPECT_EQ(assigned.getPageCount(), 4u);
    EXPECT_TRUE(assigned == injected);

    assigned.reset();
    EXPECT_FALSE(assigned.isLoaded());
    EXPECT_EQ(assigned.getPageCount(), 0u);
    EXPECT_TRUE(injected.isLoaded());

    // Null backend must fail gracefully rather than crashing.
    XojPdfDocument nullBackend(nullptr);
    EXPECT_FALSE(nullBackend.isLoaded());
    EXPECT_EQ(nullBackend.getPageCount(), 0u);
    EXPECT_EQ(nullBackend.getPage(0), nullptr);
    EXPECT_EQ(nullBackend.getContentsIter(), nullptr);
}

TEST(PhaseD1CoreArchTest, settingsLoadViewModeReturnsTrueOnValidModeAndFalseOnInvalid) {
    Settings settings{fs::path{}};
    EXPECT_TRUE(settings.loadViewMode(PresetViewModeIds::VIEW_MODE_FULLSCREEN));
    EXPECT_TRUE(settings.isFullscreen());
    EXPECT_TRUE(settings.loadViewMode(PresetViewModeIds::VIEW_MODE_DEFAULT));
    EXPECT_FALSE(settings.loadViewMode(static_cast<ViewModeId>(9999)));
}

#if defined(__unix__) || defined(__APPLE__)
TEST(PhaseD1CoreArchTest, crashHandlerInstallsPosixHandlersSafely) {
    struct sigaction prevSegv{};
    struct sigaction prevTerm{};
    ASSERT_EQ(::sigaction(SIGSEGV, nullptr, &prevSegv), 0);
    ASSERT_EQ(::sigaction(SIGTERM, nullptr, &prevTerm), 0);

    setEmergencyDocument(nullptr);
    installCrashHandlers();

    struct sigaction segvAction{};
    struct sigaction termAction{};
    ASSERT_EQ(::sigaction(SIGSEGV, nullptr, &segvAction), 0);
    ASSERT_EQ(::sigaction(SIGTERM, nullptr, &termAction), 0);
    EXPECT_NE(segvAction.sa_handler, SIG_DFL);
    EXPECT_NE(termAction.sa_handler, SIG_DFL);

    emergencySave();

    ::sigaction(SIGSEGV, &prevSegv, nullptr);
    ::sigaction(SIGTERM, &prevTerm, nullptr);
}
#endif
