#include "util/GtkUtil.h"

#include <algorithm>
#include <limits>
#include <string>
#include <string_view>

#include <cairo.h>
#include <gtk/gtk.h>

#include "util/raii/CairoWrappers.h"
#include "util/raii/GVariantSPtr.h"

namespace xoj::util::gtk {

static std::string actionGroupDataKey(std::string_view prefix) { return "xoj-action-group:" + std::string(prefix); }

void insertActionGroup(GtkWidget* widget, const char* prefix, GActionGroup* group) {
    gtk_widget_insert_action_group(widget, prefix, group);
    const std::string key = actionGroupDataKey(prefix);
    if (group) {
        auto* weak = new GWeakRef;
        g_weak_ref_init(weak, group);
        g_object_set_data_full(
                G_OBJECT(widget), key.c_str(), weak, +[](gpointer data) {
                    auto* w = static_cast<GWeakRef*>(data);
                    g_weak_ref_clear(w);
                    delete w;
                });
    } else {
        g_object_set_data(G_OBJECT(widget), key.c_str(), nullptr);
    }
}

static GAction* findAction(GtkActionable* w) {
    const char* name = gtk_actionable_get_action_name(w);
    if (!name) {
        g_warning("xoj::util::gtk::findAction: No action name set");
        return nullptr;
    }
    std::string_view namesv = name;
    size_t dotpos = namesv.find('.');
    if (dotpos == std::string_view::npos) {
        g_warning("xoj::util::gtk::findAction: Action name is not of the form \"namespace.name\": %s", name);
        return nullptr;
    }
    std::string_view groupname = namesv.substr(0, dotpos);
    std::string_view shortname = namesv.substr(dotpos + 1);

    GtkRoot* root = gtk_widget_get_root(GTK_WIDGET(w));
    if (!root) {
        g_debug("xoj::util::gtk::findAction: widget has no root for action \"%s\"", name);
        return nullptr;
    }

    GActionMap* actionMap = nullptr;
    if (groupname == "win" && G_IS_ACTION_MAP(root)) {
        actionMap = G_ACTION_MAP(root);
    } else if (groupname == "app" && GTK_IS_WINDOW(root)) {
        if (GtkApplication* app = gtk_window_get_application(GTK_WINDOW(root)); app && G_IS_ACTION_MAP(app)) {
            actionMap = G_ACTION_MAP(app);
        }
    } else {
        // GTK4 has no public getter for groups inserted with gtk_widget_insert_action_group(): look for the groups
        // registered through insertActionGroup() on the widget and its ascendants
        const std::string key = actionGroupDataKey(groupname);
        for (GtkWidget* it = GTK_WIDGET(w); it && !actionMap; it = gtk_widget_get_parent(it)) {
            if (auto* weak = static_cast<GWeakRef*>(g_object_get_data(G_OBJECT(it), key.c_str()))) {
                xoj::util::GObjectSPtr<GObject> group(static_cast<GObject*>(g_weak_ref_get(weak)), xoj::util::adopt);
                if (group && G_IS_ACTION_MAP(group.get())) {
                    actionMap = G_ACTION_MAP(group.get());
                }
            }
        }
    }

    if (!actionMap) {
        g_debug("xoj::util::gtk::findAction: could not find GActionMap for group \"%.*s\"",
                static_cast<int>(groupname.size()), groupname.data());
        return nullptr;
    }
    return g_action_map_lookup_action(actionMap, std::string(shortname).c_str());
}

static void onToggleButtonToggled(GtkToggleButton* btn, gpointer a) {
    xoj::util::GVariantSPtr state(g_action_get_state(G_ACTION(a)), xoj::util::adopt);
    GVariant* target = gtk_actionable_get_action_target_value(GTK_ACTIONABLE(btn));
    if (state && target && g_variant_equal(state.get(), target) && !gtk_toggle_button_get_active(btn)) {
        gtk_toggle_button_set_active(btn, true);
    }
}

static void onToggleButtonRootChanged(GtkWidget* btn, GParamSpec*, gpointer) {
    // Always disconnect any prior handler (including when removed from root or reparented to another action).
    g_signal_handlers_disconnect_matched(btn, G_SIGNAL_MATCH_FUNC, 0, 0, nullptr,
                                         reinterpret_cast<gpointer>(onToggleButtonToggled), nullptr);

    GtkRoot* root = gtk_widget_get_root(btn);
    if (!GTK_IS_WINDOW(root)) {
        return;  // The widget was removed from the hierarchy
    }
    GAction* action = findAction(GTK_ACTIONABLE(btn));
    if (!action) {
        return;
    }

    g_signal_connect_object(btn, "toggled", G_CALLBACK(onToggleButtonToggled), action, GConnectFlags(0));
}

void setToggleButtonUnreleasable(GtkToggleButton* btn) {
    // "notify::root" is emitted when the widget is added to/removed from a toplevel's descendance
    // We use this to connect to the suitable GAction signals once the widget has been added to the toolbar
    g_signal_connect(btn, "notify::root", G_CALLBACK(onToggleButtonRootChanged), nullptr);
    if (gtk_widget_get_root(GTK_WIDGET(btn)) != nullptr) {
        onToggleButtonRootChanged(GTK_WIDGET(btn), nullptr, nullptr);
    }
}

void setWidgetFollowActionEnabled(GtkWidget* w, GAction* a) {
    g_signal_connect_object(a, "notify::enabled", G_CALLBACK(+[](GObject* a, GParamSpec*, gpointer w) {
                                bool b = g_action_get_enabled(G_ACTION(a));
                                gtk_widget_set_sensitive(GTK_WIDGET(w), b);
                            }),
                            w, GConnectFlags(0));
    gtk_widget_set_sensitive(w, g_action_get_enabled(a));
}

std::optional<double> getWidgetDPI(GtkWidget* w) {
    GtkNative* native = gtk_widget_get_native(w);
    if (!native) {
        return std::nullopt;
    }
    GdkSurface* surface = gtk_native_get_surface(native);
    GdkDisplay* disp = gtk_widget_get_display(w);
    if (surface && disp) {
        GdkMonitor* mon = gdk_display_get_monitor_at_surface(disp, surface);
        if (mon) {
            int h = gdk_monitor_get_height_mm(mon);
            GdkRectangle r;
            gdk_monitor_get_geometry(mon, &r);
            // Some setups (e.g. RDP sessions or missing EDID data on Windows) report a null physical size, which
            // would produce an infinite or NaN DPI and break e.g. pasted image scaling
            if (h <= 0 || r.height <= 0) {
                g_debug("Automatic DPI conf: invalid monitor data - height %d mm - pixel height %d", h, r.height);
                return std::nullopt;
            }
            auto res = static_cast<double>(r.height) * 25.4 / static_cast<double>(h);
            g_debug("Automatic DPI conf: monitor height %d mm - DPI = %f", h, res);
            // I assume some monitors may not return the right value: clamp to avoid wild values that could cause very
            // bad performances. Not sure what good clamping values should be here.
            // DPI > 720 should use HiDPI scaling but smaller devices (tablet/phone) can have high DPI values
            res = std::clamp(res, 36., 720.);
            return res;
        }
    }
    return std::nullopt;
}

xoj::util::GObjectSPtr<GdkTexture> cairoSurfaceToGdkTexture(cairo_surface_t* surface) {
    if (!surface) {
        return {};
    }

    cairo_surface_flush(surface);

    xoj::util::CairoSurfaceSPtr converted;
    cairo_surface_t* src = surface;

    if (cairo_surface_get_type(src) != CAIRO_SURFACE_TYPE_IMAGE ||
        cairo_image_surface_get_format(src) != CAIRO_FORMAT_ARGB32) {
        if (cairo_surface_get_type(src) != CAIRO_SURFACE_TYPE_IMAGE) {
            g_warning("xoj::util::gtk::cairoSurfaceToGdkTexture: unsupported non-image Cairo surface type %d",
                      static_cast<int>(cairo_surface_get_type(src)));
            return {};
        }
        const int w = cairo_image_surface_get_width(src);
        const int h = cairo_image_surface_get_height(src);
        if (w <= 0 || h <= 0) {
            return {};
        }
        converted.reset(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h), xoj::util::adopt);
        xoj::util::CairoSPtr cr(cairo_create(converted.get()), xoj::util::adopt);
        cairo_set_operator(cr.get(), CAIRO_OPERATOR_SOURCE);
        cairo_set_source_surface(cr.get(), src, 0.0, 0.0);
        cairo_paint(cr.get());
        cairo_surface_flush(converted.get());
        src = converted.get();
    }

    const int width = cairo_image_surface_get_width(src);
    const int height = cairo_image_surface_get_height(src);
    const int stride = cairo_image_surface_get_stride(src);
    const unsigned char* data = cairo_image_surface_get_data(src);

    if (width <= 0 || height <= 0 || stride < width * 4 || !data) {
        return {};
    }
    if (static_cast<gsize>(stride) > std::numeric_limits<gsize>::max() / static_cast<gsize>(height)) {
        return {};
    }

#if G_BYTE_ORDER == G_LITTLE_ENDIAN
    constexpr GdkMemoryFormat CAIRO_ARGB32_GDK_FORMAT = GDK_MEMORY_B8G8R8A8_PREMULTIPLIED;
#elif G_BYTE_ORDER == G_BIG_ENDIAN
    constexpr GdkMemoryFormat CAIRO_ARGB32_GDK_FORMAT = GDK_MEMORY_A8R8G8B8_PREMULTIPLIED;
#else
    constexpr GdkMemoryFormat CAIRO_ARGB32_GDK_FORMAT = GDK_MEMORY_DEFAULT;
#endif

    const gsize byteCount = static_cast<gsize>(stride) * static_cast<gsize>(height);
    GBytes* bytes = nullptr;
    if (converted) {
        // `converted` was newly allocated just for this texture; hand ownership directly to GBytes without a 2nd copy.
        bytes = g_bytes_new_with_free_func(
                data, byteCount, +[](gpointer surf) { cairo_surface_destroy(static_cast<cairo_surface_t*>(surf)); },
                converted.release());
    } else {
        bytes = g_bytes_new(data, byteCount);
    }
    GdkTexture* texture =
            gdk_memory_texture_new(width, height, CAIRO_ARGB32_GDK_FORMAT, bytes, static_cast<gsize>(stride));
    g_bytes_unref(bytes);

    return xoj::util::GObjectSPtr<GdkTexture>(texture, xoj::util::adopt);
}

};  // namespace xoj::util::gtk
