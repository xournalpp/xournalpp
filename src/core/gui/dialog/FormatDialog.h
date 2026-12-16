/*
 * Xournal++
 *
 * The page format dialog
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <functional>
#include <memory>  // for unique_ptr
#include <vector>  // for vector

#include <adwaita.h>
#include <gtk/gtk.h>  // for GtkToggleButton, GtkWindow

#include "gui/Builder.h"
#include "gui/PaperFormatUtils.h"  // for PaperFormatMenuOptionVector
#include "util/raii/GtkWindowUPtr.h"

class GladeSearchpath;
class Settings;

namespace xoj::popup {
class FormatDialog {
public:
    FormatDialog(GladeSearchpath* gladeSearchPath, Settings* settings, double width, double height,
                 std::function<void(double w, double h)> callback);

    inline GtkWindow* getWindow() const { return window.get(); }

private:
    enum Orientation { ORIENTATION_NOT_DEFINED, ORIENTATION_LANDSCAPE, ORIENTATION_PORTRAIT };

    void setOrientation(Orientation orientation);
    void setSpinValues(double width, double heigth);

    static void portraitSelectedCb(GtkToggleButton* bt, FormatDialog* dlg);
    static void landscapeSelectedCb(GtkToggleButton* bt, FormatDialog* dlg);
    static void cbFormatChangedCb(GObject* widget, GParamSpec*, FormatDialog* dlg);
    static void cbUnitChanged(GObject* widget, GParamSpec*, FormatDialog* dlg);
    static void spinValueChangedCb(GObject*, GParamSpec*, FormatDialog* dlg);
    static void reset(FormatDialog* self);
    /// Orientation toggles, template selection and the preview follow the width and height
    void syncWithSize();
    void updatePreview();

private:
    Settings* settings = nullptr;

    PaperFormatUtils::PaperFormatMenuOptionVector paperSizes;

    Orientation orientation = ORIENTATION_NOT_DEFINED;
    int selectedScale = 0;
    double scale = 0;

    double origWidth = 0;
    double origHeight = 0;

    bool ignoreSpinChange = false;


    AdwComboRow* paperTemplatesDropDown;
    AdwSpinRow* widthSpin;
    AdwSpinRow* heightSpin;
    GtkWidget* previewArea;
    GtkLabel* summaryLabel;
    GtkToggleButton* landscapeButton;
    GtkToggleButton* portraitButton;

    xoj::util::GtkWindowUPtr window;
    std::function<void(double w, double h)> callbackFun;
};
};  // namespace xoj::popup
