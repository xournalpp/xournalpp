/*
 * Xournal++
 *
 * Index Sidebar Page
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <cstddef>  // for size_t
#include <string>   // for string

#include <glib-object.h>  // for GObject, GParamSpec
#include <glib.h>         // for gulong
#include <gtk/gtk.h>      // for GtkWidget, GtkTreeListModel, GtkSingleSelection

#include "gui/IconNameHelper.h"               // for IconNameHelper
#include "gui/sidebar/AbstractSidebarPage.h"  // for AbstractSidebarPage
#include "model/DocumentChangeType.h"         // for DocumentChangeType
#include "util/raii/GObjectSPtr.h"

class Control;

class SidebarIndexPage: public AbstractSidebarPage {
public:
    explicit SidebarIndexPage(Control* control);
    ~SidebarIndexPage() override;

public:
    void enableSidebar() override;
    void disableSidebar() override;

    void layout() override;

    /**
     * @overwrite
     */
    std::string getName() override;

    /**
     * @overwrite
     */
    std::string getIconName() override;

    /**
     * @overwrite
     */
    bool hasData() override;

    /**
     * @overwrite
     */
    GtkWidget* getWidget() override;

    /**
     * @overwrite
     */
    void selectPageNr(size_t page, size_t pdfPage) override;

    /**
     * @overwrite
     */
    void documentChanged(DocumentChangeType type) override;

private:
    static void onSelectionChanged(GObject* selection, GParamSpec* pspec, SidebarIndexPage* sidebar);
    void clearModel();

private:
    /**
     * The ListView displaying the PDF bookmarks tree
     */
    xoj::util::WidgetSPtr listViewBookmarks;

    /**
     * The scrolled container wrapping the bookmark list view
     */
    xoj::util::WidgetSPtr scrollBookmarks;

    xoj::util::GObjectSPtr<GtkTreeListModel> treeModel;
    xoj::util::GObjectSPtr<GtkSingleSelection> selectionModel;

    /**
     * Signal handler ID for selection changes
     */
    gulong selectHandler = 0;

    /**
     * If there is something to display in the tree
     */
    bool hasContents = false;

    IconNameHelper iconNameHelper;
};
