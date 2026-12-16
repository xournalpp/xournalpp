/*
 * Xournal++
 *
 * Image view
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <string>  // for string

#include <cairo.h>  // for cairo_t

#include "model/BackgroundImage.h"  // for BackgroundImage
#include "util/Util.h"              // for npos

#include "BaseElementView.h"  // for BaseElementView

class BackgroundSelectDialogBase;


class ImageElementView: public BaseElementView {
public:
    ImageElementView(size_t id, BackgroundSelectDialogBase* dlg);
    ~ImageElementView() override;

protected:
    void paintContents(cairo_t* cr) override;
    double getContentWidth() override;
    double getContentHeight() override;
    std::string getTitle() override;
    std::string getSubtitle() override;

private:
    BackgroundImage backgroundImage;

    friend class ImagesDialog;
};
