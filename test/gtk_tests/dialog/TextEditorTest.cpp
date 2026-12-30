#include <memory>

#include "control/DocumentControl.h"
#include "control/MainControl.h"
#include "control/tools/TextEditor.h"
#include "gui/DocumentTab.h"
#include "gui/GladeSearchpath.h"
#include "gui/MainWindow.h"
#include "gui/XournalView.h"
#include "model/Document.h"
#include "model/Layer.h"
#include "model/Text.h"
#include "model/XojPage.h"
#include "util/Matrix.h"
#include "util/PathUtil.h"

#include "GtkTest.h"
#include "config-test.h"

class OverlappingTextEditorTest: public GtkTest {
    void runTest(GtkApplication* app) override {
        GladeSearchpath gladeSearchPath;
        gladeSearchPath.addSearchDirectory(GET_UI_FOLDER);
        gladeSearchPath.addSearchDirectory(Util::getExePath().parent_path() / "resources-templates");
        MainControl control(G_APPLICATION(app), &gladeSearchPath);
        MainWindow window(&gladeSearchPath, &control, app);
        control.initWindow(&window, true);
        window.populate(&gladeSearchPath);
        control.newFile();
        DocumentControl* docctrl = control.getDocumentControl();

        auto page = std::make_shared<XojPage>(612, 792);
        auto* layer = page->getSelectedLayer();
        const auto addText = [layer](double x, const char* contents) {
            auto text = std::make_unique<Text>();
            text->setText(contents);
            text->setTransformation(xoj::util::Matrix::TRANSLATION(x, 20));
            layer->addElement(std::move(text));
        };
        addText(20, "Back");
        addText(20, "Front");
        addText(200, "Unrelated");

        TextEditor editor(docctrl, page, docctrl->getDocumentTab()->getXournal()->getWidget(), 22, 22);
        EXPECT_EQ(editor.getTextElement()->getText(), "Front");
    }
};

TEST_F(OverlappingTextEditorTest, editsFrontmostOverlappingText) {}
