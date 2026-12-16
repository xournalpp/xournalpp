/*
 * Xournal++
 *
 * Dialog for selecting a background color
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <deque>       // for deque
#include <functional>  // for function
#include <vector>      // for vector

#include <adwaita.h>
#include <gdk/gdk.h>  // for GdkRGBA
#include <gtk/gtk.h>  // for GtkWindow

#include "util/Color.h"
#include "util/raii/AliveFlag.h"
#include "util/raii/GObjectSPtr.h"
#include "util/raii/GtkWindowUPtr.h"

class Control;
class GladeSearchpath;

/**
 * Count of last background colors
 */
const int LAST_BACKGROUND_COLOR_COUNT = 9;


/**
 * Window for choosing the color of a page: a preview, a handful of paper colors, the colors used lately, and a hex
 * field / system color chooser for anything else.
 */
class SelectBackgroundColorDialog {
public:
    SelectBackgroundColorDialog(Control* control, std::function<void(Color)> callback);
    ~SelectBackgroundColorDialog();

    inline GtkWindow* getWindow() const { return window.get(); }

private:
    struct Swatch {
        SelectBackgroundColorDialog* dlg;
        GdkRGBA color;
        GtkWidget* area;
        GtkWidget* child;
        GtkFlowBox* box;
    };

    void addSwatch(GtkFlowBox* box, const GdkRGBA& color, const char* name);

    /// Make this the chosen color, updating the preview, the selection and (unless the user is typing) the hex field
    void setCurrent(const GdkRGBA& color, bool updateHexField = true);
    void syncSelection();

    void apply();
    void chooseWithSystemDialog();
    void onHexChanged();

    void loadLastUsedValuesFromSettings();
    void storeLastUsedValuesInSettings(const GdkRGBA& color);

    void drawPreview(cairo_t* cr, int width, int height);
    static void drawSwatch(cairo_t* cr, int width, int height, const Swatch& swatch, bool selected, GtkWidget* area);

private:
    Control* control{nullptr};
    std::function<void(Color)> callback;

    xoj::util::GtkWindowUPtr window;
    GtkWidget* preview = nullptr;
    GtkFlowBox* presetBox = nullptr;
    GtkFlowBox* recentBox = nullptr;
    GtkWidget* recentGroup = nullptr;
    GtkWidget* hexRow = nullptr;

    GdkRGBA current{};
    bool syncing = false;  ///< Ignore selection / text change signals we cause ourselves

    /// Last used background colors (stored in settings), most recent first
    std::vector<GdkRGBA> lastBackgroundColors;

    std::deque<Swatch> swatches;  ///< Stable addresses: handed to the draw functions

    xoj::util::GObjectSPtr<GtkColorDialog> systemDialog;
    xoj::util::GObjectSPtr<GCancellable> cancellable;
    xoj::util::AliveFlag aliveFlag;
};
