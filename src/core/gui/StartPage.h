/*
 * Xournal++
 *
 * Start page
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <gtk/gtk.h>

#include "util/raii/GObjectSPtr.h"

class MainControl;
class GladeSearchpath;

class StartPage final {
public:
    StartPage(GladeSearchpath* gladeSearchPath, MainControl& control);
    ~StartPage();

    GtkWidget* getWidget() const;  ///< The content

private:
    MainControl& control;

    xoj::util::WidgetSPtr widget;
};
