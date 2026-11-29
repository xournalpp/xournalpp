/*
 * Xournal++
 *
 * Part of the customizable toolbars
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <cstddef>  // for size_t
#include <memory>   // for unique_ptr
#include <string>   // for string

#include <gdk-pixbuf/gdk-pixbuf.h>  // for GdkPixbuf
#include <gtk/gtk.h>                // for GtkWidget, GtkToolItem, GTK_ORIEN...

#include "gui/IconNameHelper.h"
#include "gui/widgets/SpinPageAdapter.h"
#include "util/raii/GObjectSPtr.h"  // for WidgetSPtr

#include "AbstractToolItem.h"  // for AbstractToolItem

class MainControl;

class ToolPageSpinner: public AbstractToolItem, public SpinPageListener {
public:
    ToolPageSpinner(std::string id, IconNameHelper iconNameHelper, MainControl* ctrl);
    ~ToolPageSpinner() override;

public:
    /// Propagates the info to all instances of the Page Spinner
    void setPageInfo(size_t currentPage, size_t pageCount, size_t pdfPage);
    std::string getToolDisplayName() const override;
    xoj::util::WidgetSPtr createItem(bool horizontal) override;

    /// Callback from the UI: asks the active document control to change the active page. WARNING Indices start at 1.
    void pageChanged(size_t n) override;

protected:
    GtkWidget* getNewToolIcon() const override;

    class Instance;
    void removeInstance(Instance* instance);

private:
    IconNameHelper iconNameHelper;
    MainControl* ctrl;

    std::vector<Instance*> instances;
};
