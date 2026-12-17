#include "MainWindow.h"

#include <algorithm>
#include <string>
#include <vector>

#include <adwaita.h>
#include <gdk-pixbuf/gdk-pixbuf.h>  // for gdk_pixbuf_new_from_stream
#include <gdk/gdk.h>                // for gdk_display_get_default
#include <gio/gio.h>                // for g_cancellable_is_cancelled
#include <gtk/gtk.h>

#include "control/AudioController.h"                    // for AudioController
#include "control/Control.h"                            // for Control
#include "control/DeviceListHelper.h"                   // for getSourceMapping
#include "control/ScrollHandler.h"                      // for ScrollHandler
#include "control/actions/ActionDatabase.h"             // for ActionDatabase
#include "control/jobs/XournalScheduler.h"              // for XournalScheduler
#include "control/layer/LayerController.h"              // for LayerController
#include "control/settings/Settings.h"                  // for Settings
#include "control/settings/SettingsEnums.h"             // for SCROLLBAR_HIDE_HORIZONTAL
#include "control/zoom/ZoomControl.h"                   // for ZoomControl
#include "gui/CommandPalette.h"                         // for CommandPalette
#include "gui/GladeGui.h"                               // for GladeGui
#include "gui/Layout.h"                                 // for Layout
#include "gui/PdfFloatingToolbox.h"                     // for PdfFloatingToolbox
#include "gui/SearchBar.h"                              // for SearchBar
#include "gui/ShortcutSheet.h"                          // for ShortcutSheet
#include "gui/inputdevices/BareKeyShortcuts.h"          // for handleBareKey
#include "gui/inputdevices/InputEvents.h"               // for INPUT_DEVICE_TOUCHSCREEN
#include "gui/menus/menubar/Menubar.h"                  // for Menubar
#include "gui/menus/menubar/ToolbarSelectionSubmenu.h"  // for ToolbarSelectionSubmenu
#include "gui/scroll/ScrollHandling.h"                  // for ScrollHandling
#include "gui/sidebar/Sidebar.h"                        // for Sidebar
#include "gui/toolbarMenubar/ToolMenuHandler.h"         // for ToolMenuHandler
#include "gui/toolbarMenubar/model/ToolbarData.h"       // for ToolbarData
#include "gui/toolbarMenubar/model/ToolbarModel.h"      // for ToolbarModel
#include "gui/widgets/SpinPageAdapter.h"                // for SpinPageAdapter
#include "gui/widgets/XournalWidget.h"                  // for gtk_xournal_get_layout
#include "util/GtkUtil.h"                               // for getWidgetDPI
#include "util/PathUtil.h"                              // for getConfigFile
#include "util/StringUtils.h"                           // for char_cast
#include "util/Util.h"                                  // for execInUiThread, npos
#include "util/XojMsgBox.h"                             // for XojMsgBox
#include "util/glib_casts.h"                            // for wrap_for_once_v
#include "util/i18n.h"                                  // for FS, _F
#include "util/raii/CStringWrapper.h"
#include "util/raii/GLibGuards.h"
#include "util/raii/GSourceURef.h"
#include "util/raii/GVariantSPtr.h"

#include "GladeSearchpath.h"     // for GladeSearchpath
#include "ToolbarDefinitions.h"  // for TOOLBAR_DEFINITIONS
#include "XournalView.h"         // for XournalView
#include "config-dev.h"          // for TOOLBAR_CONFIG
#include "filesystem.h"          // for path, exists

using std::string;

namespace {

void registerMenuAccelerators(GtkApplication* application, GMenuModel* model) {
    for (int i = 0; i < g_menu_model_get_n_items(model); ++i) {
        for (const char* link: {G_MENU_LINK_SECTION, G_MENU_LINK_SUBMENU}) {
            xoj::util::GObjectSPtr<GMenuModel> child(g_menu_model_get_item_link(model, i, link), xoj::util::adopt);
            if (child) {
                registerMenuAccelerators(application, child.get());
            }
        }

        xoj::util::GVariantSPtr accel(g_menu_model_get_item_attribute_value(model, i, "accel", G_VARIANT_TYPE_STRING),
                                      xoj::util::adopt);
        xoj::util::GVariantSPtr action(
                g_menu_model_get_item_attribute_value(model, i, G_MENU_ATTRIBUTE_ACTION, G_VARIANT_TYPE_STRING),
                xoj::util::adopt);
        if (!accel || !action) {
            continue;
        }
        xoj::util::GVariantSPtr target(
                g_menu_model_get_item_attribute_value(model, i, G_MENU_ATTRIBUTE_TARGET, nullptr), xoj::util::adopt);
        auto name = xoj::util::OwnedCString::assumeOwnership(
                g_action_print_detailed_name(g_variant_get_string(action.get(), nullptr), target.get()));
        const char* shortcuts[] = {g_variant_get_string(accel.get(), nullptr), nullptr};
        gtk_application_set_accels_for_action(application, name.get(), shortcuts);
    }
}

void themeCallback(GObject*, GParamSpec*, gpointer data) { static_cast<MainWindow*>(data)->updateColorscheme(); }

constexpr gsize MAX_DROP_FILE_BYTES = 64UL * 1024UL * 1024UL;
constexpr gsize DROP_CHUNK_BYTES = 256UL * 1024UL;
constexpr int MAX_DROPPED_FILES = 3;

struct DropFileAsyncState {
    MainWindow* win = nullptr;
    xoj::util::AliveToken alive;
    xoj::util::GObjectSPtr<GCancellable> cancellable;
    xoj::util::GObjectSPtr<GInputStream> stream;
    GByteArray* data = nullptr;
    xoj::util::GSourceURef timeoutId;

    DropFileAsyncState(MainWindow* win, xoj::util::AliveToken alive, xoj::util::GObjectSPtr<GCancellable> cancellable):
            win(win), alive(std::move(alive)), cancellable(std::move(cancellable)), data(g_byte_array_new()) {}

    ~DropFileAsyncState() {
        timeoutId.cancel();
        if (data) {
            g_byte_array_free(data, TRUE);
            data = nullptr;
        }
    }
};

void readNextDropChunk(DropFileAsyncState* st);

void onDropPixbufReady(GObject* source, GAsyncResult* res, gpointer userData) {
    std::unique_ptr<DropFileAsyncState> st(static_cast<DropFileAsyncState*>(userData));
    st->timeoutId.cancel();
    xoj::util::GErrorGuard err{};
    xoj::util::GObjectSPtr<GdkPixbuf> pixbuf(gdk_pixbuf_new_from_stream_finish(res, xoj::util::out_ptr(err)),
                                             xoj::util::adopt);
    if (!st->alive) {
        return;
    }
    if (pixbuf) {
        st->win->getControl()->clipboardPasteImage(pixbuf.get());
    } else if (err && !g_error_matches(err.get(), G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        g_warning("Failed to decode dropped image: %s", err->message);
    }
    (void)source;
}

void onDropChunkReady(GObject* source, GAsyncResult* res, gpointer userData) {
    auto* st = static_cast<DropFileAsyncState*>(userData);
    xoj::util::GErrorGuard err{};
    GBytes* chunk = g_input_stream_read_bytes_finish(G_INPUT_STREAM(source), res, xoj::util::out_ptr(err));

    if (!st->alive) {
        if (chunk) {
            g_bytes_unref(chunk);
        }
        g_input_stream_close_async(st->stream.get(), G_PRIORITY_DEFAULT, nullptr, nullptr, nullptr);
        delete st;
        return;
    }

    if (err) {
        if (!g_error_matches(err.get(), G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
            g_warning("Failed to read dropped file: %s", err->message);
        }
        g_input_stream_close_async(st->stream.get(), G_PRIORITY_DEFAULT, nullptr, nullptr, nullptr);
        delete st;
        return;
    }

    if (g_bytes_get_size(chunk) == 0) {
        g_bytes_unref(chunk);
        g_input_stream_close_async(st->stream.get(), G_PRIORITY_DEFAULT, nullptr, nullptr, nullptr);
        GBytes* allBytes = g_byte_array_free_to_bytes(st->data);
        st->data = nullptr;
        xoj::util::GObjectSPtr<GInputStream> memIn(g_memory_input_stream_new_from_bytes(allBytes), xoj::util::adopt);
        g_bytes_unref(allBytes);
        gdk_pixbuf_new_from_stream_async(memIn.get(), st->cancellable.get(), onDropPixbufReady, st);
        return;
    }

    gsize len = 0;
    const void* ptr = g_bytes_get_data(chunk, &len);
    if (st->data->len + len > MAX_DROP_FILE_BYTES) {
        g_warning("Dropped file exceeds maximum allowed size (%zu bytes); ignoring", MAX_DROP_FILE_BYTES);
        g_bytes_unref(chunk);
        g_input_stream_close_async(st->stream.get(), G_PRIORITY_DEFAULT, nullptr, nullptr, nullptr);
        delete st;
        return;
    }

    g_byte_array_append(st->data, static_cast<const guint8*>(ptr), static_cast<guint>(len));
    g_bytes_unref(chunk);
    readNextDropChunk(st);
}

void readNextDropChunk(DropFileAsyncState* st) {
    g_input_stream_read_bytes_async(st->stream.get(), DROP_CHUNK_BYTES, G_PRIORITY_DEFAULT, st->cancellable.get(),
                                    onDropChunkReady, st);
}

void onDropFileReadReady(GObject* source, GAsyncResult* res, gpointer userData) {
    auto* st = static_cast<DropFileAsyncState*>(userData);
    xoj::util::GErrorGuard err{};
    xoj::util::GObjectSPtr<GFileInputStream> fileIn(g_file_read_finish(G_FILE(source), res, xoj::util::out_ptr(err)),
                                                    xoj::util::adopt);
    if (!st->alive) {
        delete st;
        return;
    }
    if (!fileIn) {
        if (err && !g_error_matches(err.get(), G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
            g_warning("Failed to open dropped file: %s", err->message);
        }
        delete st;
        return;
    }
    st->stream.reset(G_INPUT_STREAM(fileIn.release()), xoj::util::adopt);
    readNextDropChunk(st);
}

auto textureToPixbuf(GdkTexture* texture) -> xoj::util::GObjectSPtr<GdkPixbuf> {
    if (!texture) {
        return {};
    }
    GBytes* pngBytes = gdk_texture_save_to_png_bytes(texture);
    if (!pngBytes) {
        return {};
    }
    GInputStream* memIn = g_memory_input_stream_new_from_bytes(pngBytes);
    GError* err = nullptr;
    GdkPixbuf* pixbuf = gdk_pixbuf_new_from_stream(memIn, nullptr, &err);
    g_object_unref(memIn);
    g_bytes_unref(pngBytes);
    if (err) {
        g_warning("Failed to convert dropped texture to GdkPixbuf: %s", err->message);
        g_error_free(err);
    }
    return xoj::util::GObjectSPtr<GdkPixbuf>(pixbuf, xoj::util::adopt);
}

}  // namespace

MainWindow::MainWindow(GladeSearchpath* gladeSearchPath, Control* control, GtkApplication* parent):
        GladeGui(gladeSearchPath, "main.ui", "mainWindow"),
        control(control),
        toolbar(std::make_unique<ToolMenuHandler>(control, this)),
        menubar(std::make_unique<Menubar>()) {
    gtk_window_set_application(GTK_WINDOW(getWindow()), parent);

    toolbarView = ADW_TOOLBAR_VIEW(get("toolbarView"));
    popoverAnchor = get("popoverAnchor");
    toastOverlay = ADW_TOAST_OVERLAY(get("toastOverlay"));
    splitView = ADW_OVERLAY_SPLIT_VIEW(get("splitView"));
    mainContentWidget.reset(get("boxContents"), xoj::util::ref);
    sidebarWidget.reset(get("sidebar"), xoj::util::ref);

    loadMainCSS(gladeSearchPath, "xournalpp.css");

    GtkOverlay* overlay = GTK_OVERLAY(get("mainOverlay"));
    this->pdfFloatingToolBox = std::make_unique<PdfFloatingToolbox>(this, overlay);

    for (size_t i = 0; i < TOOLBAR_DEFINITIONS_LEN; i++) {
        this->toolbarWidgets[i].reset(get(TOOLBAR_DEFINITIONS[i].guiName), xoj::util::ref);
    }

    initXournalWidget();
    initHeaderBar();

    // Keys that reach the window unhandled while a toolbar button has focus: Esc hands the keyboard back to the
    // canvas, and the bare tool keys (P, R, 1-0, [ ] ...) work as if the canvas had focus.
    {
        GtkEventController* keys = gtk_event_controller_key_new();
        gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_BUBBLE);
        g_signal_connect(keys, "key-pressed",
                         G_CALLBACK(+[](GtkEventControllerKey*, guint keyval, guint keycode, GdkModifierType state,
                                        gpointer self) -> gboolean {
                             auto* win = static_cast<MainWindow*>(self);
                             if (!win->focusIsOnToolChrome()) {
                                 return false;
                             }
                             const auto mods = state & gtk_accelerator_get_default_mod_mask();
                             if (keyval == GDK_KEY_Escape && mods == 0) {
                                 // Do what Esc does on the canvas too (e.g. after picking a font while typing,
                                 // the keyboard is on the font button but Esc is meant for the text box).
                                 if (win->control->getTextEditor()) {
                                     win->xournal->endTextAllPages();
                                 } else if (win->xournal->getSelection()) {
                                     win->xournal->clearSelection();
                                 }
                                 win->focusCanvas();
                                 return true;
                             }
                             if (xoj::keys::handleBareKey(win->control, keyval, state, true, keycode)) {
                                 win->focusCanvas();
                                 return true;
                             }
                             return false;
                         }),
                         this);
        gtk_widget_add_controller(GTK_WIDGET(this->window), keys);
    }
    g_signal_connect(get("floatingPalette"), "notify::visible", G_CALLBACK(+[](GObject*, GParamSpec*, gpointer self) {
                         auto* win = static_cast<MainWindow*>(self);
                         win->execInUiThreadSafe([win]() { win->updateCanvasInset(); });
                     }),
                     this);

    setSidebarVisible(control->getSettings()->isSidebarVisible());

    g_signal_connect(this->splitView, "notify::show-sidebar", G_CALLBACK(+[](GObject* obj, GParamSpec*, gpointer self) {
                         auto* win = static_cast<MainWindow*>(self);
                         win->sidebarVisible = adw_overlay_split_view_get_show_sidebar(ADW_OVERLAY_SPLIT_VIEW(obj));
                     }),
                     this);

    // Window handler
    g_signal_connect(this->window, "close-request", G_CALLBACK(closeRequestCallback), this->control);
    g_signal_connect(this->window, "notify::maximized", xoj::util::wrap_for_g_callback_v<windowMaximizedCallback>,
                     this);

    // Monitor change detection via GdkSurface::enter-monitor
    g_signal_connect(this->window, "realize", G_CALLBACK(+[](GtkWidget* widget, gpointer self) {
                         auto* win = static_cast<MainWindow*>(self);
                         win->disconnectSurfaceMonitor();
                         GdkSurface* surface = gtk_native_get_surface(GTK_NATIVE(widget));
                         if (!surface) {
                             return;
                         }
                         win->monitoredSurface = surface;
                         GdkDisplay* display = gdk_surface_get_display(surface);
                         GdkMonitor* monitor = display ? gdk_display_get_monitor_at_surface(display, surface) : nullptr;
                         // The page size depends on the screen DPI, and on Wayland the monitor (hence the DPI) is only
                         // known once the compositor reports it, after the first frame. Keep the canvas hidden until
                         // then, so the page appears once at its final size instead of jumping from a guessed size.
                         if (win->getControl()->getSettings()->getDisplayDpi() != -1) {
                             win->setDPI();  // a calibrated DPI does not depend on the monitor
                             win->revealCanvas();
                         } else if (!monitor) {
                             win->hideCanvasUntilDpiKnown();
                         }
                         win->onMonitorChanged(monitor);
                         win->enterMonitorHandlerId = g_signal_connect(
                                 surface, "enter-monitor", G_CALLBACK(+[](GdkSurface*, GdkMonitor* m, gpointer data) {
                                     static_cast<MainWindow*>(data)->onMonitorChanged(m);
                                 }),
                                 win);
                     }),
                     this);
    g_signal_connect(this->window, "unrealize", G_CALLBACK(+[](GtkWidget*, gpointer self) {
                         static_cast<MainWindow*>(self)->disconnectSurfaceMonitor();
                     }),
                     this);

    updateScrollbarSidebarPosition();

    gtk_window_set_default_size(GTK_WINDOW(this->window), control->getSettings()->getMainWndWidth(),
                                control->getSettings()->getMainWndHeight());

    if (control->getSettings()->isMainWndMaximized()) {
        gtk_window_maximize(GTK_WINDOW(this->window));
    } else {
        gtk_window_unmaximize(GTK_WINDOW(this->window));
    }

    // Drag and Drop (external files, textures, or text)
    GtkDropTarget* dropTarget = gtk_drop_target_new(G_TYPE_INVALID, GDK_ACTION_COPY);
    GType dropTypes[] = {GDK_TYPE_FILE_LIST, GDK_TYPE_TEXTURE, G_TYPE_STRING};
    gtk_drop_target_set_gtypes(dropTarget, dropTypes, G_N_ELEMENTS(dropTypes));
    g_signal_connect(dropTarget, "accept", G_CALLBACK(dropAcceptCallback), this);
    g_signal_connect(dropTarget, "drop", G_CALLBACK(dropReceivedCallback), this);
    gtk_widget_add_controller(this->window, GTK_EVENT_CONTROLLER(dropTarget));

    AdwStyleManager* styleManager = adw_style_manager_get_default();
    g_signal_connect(styleManager, "notify::dark", G_CALLBACK(themeCallback), this);
    g_signal_connect(styleManager, "notify::color-scheme", G_CALLBACK(themeCallback), this);

    updateColorscheme();
}

void MainWindow::populate(GladeSearchpath* gladeSearchPath) {
    toolbar->populate(gladeSearchPath);
    menubar->populate(gladeSearchPath, this);

    if (auto* model = menubar->getModel()) {
        // Nested (cascading) like a menubar: each submenu sizes to its own content and Right/Left walk the tree.
        GtkWidget* primary = gtk_popover_menu_new_from_model_full(model, GTK_POPOVER_MENU_NESTED);
        gtk_menu_button_set_popover(GTK_MENU_BUTTON(get("primaryMenuButton")), primary);
        // The menu displays the model's accelerators. GTK4 needs them registered on the application.
        registerMenuAccelerators(gtk_window_get_application(GTK_WINDOW(this->window)), model);
    }

    // need to create tool buttons registered in plugins, so they can be added to toolbars
    control->registerPluginToolButtons(this->toolbar.get());

    createToolbar();

    setToolbarVisible(control->getSettings()->isToolbarVisible());
}

GMenuModel* MainWindow::getMenuModel() const { return menubar->getModel(); }

void MainWindow::execInUiThreadSafe(std::function<void()> callback) {
    Util::execInUiThread([alive = aliveFlag.token(), callback = std::move(callback)]() {
        if (alive) {
            callback();
        }
    });
}

MainWindow::~MainWindow() {
    // Expire pending UI-thread callbacks and detach handlers that carry `this`: the GtkWindow itself is only
    // destroyed later, in ~GladeGui, and its signals must not reach this object any more.
    aliveFlag.invalidate();
    for (auto& cancellable: activeDropCancellables) {
        if (cancellable) {
            g_cancellable_cancel(cancellable.get());
        }
    }
    activeDropCancellables.clear();
    if (cssProvider) {
        if (GdkDisplay* display = gdk_display_get_default()) {
            gtk_style_context_remove_provider_for_display(display, GTK_STYLE_PROVIDER(cssProvider.get()));
        }
        cssProvider.reset();
    }
    if (this->window) {
        g_signal_handlers_disconnect_by_data(this->window, this);
        g_signal_handlers_disconnect_by_data(this->window, this->control);
        if (this->splitView) {
            g_signal_handlers_disconnect_by_data(this->splitView, this);
        }
        if (GtkWidget* palette = GTK_WIDGET(gtk_builder_get_object(getBuilder(), "floatingPalette"))) {
            g_signal_handlers_disconnect_by_data(palette, this);
        }
    }
    if (this->revealCanvasTimeoutId != 0) {
        g_source_remove(this->revealCanvasTimeoutId);
    }
    if (this->anchoredMainMenu) {
        gtk_widget_unparent(this->anchoredMainMenu);
        this->anchoredMainMenu = nullptr;
    }
    control->detachWindow();
    disconnectSurfaceMonitor();
    // AdwStyleManager outlives a window; its callbacks must not retain a dead window.
    g_signal_handlers_disconnect_by_data(adw_style_manager_get_default(), this);
}

void MainWindow::disconnectSurfaceMonitor() {
    if (this->monitoredSurface && this->enterMonitorHandlerId != 0) {
        g_signal_handler_disconnect(this->monitoredSurface, this->enterMonitorHandlerId);
    }
    this->monitoredSurface = nullptr;
    this->enterMonitorHandlerId = 0;
}

void MainWindow::onMonitorChanged(GdkMonitor* monitor) {
    if (monitor && monitor != this->lastMonitor) {
        this->lastMonitor = monitor;
        const char* monitorName = gdk_monitor_get_model(monitor);
        g_debug("Window moved to monitor \"%s\"", monitorName ? monitorName : "unknown");
        this->setDPI();
    }
    if (monitor) {
        revealCanvas();
    }
}

void MainWindow::hideCanvasUntilDpiKnown() {
    if (this->revealCanvasTimeoutId != 0 || !this->winXournal) {
        return;
    }
    gtk_widget_set_opacity(this->winXournal, 0.0);
    // Fallback for platforms that never report the monitor: show the canvas with the default DPI
    this->revealCanvasTimeoutId = g_timeout_add(
            400,
            +[](gpointer data) -> gboolean {
                auto* self = static_cast<MainWindow*>(data);
                self->revealCanvasTimeoutId = 0;
                self->revealCanvas();
                return G_SOURCE_REMOVE;
            },
            this);
}

void MainWindow::revealCanvas() {
    if (this->revealCanvasTimeoutId != 0) {
        g_source_remove(this->revealCanvasTimeoutId);
        this->revealCanvasTimeoutId = 0;
    }
    if (this->winXournal) {
        gtk_widget_set_opacity(this->winXournal, 1.0);
    }
}

void MainWindow::updateColorscheme() {
    AdwStyleManager* styleManager = adw_style_manager_get_default();
    g_signal_handlers_block_by_func(styleManager, reinterpret_cast<gpointer>(G_CALLBACK(themeCallback)), this);

    auto variant = control->getSettings()->getThemeVariant();
    switch (variant) {
        case THEME_VARIANT_FORCE_LIGHT:
            adw_style_manager_set_color_scheme(styleManager, ADW_COLOR_SCHEME_FORCE_LIGHT);
            break;
        case THEME_VARIANT_FORCE_DARK:
            adw_style_manager_set_color_scheme(styleManager, ADW_COLOR_SCHEME_FORCE_DARK);
            break;
        case THEME_VARIANT_USE_SYSTEM:
        default:
            adw_style_manager_set_color_scheme(styleManager, ADW_COLOR_SCHEME_DEFAULT);
            break;
    }

    this->darkMode = adw_style_manager_get_dark(styleManager);

    // Set up icon theme search paths (highest priority first)
    {
        const auto uiPath = this->getGladeSearchPath()->getFirstSearchPath();
        const auto lightColorIcons = (uiPath / "iconsColor-light");
        const auto darkColorIcons = (uiPath / "iconsColor-dark");
        const auto lightLucideIcons = (uiPath / "iconsLucide-light");
        const auto darkLucideIcons = (uiPath / "iconsLucide-dark");

        // icon load order from lowest priority to highest priority
        std::vector<fs::path> iconLoadOrder = {};
        const auto chosenTheme = control->getSettings()->getIconTheme();
        switch (chosenTheme) {
            case ICON_THEME_COLOR:
                iconLoadOrder = {darkLucideIcons, lightLucideIcons, darkColorIcons, lightColorIcons};
                break;
            case ICON_THEME_LUCIDE:
                iconLoadOrder = {darkColorIcons, lightColorIcons, darkLucideIcons, lightLucideIcons};
                break;
            default:
                g_message("Unknown icon theme!");
        }

        if (this->darkMode) {
            for (size_t i = 0; 2 * i + 1 < iconLoadOrder.size(); ++i) {
                std::swap(iconLoadOrder[2 * i], iconLoadOrder[2 * i + 1]);
            }
        }

        GtkIconTheme* iconTheme = gtk_icon_theme_get_for_display(gdk_display_get_default());
        std::vector<std::string> ownedPaths;
        ownedPaths.reserve(iconLoadOrder.size() + 8);

        // Highest priority paths go first in GTK4's search path array
        for (auto it = iconLoadOrder.rbegin(); it != iconLoadOrder.rend(); ++it) {
            ownedPaths.emplace_back(char_cast(it->u8string()));
        }

        char** existingPaths = gtk_icon_theme_get_search_path(iconTheme);
        if (existingPaths) {
            for (char** p = existingPaths; *p != nullptr; ++p) {
                std::string candidate(*p);
                if (std::find(ownedPaths.begin(), ownedPaths.end(), candidate) == ownedPaths.end()) {
                    ownedPaths.emplace_back(std::move(candidate));
                }
            }
            g_strfreev(existingPaths);
        }

        std::vector<const char*> cPaths;
        cPaths.reserve(ownedPaths.size() + 1);
        for (const auto& s: ownedPaths) {
            cPaths.push_back(s.c_str());
        }
        cPaths.push_back(nullptr);
        gtk_icon_theme_set_search_path(iconTheme, cPaths.data());
    }

    g_debug("Theme variant: %s", this->darkMode ? "dark" : "light");
    g_debug("Icon theme: %s", iconThemeToString(control->getSettings()->getIconTheme()));

    g_signal_handlers_unblock_by_func(styleManager, reinterpret_cast<gpointer>(G_CALLBACK(themeCallback)), this);
}

void MainWindow::initXournalWidget() {
    winXournal = gtk_scrolled_window_new();
    gtk_widget_set_hexpand(winXournal, true);
    gtk_widget_set_vexpand(winXournal, true);

    setGtkTouchscreenScrollingForDeviceMapping();

    gtk_box_append(GTK_BOX(get("boxContents")), winXournal);

    scrollHandling = std::make_unique<ScrollHandling>(GTK_SCROLLED_WINDOW(winXournal));

    this->xournal = std::make_unique<XournalView>(GTK_SCROLLED_WINDOW(winXournal), control, scrollHandling.get());

    control->getZoomControl()->initZoomHandler(this->window, winXournal, xournal.get(), control);
}

void MainWindow::setGtkTouchscreenScrollingForDeviceMapping() {
    InputDeviceClass touchscreenClass =
            DeviceListHelper::getSourceMapping(GDK_SOURCE_TOUCHSCREEN, this->getControl()->getSettings());

    setGtkTouchscreenScrollingEnabled(touchscreenClass == INPUT_DEVICE_TOUCHSCREEN &&
                                      !control->getSettings()->getTouchDrawingEnabled());
}

void MainWindow::setGtkTouchscreenScrollingEnabled(bool enabled) {
    if (!control->getSettings()->getGtkTouchInertialScrollingEnabled()) {
        enabled = false;
    }
    gtk_scrolled_window_set_kinetic_scrolling(GTK_SCROLLED_WINDOW(winXournal), enabled);
}

auto MainWindow::getLayout() const -> Layout* { return this->xournal->getLayout(); }

auto MainWindow::dropAcceptCallback(GtkDropTarget* /*target*/, GdkDrop* drop, MainWindow* /*win*/) -> gboolean {
    return gdk_drop_get_drag(drop) == nullptr;
}

auto MainWindow::dropReceivedCallback(GtkDropTarget* /*target*/, const GValue* value, double /*x*/, double /*y*/,
                                      MainWindow* win) -> gboolean {
    if (G_VALUE_HOLDS(value, GDK_TYPE_FILE_LIST)) {
        // Prune already-completed/cancelled drop cancellables to avoid unbounded growth
        std::erase_if(win->activeDropCancellables,
                      [](const auto& c) { return !c || g_cancellable_is_cancelled(c.get()); });

        auto* fileList = static_cast<GdkFileList*>(g_value_get_boxed(value));
        GSList* files = fileList ? gdk_file_list_get_files(fileList) : nullptr;
        bool dispatched = false;
        int i = 0;
        for (GSList* l = files; l != nullptr && i < MAX_DROPPED_FILES; l = l->next, ++i) {
            GFile* file = G_FILE(l->data);
            if (!file) {
                continue;
            }

            xoj::util::GObjectSPtr<GCancellable> cancel(g_cancellable_new(), xoj::util::adopt);
            win->activeDropCancellables.push_back(cancel);

            auto* state = new DropFileAsyncState(win, win->aliveFlag.token(), cancel);
            state->timeoutId = g_timeout_add_full(
                    G_PRIORITY_DEFAULT, 3000,
                    +[](gpointer data) -> gboolean {
                        auto* c = static_cast<GCancellable*>(data);
                        g_cancellable_cancel(c);
                        g_warning("Timeout... Cancel loading URL");
                        return G_SOURCE_REMOVE;
                    },
                    g_object_ref(cancel.get()), g_object_unref);

            g_file_read_async(file, G_PRIORITY_DEFAULT, cancel.get(), onDropFileReadReady, state);
            dispatched = true;
        }
        g_slist_free(files);
        return dispatched ? TRUE : FALSE;
    }

    if (G_VALUE_HOLDS(value, GDK_TYPE_TEXTURE)) {
        auto* texture = GDK_TEXTURE(g_value_get_object(value));
        auto pixbuf = textureToPixbuf(texture);
        if (pixbuf) {
            win->control->clipboardPasteImage(pixbuf.get());
            return TRUE;
        }
        return FALSE;
    }

    if (G_VALUE_HOLDS(value, G_TYPE_STRING)) {
        const char* text = g_value_get_string(value);
        if (text) {
            win->control->clipboardPasteText(text);
            return TRUE;
        }
        return FALSE;
    }

    return FALSE;
}

auto MainWindow::getControl() const -> Control* { return control; }

void MainWindow::updateScrollbarSidebarPosition() {
    // Part 1: update scrollbar position
    if (winXournal != nullptr) {
        GtkScrolledWindow* scrolledWindow = GTK_SCROLLED_WINDOW(winXournal);

        ScrollbarHideType type = this->getControl()->getSettings()->getScrollbarHideType();

        bool scrollbarOnLeft = control->getSettings()->isScrollbarOnLeft();
        if (scrollbarOnLeft) {
            gtk_scrolled_window_set_placement(scrolledWindow, GTK_CORNER_TOP_RIGHT);
        } else {
            gtk_scrolled_window_set_placement(scrolledWindow, GTK_CORNER_TOP_LEFT);
        }

        gtk_widget_set_visible(gtk_scrolled_window_get_hscrollbar(scrolledWindow), !(type & SCROLLBAR_HIDE_HORIZONTAL));
        gtk_widget_set_visible(gtk_scrolled_window_get_vscrollbar(scrolledWindow), !(type & SCROLLBAR_HIDE_VERTICAL));

        gtk_scrolled_window_set_overlay_scrolling(scrolledWindow,
                                                  !control->getSettings()->isScrollbarFadeoutDisabled());
    }

    // Part 2: update sidebar position & width in AdwOverlaySplitView
    if (this->splitView != nullptr) {
        const bool sidebarRight = control->getSettings()->isSidebarOnRight();
        adw_overlay_split_view_set_sidebar_position(this->splitView, sidebarRight ? GTK_PACK_END : GTK_PACK_START);

        const int savedWidth = control->getSettings()->getSidebarWidth();
        if (savedWidth > 0) {
            adw_overlay_split_view_set_max_sidebar_width(this->splitView, std::max(savedWidth, 180));
            adw_overlay_split_view_set_min_sidebar_width(this->splitView, std::min(savedWidth, 180));
        }
    }
}

auto MainWindow::closeRequestCallback(GtkWindow* /*window*/, Control* control) -> gboolean {
    control->quit();
    return TRUE;
}

void MainWindow::setSidebarVisible(bool visible) {
    if (!visible && (this->control->getSidebar() != nullptr)) {
        this->control->getSidebar()->saveSize();
    }

    this->sidebarVisible = visible;
    if (this->splitView != nullptr) {
        adw_overlay_split_view_set_show_sidebar(this->splitView, visible);
    }
}

void MainWindow::setToolbarVisible(bool visible) {
    Settings* settings = control->getSettings();

    settings->setToolbarVisible(visible);
    if (headerBar) {
        gtk_widget_set_visible(GTK_WIDGET(headerBar), visible);
    }
    for (auto& w: this->toolbarWidgets) {
        if (!visible || (gtk_widget_get_first_child(w.get()) != nullptr)) {
            gtk_widget_set_visible(w.get(), visible);
        }
    }
}

void MainWindow::initHeaderBar() {
    headerBar = ADW_HEADER_BAR(get("headerBar"));
    statusFile = GTK_LABEL(get("statusFile"));

    // Respect the compositor's decoration preference. GTK decides at realize time: with server-side
    // decorations (niri/sway with "prefer no CSD", most X11 WMs) the header bar stays a plain in-window bar
    // without window buttons. When GTK chose client-side decorations it marks the window ".csd"; then the
    // header bar becomes the only title bar, the way AdwApplicationWindow does it.
    adw_header_bar_set_show_start_title_buttons(headerBar, false);
    adw_header_bar_set_show_end_title_buttons(headerBar, false);
    g_signal_connect(this->window, "realize", G_CALLBACK(+[](GtkWidget* w, gpointer self) {
                         if (!gtk_widget_has_css_class(w, "csd") || gtk_window_get_titlebar(GTK_WINDOW(w))) {
                             return;
                         }
                         auto* win = static_cast<MainWindow*>(self);
                         win->execInUiThreadSafe([w, win]() {
                             GtkWidget* placeholder = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
                             gtk_widget_set_visible(placeholder, false);
                             gtk_window_set_titlebar(GTK_WINDOW(w), placeholder);
                             adw_header_bar_set_show_start_title_buttons(win->headerBar, true);
                             adw_header_bar_set_show_end_title_buttons(win->headerBar, true);
                         });
                     }),
                     this);

    auto model = [this]() { return this->menubar->getModel(); };
    auto refocus = [this]() { this->focusCanvas(); };
    commandPalette = std::make_unique<CommandPalette>(GTK_WINDOW(this->window), popoverAnchor, model, refocus);
    shortcutSheet = std::make_unique<ShortcutSheet>(GTK_WINDOW(this->window), popoverAnchor, model, refocus);
}

void MainWindow::focusCanvasAfterLoad() {
    execInUiThreadSafe([this]() {
        if (!this->xournal || control->getTextEditor() || (commandPalette && commandPalette->isOpen())) {
            return;
        }
        GtkWidget* focus = gtk_window_get_focus(GTK_WINDOW(this->window));
        if (focus && (GTK_IS_EDITABLE(focus) || GTK_IS_TEXT_VIEW(focus))) {
            return;
        }
        focusCanvas();
    });
}

bool MainWindow::focusIsOnToolChrome() {
    GtkWidget* focus = gtk_window_get_focus(GTK_WINDOW(this->window));
    if (!focus || (this->xournal && focus == this->xournal->getWidget()) || GTK_IS_EDITABLE(focus) ||
        GTK_IS_TEXT_VIEW(focus)) {
        return false;
    }
    auto inside = [focus](GtkWidget* area) { return area && (focus == area || gtk_widget_is_ancestor(focus, area)); };
    return inside(GTK_WIDGET(headerBar)) || inside(get("floatingPalette"));
}

void MainWindow::focusCanvas() {
    if (this->xournal) {
        gtk_widget_grab_focus(this->xournal->getWidget());
    }
}

void MainWindow::openCommandPalette() { commandPalette->open(); }

void MainWindow::openShortcutSheet() { shortcutSheet->open(); }

void MainWindow::openMainMenu() {
    GtkWidget* button = get("primaryMenuButton");
    if (gtk_widget_get_mapped(button)) {
        gtk_menu_button_popup(GTK_MENU_BUTTON(button));
        return;
    }
    // Header bar hidden (fullscreen/presentation): show the same menu anchored to the top of the content instead.
    GMenuModel* model = menubar->getModel();
    if (!model) {
        return;
    }
    if (!anchoredMainMenu) {
        anchoredMainMenu = gtk_popover_menu_new_from_model_full(model, GTK_POPOVER_MENU_NESTED);
        gtk_popover_set_has_arrow(GTK_POPOVER(anchoredMainMenu), false);
        gtk_popover_set_position(GTK_POPOVER(anchoredMainMenu), GTK_POS_BOTTOM);
        gtk_widget_set_parent(anchoredMainMenu, popoverAnchor);
        g_signal_connect(anchoredMainMenu, "closed",
                         G_CALLBACK(+[](GtkPopover*, gpointer self) { static_cast<MainWindow*>(self)->focusCanvas(); }),
                         this);
    }
    gtk_popover_popup(GTK_POPOVER(anchoredMainMenu));
}

void MainWindow::setDocumentTitle(const std::string& title, const std::string& subtitle) {
    if (statusFile) {
        gtk_label_set_text(statusFile, title.c_str());
        gtk_widget_set_tooltip_text(GTK_WIDGET(statusFile), subtitle.empty() ? nullptr : subtitle.c_str());
    }
}

void MainWindow::updateCanvasInset() {
    GtkWidget* card = get("floatingPalette");
    if (!card || !this->xournal) {
        return;
    }
    int inset = 0;
    if (gtk_widget_get_visible(card)) {
        int natural = 0;
        gtk_widget_measure(card, GTK_ORIENTATION_HORIZONTAL, -1, nullptr, &natural, nullptr, nullptr);
        inset = natural + gtk_widget_get_margin_start(card) + 6;
    }
    if (inset != this->xournal->getLayout()->getLeftInset()) {
        this->xournal->getLayout()->setLeftInset(inset);
        control->getZoomControl()->updateZoomFitValue();
    }
}

void MainWindow::setMaximized(bool maximized) { this->maximized = maximized; }

auto MainWindow::isMaximized() const -> bool { return this->maximized; }

auto MainWindow::setFullscreen(bool enabled) const -> void {
    if (enabled) {
        gtk_window_fullscreen(GTK_WINDOW(this->getWindow()));
    } else {
        gtk_window_unfullscreen(GTK_WINDOW(this->getWindow()));
    }
}

auto MainWindow::isDarkTheme() const -> bool { return this->darkMode; }

auto MainWindow::getXournal() const -> XournalView* { return xournal.get(); }

auto MainWindow::windowMaximizedCallback(GObject* window, GParamSpec*, MainWindow* win) -> void {
    win->setMaximized(gtk_window_is_maximized(GTK_WINDOW(window)));
}

void MainWindow::toolbarSelected(const std::string& id) {
    // A selected layout that no longer exists (e.g. a removed classic one) falls back to the default layout.
    toolbarSelected(toolbar->getModel()->findOrDefault(id));
}

void MainWindow::toolbarSelected(ToolbarData* d) {
    if (!d || this->selectedToolbar == d) {
        return;
    }

    Settings* settings = control->getSettings();
    settings->setSelectedToolbar(d->getId());

    this->clearToolbar();
    this->loadToolbar(d);
}

auto MainWindow::clearToolbar() -> const ToolbarData* {
    if (this->selectedToolbar != nullptr) {
        for (size_t i = 0; i < TOOLBAR_DEFINITIONS_LEN; i++) {
            ToolMenuHandler::unloadToolbar(this->toolbarWidgets[i].get());
        }

        this->toolbar->freeDynamicToolbarItems();
    }
    return std::exchange(this->selectedToolbar, nullptr);
}

void MainWindow::loadToolbar(ToolbarData* d) {
    this->selectedToolbar = d;

    for (size_t i = 0; i < TOOLBAR_DEFINITIONS_LEN; i++) {
        this->toolbar->load(d, this->toolbarWidgets[i].get(), TOOLBAR_DEFINITIONS[i].propName,
                            TOOLBAR_DEFINITIONS[i].horizontal);
    }
    // The layout may differ from the saved one (fallback to the default): keep the menu's radio state in sync
    if (this->menubar->getModel()) {
        updateToolbarMenu();
    }
    execInUiThreadSafe([this]() { updateCanvasInset(); });
}

void MainWindow::reloadToolbars() {
    ToolbarData* d = getSelectedToolbar();
    this->clearToolbar();
    this->toolbarSelected(d);
}

auto MainWindow::getSelectedToolbar() const -> ToolbarData* { return this->selectedToolbar; }

void MainWindow::setDynamicallyGeneratedSubmenuDisabled(bool disabled) { menubar->setDisabled(disabled); }

void MainWindow::updateToolbarMenu() {
    menubar->getToolbarSelectionSubmenu().update(toolbar.get(), this->selectedToolbar);
}

void MainWindow::createToolbar() {
    toolbarSelected(control->getSettings()->getSelectedToolbar());

    this->control->getScheduler()->unblockRerenderZoom();
}

void MainWindow::updatePageNumbers(size_t page, size_t pagecount, size_t pdfpage) {
    toolbar->setPageInfo(page, pagecount, pdfpage);
}

auto MainWindow::getMenubar() const -> Menubar* { return menubar.get(); }

auto MainWindow::getToastOverlay() const -> AdwToastOverlay* { return toastOverlay; }

void MainWindow::show(GtkWindow* /*parent*/) { gtk_window_present(GTK_WINDOW(this->window)); }

void MainWindow::setUndoDescription(const string& description) { menubar->setUndoDescription(description); }

void MainWindow::setRedoDescription(const string& description) { menubar->setRedoDescription(description); }

auto MainWindow::getToolbarModel() const -> ToolbarModel* { return this->toolbar->getModel(); }

auto MainWindow::getToolMenuHandler() const -> ToolMenuHandler* { return this->toolbar.get(); }

void MainWindow::loadMainCSS(GladeSearchpath* gladeSearchPath, const gchar* cssFilename) {
    auto filepath = gladeSearchPath->findFile("", cssFilename);
    cssProvider.reset(gtk_css_provider_new(), xoj::util::adopt);
    gtk_css_provider_load_from_path(cssProvider.get(), char_cast(filepath.u8string().c_str()));
    if (GdkDisplay* display = gdk_display_get_default()) {
        gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(cssProvider.get()),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }
}

PdfFloatingToolbox* MainWindow::getPdfToolbox() const { return this->pdfFloatingToolBox.get(); }

void MainWindow::setDPI() const {
    if (auto dpi = this->getControl()->getSettings()->getDisplayDpi(); dpi == -1) {
        auto res = xoj::util::gtk::getWidgetDPI(this->window);
        this->getControl()->getZoomControl()->setZoom100Value(res.value_or(Util::DPI_NORMALIZATION_FACTOR) /
                                                              Util::DPI_NORMALIZATION_FACTOR);
    } else {
        this->getControl()->getZoomControl()->setZoom100Value(dpi / Util::DPI_NORMALIZATION_FACTOR);
    }
}
