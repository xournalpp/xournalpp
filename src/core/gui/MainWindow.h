/*
 * Xournal++
 *
 * The Main window
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <array>    // for array
#include <atomic>   // for atomic_bool
#include <cstddef>  // for size_t
#include <functional>  // for function
#include <memory>   // for unique_ptr
#include <string>   // for string

#include <adwaita.h>      // for AdwOverlaySplitView, AdwToastOverlay, AdwToolbarView
#include <gdk/gdk.h>      // for GdkDrop, GdkMonitor, GdkSurface
#include <glib-object.h>  // for GClosure, GObject, GParamSpec, GValue
#include <glib.h>         // for gpointer, gboolean, gulong
#include <gtk/gtk.h>      // for GtkWidget, GtkWindow, GtkDropTarget

#include "util/Point.h"
#include "util/raii/AliveFlag.h"
#include "util/raii/GObjectSPtr.h"

#include "GladeGui.h"            // for GladeGui
#include "ToolbarDefinitions.h"  // for TOOLBAR_DEFINITIONS_LEN

class Control;
class Layout;
class SpinPageAdapter;
class ScrollHandling;
class ToolMenuHandler;
class ToolbarData;
class ToolbarModel;
class XournalView;
class PdfFloatingToolbox;
class GladeSearchpath;

class Menubar;
class CommandPalette;
class ShortcutSheet;

typedef std::array<xoj::util::WidgetSPtr, TOOLBAR_DEFINITIONS_LEN> ToolbarWidgetArray;

class MainWindow: public GladeGui {
public:
    MainWindow(GladeSearchpath* gladeSearchPath, Control* control, GtkApplication* parent);
    ~MainWindow() override;

    void populate(GladeSearchpath* gladeSearchPath);

public:
    GMenuModel* getMenuModel() const;

    void show(GtkWindow* parent) override;

    void toolbarSelected(const std::string& id);
    void toolbarSelected(ToolbarData* d);
    ToolbarData* getSelectedToolbar() const;

private:
    const ToolbarData* clearToolbar();
    void loadToolbar(ToolbarData* d);

public:
    /**
     * reloadToolbars reloads the currently selected toolbar
     *
     * This is especially useful when a change in the SettingsDialog should be reflected right away
     */
    void reloadToolbars();

    void updatePageNumbers(size_t page, size_t pagecount, size_t pdfpage);

    void setMaximized(bool maximized);
    bool isMaximized() const;

    void setFullscreen(bool enabled) const;

    bool isDarkTheme() const;

    XournalView* getXournal() const;

    /// Document name (with a dot when modified) and its folder as tooltip, shown in the status line.
    void setDocumentTitle(const std::string& title, const std::string& subtitle);
    /// After a document finished opening: give the canvas keyboard focus (so single-key tools work at once) unless
    /// the user is typing somewhere (text box, search field, palette).
    void focusCanvasAfterLoad();
    void openCommandPalette();
    void openShortcutSheet();
    void openMainMenu();
    void setSidebarVisible(bool visible);
    void setToolbarVisible(bool visible);

    Control* getControl() const;

    PdfFloatingToolbox* getPdfToolbox() const;

    void updateScrollbarSidebarPosition();

    void setUndoDescription(const std::string& description);
    void setRedoDescription(const std::string& description);

    ToolbarModel* getToolbarModel() const;
    ToolMenuHandler* getToolMenuHandler() const;

    void setDynamicallyGeneratedSubmenuDisabled(bool disabled);

    void updateToolbarMenu();
    void updateColorscheme();

    Layout* getLayout() const;

    [[maybe_unused]] Menubar* getMenubar() const;

    AdwToastOverlay* getToastOverlay() const;

    /**
     * Disable kinetic scrolling if there is a touchscreen device that was manually mapped to another enabled input
     * device class. This is required so the GtkScrolledWindow does not swallow all the events.
     */
    void setGtkTouchscreenScrollingForDeviceMapping();
    void setGtkTouchscreenScrollingEnabled(bool enabled);

    /// Infer the window's DPI from available monitor info and use it to set the default zoom value.
    void setDPI() const;
    /// Hide the canvas until the window's monitor (and so the DPI that sizes the pages) is known
    void hideCanvasUntilDpiKnown();
    void revealCanvas();

private:
    void initXournalWidget();
    void initHeaderBar();
    /// Keep pages and zoom-to-fit clear of the floating color card.
    void updateCanvasInset();
    void focusCanvas();
    /// True when keyboard focus sits on a toolbar, header or color card widget (never a text field).
    bool focusIsOnToolChrome();

    void createToolbar();

    void onMonitorChanged(GdkMonitor* monitor);
    void disconnectSurfaceMonitor();

    /**
     * Window close Button is pressed
     */
    static gboolean closeRequestCallback(GtkWindow* window, Control* control);

    /**
     * Window is maximized/minimized
     */
    static void windowMaximizedCallback(GObject* window, GParamSpec*, MainWindow* win);

    /**
     * Callbacks for drag & drop onto main window
     */
    static gboolean dropAcceptCallback(GtkDropTarget* target, GdkDrop* drop, MainWindow* win);
    static gboolean dropReceivedCallback(GtkDropTarget* target, const GValue* value, double x, double y,
                                         MainWindow* win);

    /**
     * Load Overall CSS file with custom icons, other styling and potentially, user changes
     */
    void loadMainCSS(GladeSearchpath* gladeSearchPath, const gchar* cssFilename);

private:
    Control* control;

    std::unique_ptr<XournalView> xournal;
    GtkWidget* winXournal = nullptr;
    std::unique_ptr<ScrollHandling> scrollHandling;

    std::atomic_bool gtkTouchscreenScrollingEnabled{true};

    std::unique_ptr<PdfFloatingToolbox> pdfFloatingToolBox;

    // Toolbars
    std::unique_ptr<ToolMenuHandler> toolbar;
    ToolbarData* selectedToolbar = nullptr;

    std::unique_ptr<Menubar> menubar;

    bool maximized = false;
    bool darkMode = false;

    ToolbarWidgetArray toolbarWidgets;

    bool sidebarVisible = true;

    /// The last monitor the window has been moved to -- used for setting dpi
    GdkMonitor* lastMonitor = nullptr;
    GdkSurface* monitoredSurface = nullptr;
    gulong enterMonitorHandlerId = 0;
    guint revealCanvasTimeoutId = 0;

    /// Queued UI-thread work checks this token; it expires with the window, so late callbacks become no-ops.
    xoj::util::AliveFlag aliveFlag;
    /// Like Util::execInUiThread, but skipped if the MainWindow was destroyed before the idle ran.
    void execInUiThreadSafe(std::function<void()> callback);

    xoj::util::GObjectSPtr<GtkCssProvider> cssProvider;
    std::vector<xoj::util::GObjectSPtr<GCancellable>> activeDropCancellables;

    AdwToolbarView* toolbarView = nullptr;
    AdwHeaderBar* headerBar = nullptr;
    GtkLabel* statusFile = nullptr;
    std::unique_ptr<CommandPalette> commandPalette;
    std::unique_ptr<ShortcutSheet> shortcutSheet;
    /// Always-present widget at the top centre of the content: palette, shortcut sheet and the main menu anchor here
    /// (the header bar is hidden in fullscreen/presentation mode)
    GtkWidget* popoverAnchor = nullptr;
    /// The primary menu popover used while the header bar (and so its menu button) is hidden
    GtkWidget* anchoredMainMenu = nullptr;
    AdwToastOverlay* toastOverlay = nullptr;
    AdwOverlaySplitView* splitView = nullptr;
    xoj::util::WidgetSPtr mainContentWidget;
    xoj::util::WidgetSPtr sidebarWidget;
};
