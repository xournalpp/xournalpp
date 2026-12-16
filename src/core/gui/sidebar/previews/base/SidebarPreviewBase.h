/*
 * Xournal++
 *
 * Base class for prviews in the sidebar
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <cstddef>  // for size_t
#include <memory>   // for unique_ptr
#include <vector>   // for vector

#include <gtk/gtk.h>  // for GtkWidget, GtkAllocation

#include "gui/sidebar/AbstractSidebarPage.h"  // for AbstractSidebarPage
#include "model/DocumentChangeType.h"         // for DocumentChangeType
#include "util/Util.h"
#include "util/raii/GObjectSPtr.h"
#include "util/raii/GSourceURef.h"

class PdfCache;
class SidebarLayout;
class SidebarPreviewBaseEntry;
class Control;

class SidebarPreviewBase: public AbstractSidebarPage {
public:
    SidebarPreviewBase(Control* control, const char* menuId, const char* toolbarId);
    ~SidebarPreviewBase() override;

public:
    void enableSidebar() override;
    void disableSidebar() override;

    /**
     * Layout the pages to the current size of the sidebar
     */
    void layout() override;

    /**
     * Update the preview images
     */
    virtual void updatePreviews() = 0;

    /**
     * @overwrite
     */
    bool hasData() override;

    /**
     * @overwrite
     */
    GtkWidget* getWidget() override;

    /**
     * Gets the zoom factor for the previews
     */
    double getZoom() const;

    /**
     * Gets the PDF cache for preview rendering
     */
    PdfCache* getCache();

    /// True only when this sidebar page is enabled and mapped on screen (false when hidden in AdwOverlaySplitView).
    bool isDisplayed() const;

public:
    // DocumentListener interface (only the part handled by SidebarPreviewBase)
    void documentChanged(DocumentChangeType type) override;
    void pageInserted(size_t page) override;
    void pageDeleted(size_t page) override;

protected:
    static bool scrollToPreviewCallback(SidebarPreviewBase* sidebar);
    bool tryScrollToPreview();
    void requestScrollToPreview();

    /// The width of the sidebar has changed
    void newWidth(double width);

public:
    /**
     * Opens a context menu, at the given position relative to sourceWidget.
     */
    void openPreviewContextMenu(GtkWidget* sourceWidget, double x, double y);

private:
    static void onMapped(GtkWidget*, SidebarPreviewBase* self);

    /**
     * The Zoom of the previews
     */
    double zoom = 0.15;

    /// last recorded width of the sidebar
    double lastWidth = -1;

    /**
     * For preview rendering
     */
    std::unique_ptr<PdfCache> cache;

    xoj::util::GSourceURef scrollIdle;
    bool pendingScrollToSelected = false;
    bool scrollRetryUsed = false;
    gulong mapSignalId = 0;
    gulong adjPageSizeSignalId = 0;

protected:
    /// The scrollable area with the miniatures
    xoj::util::WidgetSPtr scrollableBox;

    /// Main box, containing the scrollable area and the toolbar.
    xoj::util::WidgetSPtr mainBox;

    /// The widget within the scrollable area with the page miniatures
    xoj::util::GObjectSPtr<GtkFixed> miniaturesContainer;

    /**
     * The context menu to display when a miniature is right-clicked.
     * It is a GtkPopoverMenu parented (gtk_widget_set_parent()) by this->mainBox.
     */
    xoj::util::GObjectSPtr<GtkPopoverMenu> contextMenu;

    /**
     * The currently selected entry in the sidebar, starting from 0
     * -1 means no valid selection
     */
    size_t selectedEntry = npos;

    /**
     * The previews
     */
    std::vector<std::unique_ptr<SidebarPreviewBaseEntry>> previews;

    /**
     * The sidebar is enabled
     */
    bool enabled = false;

    friend class SidebarLayout;
};
