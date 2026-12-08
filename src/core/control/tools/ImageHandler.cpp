#include "ImageHandler.h"

#include <algorithm>  // for min
#include <fstream>
#include <memory>  // for __shared_ptr_access, make...
#include <sstream>
#include <string>   // for string
#include <utility>  // for operator==, pair

#include <glib-object.h>  // for g_object_unref
#include <glib.h>         // for g_error_free, g_free, GError

#include "control/DocumentControl.h"      // for DocumentControl
#include "control/MainControl.h"          // for MainControl
#include "control/tools/EditSelection.h"  // for EditSelection
#include "gui/DocumentTab.h"              // for DocumentTab
#include "gui/PageView.h"                 // for XojPageView
#include "gui/XournalView.h"              // for XournalView
#include "gui/dialog/XojOpenDlg.h"        // for showOpenImageDialog
#include "model/Image.h"
#include "model/Layer.h"            // for Layer
#include "model/PageRef.h"          // for PageRef
#include "model/XojPage.h"          // for XojPage
#include "undo/InsertUndoAction.h"  // for InsertUndoAction
#include "undo/UndoRedoHandler.h"   // for UndoRedoHandler
#include "util/XojMsgBox.h"         // for XojMsgBox
#include "util/i18n.h"              // for _
#include "util/raii/GObjectSPtr.h"  // for GObjectSPtr.h

ImageHandler::ImageHandler(DocumentControl* control): control(control) {}

ImageHandler::~ImageHandler() = default;


void ImageHandler::chooseAndCreateImage(std::function<void(std::unique_ptr<Image>)> callback) {
    xoj::OpenDlg::showOpenImageDialog(control->getMainControl()->getGtkWindow(), control->getSettings(), false,
                                      [cb = std::move(callback), ctrl = control](fs::path p, bool) {
                                          if (p.empty()) {
                                              return;
                                          }
                                          auto img = ImageHandler::createImageFromFile(p);

                                          if (!img) {
                                              XojMsgBox::showErrorToUser(ctrl->getMainControl()->getGtkWindow(),
                                                                         _("Failed to load image"));
                                              return;
                                          }
                                          cb(std::move(img));
                                      });
}

auto ImageHandler::createImageFromFile(const fs::path& p) -> std::unique_ptr<Image> {

    auto fileToString = [](const fs::path& p) {
        // This is the faster file dump I could come up with. Faster by 20% than g_file_load_contents (with -O3)
        std::ifstream stream(p, std::ios::binary);

        auto pos = stream.tellg();
        stream.seekg(0, std::ios_base::end);  // Go to the end
        auto size = stream.tellg() - pos;     // Get the size
        stream.seekg(pos);                    // Go back

        std::string s(as_unsigned(size), 0);  // Allocate
        stream.read(&s[0], size);             // Dump
        return s;
    };

    auto img = std::make_unique<Image>();
    try {
        img->setImage(fileToString(p));
    } catch (const std::ios_base::failure& e) {
        std::stringstream msg;
        msg << _("Error while opening image file: ") << p.string() << '\n'
            << "Error code: " << e.code() << '\n'
            << "Explanatory string: " << e.what();
        XojMsgBox::showErrorToUser(nullptr, msg.str());
        return nullptr;
    }
    // Render the image.
    if (auto opt = img->renderBuffer(); opt.has_value()) {
        // An error occurred
        XojMsgBox::showErrorToUser(nullptr, opt.value());
        return nullptr;
    }

    return img;
}

bool ImageHandler::addImageToDocument(std::unique_ptr<Image> img, PageRef page, DocumentControl* control,
                                      bool addUndoAction) {
    Layer* layer = page->getSelectedLayer();

    if (addUndoAction) {
        control->getUndoRedoHandler()->addUndoAction(std::make_unique<InsertUndoAction>(page, layer, img.get()));
    }

    XournalView* xournal = control->getDocumentTab()->getXournal();
    auto pageNr = xournal->getCurrentPage();
    auto* view = xournal->getViewFor(pageNr);

    if (view->getPage() != page) {
        g_warning("Active page changed while you selected the image. Aborting.");
        return false;
    }

    auto sel = SelectionFactory::createFromFloatingElement(control, page, layer, view, std::move(img));
    control->getDocumentTab()->getXournal()->setSelection(sel.release());
    return true;
}

static inline double getScalingToFitInPage(const xoj::util::Rectangle<double>& frame, PageRef page) {
    if (frame.x + frame.width > page->getWidth() || frame.y + frame.height > page->getHeight()) {
        double const maxScalingX = (page->getWidth() - frame.x) / frame.width;
        double const maxScalingY = (page->getHeight() - frame.y) / frame.height;
        return std::min(maxScalingX, maxScalingY);
    }
    return 1.;
}

void ImageHandler::automaticScaling(Image& img, const xoj::util::Point<double>& p, PageRef page) {
    double scaling = getScalingToFitInPage({p, img.getNaturalSize()}, page);
    img.setTransformation({scaling, 0, 0, scaling, p});
}

void ImageHandler::automaticScaling(Image& img, const xoj::util::Rectangle<double>& frame, PageRef page) {
    double scaling = getScalingToFitInPage(frame, page);

    if (auto [width, height] = img.getNaturalSize(); width > 0 && height > 0) [[likely]] {
        img.setTransformation(
                {scaling * frame.width / width, 0, 0, scaling * frame.height / height, frame.getOrigin()});
    } else {
        img.setTransformation({scaling, 0, 0, scaling, frame.getOrigin()});
    }
}

void ImageHandler::insertImageWithSize(PageRef page, const xoj::util::Rectangle<double>& space) {
    chooseAndCreateImage([space, page, ctrl = control](std::unique_ptr<Image> img) {
        xoj_assert(img);

        if (static_cast<int>(space.width) != 0 && static_cast<int>(space.height) != 0) {
            // scale down
            auto [width, height] = img->getNaturalSize();
            const double scaling = std::min(space.height / height, space.width / width);

            // center
            xoj::util::Point<double> move = space.getOrigin();
            if (scaling * height < space.height) {
                move.y += (space.height - scaling * height) * 0.5;
            }
            if (scaling * width < space.width) {
                move.x += (space.width - scaling * width) * 0.5;
            }

            img->setTransformation({scaling, 0, 0, scaling, move});
        } else {
            // zero space is selected, scale original image size down to fit on the page
            automaticScaling(*img, space.getOrigin(), page);
        }
        addImageToDocument(std::move(img), page, ctrl, true);
    });
}
