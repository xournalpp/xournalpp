#include <memory>
#include <utility>

#include "control/Control.h"
#include "control/tools/EditSelection.h"
#include "gui/GladeSearchpath.h"
#include "gui/MainWindow.h"
#include "gui/PageView.h"
#include "gui/XournalView.h"
#include "model/Document.h"
#include "model/Font.h"
#include "model/Layer.h"
#include "model/Stroke.h"
#include "model/Text.h"
#include "model/XojPage.h"
#include "undo/UndoAction.h"
#include "util/Matrix.h"
#include "util/PathUtil.h"

#include "GtkTest.h"
#include "config-test.h"

/// Changing the font of a selection must update the geometry of the selection. See issue #7743
class EditSelectionFontTest: public GtkTest {
protected:
    static constexpr double EPS = 1e-6;

    virtual void check(Control& control, const PageRef& page, XojPageView* view) = 0;

    static std::unique_ptr<Text> makeText() {
        auto text = std::make_unique<Text>();
        text->setText("Some text");
        text->setFont(XojFont("Sans", 12));
        text->setTransformation(xoj::util::Matrix::TRANSLATION(100, 150));
        return text;
    }

    static std::unique_ptr<EditSelection> select(Control& control, const PageRef& page, XojPageView* view,
                                                 ElementPtr e) {
        return SelectionFactory::createFromFloatingElement(&control, page, page->getSelectedLayer(), view,
                                                           std::move(e));
    }

    /// The frame must contain the element, and the snapping box must be that of the element
    static void expectFits(const EditSelection& sel, const Element& e) {
        const auto frame = sel.getRect();
        const auto box = e.getBoundingBox();
        EXPECT_LE(frame.x, box.x);
        EXPECT_LE(frame.y, box.y);
        EXPECT_GE(frame.x + frame.width, box.x + box.width);
        EXPECT_GE(frame.y + frame.height, box.y + box.height);

        const auto snapped = sel.getSnappedBounds();
        const auto expected = e.getSnappedBounds();
        EXPECT_NEAR(snapped.x, expected.x, EPS);
        EXPECT_NEAR(snapped.y, expected.y, EPS);
        EXPECT_NEAR(snapped.width, expected.width, EPS);
        EXPECT_NEAR(snapped.height, expected.height, EPS);
    }

private:
    void runTest(GtkApplication* app) override {
        GladeSearchpath gladeSearchPath;
        gladeSearchPath.addSearchDirectory(GET_UI_FOLDER);
        gladeSearchPath.addSearchDirectory(Util::getExePath().parent_path() / "resources-templates");
        Control control(G_APPLICATION(app), &gladeSearchPath);
        MainWindow window(&gladeSearchPath, &control, app);
        control.initWindow(&window, true);
        window.populate(&gladeSearchPath);

        auto page = std::make_shared<XojPage>(612, 792);
        auto* doc = control.getDocument();
        doc->lock();
        doc->addPage(page);
        const auto pageNr = doc->indexOf(page);
        doc->unlock();
        control.firePageInserted(pageNr);
        window.getXournal()->layoutPages();

        auto* view = window.getXournal()->getViewFor(pageNr);
        ASSERT_NE(view, nullptr);
        check(control, page, view);
    }
};

class EditSelectionFontGrowTest: public EditSelectionFontTest {
    void check(Control& control, const PageRef& page, XojPageView* view) override {
        auto text = makeText();
        const auto* t = text.get();
        auto sel = select(control, page, view, std::move(text));
        const auto before = sel->getRect();

        EXPECT_NE(sel->setFont(XojFont("Sans", 48)), nullptr);
        EXPECT_GT(sel->getWidth(), before.width);
        EXPECT_GT(sel->getHeight(), before.height);
        expectFits(*sel, *t);

        EXPECT_NE(sel->setFont(XojFont("Sans", 12)), nullptr);
        EXPECT_NEAR(sel->getWidth(), before.width, EPS);
        EXPECT_NEAR(sel->getHeight(), before.height, EPS);
        expectFits(*sel, *t);
    }
};
TEST_F(EditSelectionFontGrowTest, frameFollowsFontSize) {}

class EditSelectionFontMovedTest: public EditSelectionFontTest {
    void check(Control& control, const PageRef& page, XojPageView* view) override {
        auto text = makeText();
        const auto* t = text.get();
        auto sel = select(control, page, view, std::move(text));

        // This displacement is only applied to the element when the selection is finalized
        sel->moveSelection(30, 40);
        sel->setFont(XojFont("Sans", 48));

        const auto origin = t->getTransformation() * xoj::util::Point<double>(0, 0);
        EXPECT_NEAR(origin.x, 130, EPS);
        EXPECT_NEAR(origin.y, 190, EPS);
        expectFits(*sel, *t);

        // The displacement must not be applied a second time
        auto elts = sel->makeMoveEffective();
        ASSERT_EQ(elts.size(), 1U);
        const auto finalOrigin = t->getTransformation() * xoj::util::Point<double>(0, 0);
        EXPECT_NEAR(finalOrigin.x, 130, EPS);
        EXPECT_NEAR(finalOrigin.y, 190, EPS);
    }
};
TEST_F(EditSelectionFontMovedTest, pendingMoveIsKept) {}

class EditSelectionFontOutsideTest: public EditSelectionFontTest {
    void check(Control& control, const PageRef& page, XojPageView* view) override {
        auto text = makeText();
        const auto* t = text.get();
        auto sel = select(control, page, view, std::move(text));

        // A selection dropped outside of any page must go back to its original position, not get lost
        sel->moveSelection(-5000, -5000);
        sel->setFont(XojFont("Sans", 48));

        const auto origin = t->getTransformation() * xoj::util::Point<double>(0, 0);
        EXPECT_NEAR(origin.x, 100, EPS);
        EXPECT_NEAR(origin.y, 150, EPS);
        expectFits(*sel, *t);
    }
};
TEST_F(EditSelectionFontOutsideTest, selectionOutsideOfPagesGoesBack) {}

class EditSelectionFontNoTextTest: public EditSelectionFontTest {
    void check(Control& control, const PageRef& page, XojPageView* view) override {
        auto stroke = std::make_unique<Stroke>();
        stroke->addPoint(Point(100, 100));
        stroke->addPoint(Point(200, 150));
        auto sel = select(control, page, view, std::move(stroke));
        const auto before = sel->getRect();

        EXPECT_EQ(sel->setFont(XojFont("Sans", 48)), nullptr);
        EXPECT_EQ(sel->getWidth(), before.width);
        EXPECT_EQ(sel->getHeight(), before.height);
        EXPECT_EQ(sel->getElementsView().size(), 1U);
    }
};
TEST_F(EditSelectionFontNoTextTest, selectionWithoutTextIsUntouched) {}
