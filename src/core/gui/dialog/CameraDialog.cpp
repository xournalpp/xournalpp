#include "config-features.h"

#ifdef ENABLE_CAMERA
#include <algorithm>
#include <cstdlib>
#include <utility>
#include <vector>

#include <gst/gst.h>

#include "util/i18n.h"
#include "util/raii/GObjectSPtr.h"

#include "CameraDialog.h"

namespace {
using xoj::util::adopt;
using xoj::util::GObjectSPtr;

#ifdef __APPLE__
// Includes the time to answer the camera permission prompt, shown on first use.
constexpr auto FRAME_TIMEOUT = 60 * G_TIME_SPAN_SECOND;
#else
constexpr auto FRAME_TIMEOUT = 10 * G_TIME_SPAN_SECOND;
#endif

// On Linux, keep one started monitor for the lifetime of the application. Without it,
// every dialog probes the devices anew, and the PipeWire plugin (seen with 1.4.2) returns
// already freed devices from the second probe on. Elsewhere, probing works and is needed
// to find new cameras: the macOS plugin does not report them to a started monitor.
// GStreamer must be initialized.
GstDeviceMonitor* cameraMonitor() {
    static GstDeviceMonitor* const monitor = [] {
        auto* m = gst_device_monitor_new();
        gst_device_monitor_add_filter(m, "Video/Source", nullptr);
#if !defined(_WIN32) && !defined(__APPLE__)
        gst_device_monitor_start(m);
#endif
        return m;
    }();
    return monitor;
}

// PipeWire reports the position of cameras handled by libcamera. Others have none.
bool isBackCamera(GstDevice* device) {
    GstStructure* properties = gst_device_get_properties(device);
    if (!properties) {
        return false;
    }
    bool back = g_strcmp0(gst_structure_get_string(properties, "api.libcamera.location"), "back") == 0;
    gst_structure_free(properties);
    return back;
}

class CameraDialog {
public:
    CameraDialog(GtkWindow* parent, std::function<void(GdkPixbuf*)> insert);
    ~CameraDialog() { stop(); }

private:
    void start(GstDevice* device);
    void stop();
    void fail(const char* message);
    void streamFailed(GstMessage* message);
    void update();
    GObjectSPtr<GdkPixbuf> crop() const;
    void draw(cairo_t* cr) const;

    std::function<void(GdkPixbuf*)> insert;
    GtkWidget* dialog;
    GtkWidget* preview = gtk_drawing_area_new();
    GtkWidget* status = gtk_label_new(nullptr);
    GtkWidget* zoom = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 1, 4, 0.1);
    std::vector<GObjectSPtr<GstDevice>> devices;
    GObjectSPtr<GstElement> pipeline;
    GObjectSPtr<GstElement> sink;
    GObjectSPtr<GstBus> bus;
    GObjectSPtr<GdkPixbuf> frame;
    guint timer = 0;
    gint64 deadline = 0;
};

CameraDialog::CameraDialog(GtkWindow* parent, std::function<void(GdkPixbuf*)> insert): insert(std::move(insert)) {
    dialog = gtk_dialog_new_with_buttons(_("Camera"), parent,
                                         GtkDialogFlags(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT), _("Cancel"),
                                         GTK_RESPONSE_CANCEL, _("Take Photo"), GTK_RESPONSE_ACCEPT, nullptr);
    gtk_dialog_set_response_sensitive(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT, false);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
    gtk_window_set_default_size(GTK_WINDOW(dialog), 640, 520);
    auto* box = GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog)));
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);
    gtk_box_set_spacing(box, 8);
    auto* cameras = gtk_combo_box_text_new();
    gtk_widget_set_tooltip_text(cameras, _("Select Camera"));
    gtk_box_pack_start(box, cameras, false, false, 0);
    gtk_box_pack_start(box, status, false, false, 0);
    gtk_label_set_line_wrap(GTK_LABEL(status), true);
    gtk_widget_set_size_request(preview, 300, 180);
    gtk_box_pack_start(box, preview, true, true, 0);
    auto* controls = GTK_BOX(gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8));
    gtk_box_pack_start(controls, gtk_label_new(_("Zoom")), false, false, 0);
    gtk_scale_set_value_pos(GTK_SCALE(zoom), GTK_POS_RIGHT);
    gtk_box_pack_start(controls, zoom, true, true, 0);
    gtk_box_pack_start(box, GTK_WIDGET(controls), false, false, 0);

    g_signal_connect(dialog, "destroy", G_CALLBACK(+[](GtkWidget*, CameraDialog* self) { delete self; }), this);
    g_signal_connect(dialog, "response", G_CALLBACK(+[](GtkDialog* dialog, int response, CameraDialog* self) {
                         if (response == GTK_RESPONSE_ACCEPT && self->frame) {
                             auto photo = self->crop();
                             auto insert = std::move(self->insert);
                             gtk_widget_destroy(GTK_WIDGET(dialog));
                             insert(photo.get());
                             return;
                         }
                         gtk_widget_destroy(GTK_WIDGET(dialog));
                     }),
                     this);
    g_signal_connect(preview, "draw", G_CALLBACK(+[](GtkWidget*, cairo_t* cr, CameraDialog* self) -> gboolean {
                         self->draw(cr);
                         return true;
                     }),
                     this);
    g_signal_connect_swapped(zoom, "value-changed", G_CALLBACK(gtk_widget_queue_draw), preview);
    g_signal_connect(cameras, "changed", G_CALLBACK(+[](GtkComboBox* combo, CameraDialog* self) {
                         int index = gtk_combo_box_get_active(combo);
                         if (index >= 0) {
                             self->start(self->devices.at(static_cast<size_t>(index)).get());
                         }
                     }),
                     this);
    gtk_widget_show_all(dialog);

#if defined(_WIN32) || defined(__APPLE__)
    // Our packages ship a few plugins only and no gst-plugin-scanner to inspect them.
    gst_registry_fork_set_enabled(false);
#endif
    if (!gst_init_check(nullptr, nullptr, nullptr)) {
        fail(_("Could not initialize GStreamer."));
        return;
    }

    GList* list = gst_device_monitor_get_devices(cameraMonitor());
    for (GList* it = list; it; it = it->next) {
        auto* device = GST_DEVICE(it->data);
        devices.emplace_back(device, adopt);
        auto* name = gst_device_get_display_name(device);
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cameras), name);
        g_free(name);
    }
    g_list_free(list);
    gtk_widget_set_sensitive(cameras, devices.size() > 1);
    if (devices.empty()) {
        fail(_("No camera found. Check the connection and camera permissions."));
    } else {
        // Tablets: start with the back camera, which is the one facing the document.
        auto back = std::find_if(devices.begin(), devices.end(),
                                 [](const auto& device) { return isBackCamera(device.get()); });
        gtk_combo_box_set_active(GTK_COMBO_BOX(cameras),
                                 back == devices.end() ? 0 : static_cast<int>(back - devices.begin()));
    }
}

void CameraDialog::stop() {
    if (timer) {
        g_source_remove(timer);
        timer = 0;
    }
    if (pipeline) {
        gst_element_set_state(pipeline.get(), GST_STATE_NULL);
        bus.reset();
        sink.reset();
        pipeline.reset();
    }
    frame.reset();
}

void CameraDialog::fail(const char* message) {
    stop();
    gtk_dialog_set_response_sensitive(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT, false);
    gtk_label_set_text(GTK_LABEL(status), message);
    gtk_widget_queue_draw(preview);
}

void CameraDialog::streamFailed(GstMessage* message) {
    if (!message || GST_MESSAGE_TYPE(message) != GST_MESSAGE_ERROR) {
        fail(_("Camera stream stopped."));
        return;
    }
    GError* error = nullptr;
    char* debug = nullptr;
    gst_message_parse_error(message, &error, &debug);
    g_warning("Camera error from %s: %s (%s)", GST_MESSAGE_SRC_NAME(message), error->message, debug ? debug : "");
    fail(error->message);
    g_error_free(error);
    g_free(debug);
}

GstCaps* cameraFormats(GstDevice* device) {
    // pipewiresrc and decodebin both advertise ANY. Give PipeWire the device's
    // video formats so the session manager can link the selected camera.
    GstCaps* caps = gst_device_get_caps(device);
    if (!caps || gst_caps_is_any(caps) || gst_caps_is_empty(caps)) {
        if (caps) {
            gst_caps_unref(caps);
        }
        return gst_caps_from_string("video/x-raw; image/jpeg");
    }
    // decodebin accepts frames in GPU memory (DMABuf on Linux, GLMemory on macOS) and
    // passes them through unchanged. The CPU converter feeding GdkPixbuf cannot read them.
    caps = gst_caps_make_writable(caps);
    for (guint i = gst_caps_get_size(caps); i > 0; --i) {
        const auto* features = gst_caps_get_features(caps, i - 1);
        if (!gst_caps_features_is_any(features) &&
            !gst_caps_features_is_equal(features, GST_CAPS_FEATURES_MEMORY_SYSTEM_MEMORY)) {
            gst_caps_remove_structure(caps, i - 1);
        }
    }
    // Some camera drivers list grayscale before color, and the first match wins.
    // Keep grayscale only for cameras that offer nothing else. Subtract one mode
    // at a time, since subtracting from the whole list merges and reorders it.
    GstCaps* gray = gst_caps_from_string("video/x-raw, format=(string){ GRAY8, GRAY16_LE, GRAY16_BE }");
    GstCaps* color = gst_caps_new_empty();
    for (guint i = 0; i < gst_caps_get_size(caps); ++i) {
        GstCaps* mode = gst_caps_copy_nth(caps, i);
        gst_caps_append(color, gst_caps_subtract(mode, gray));
        gst_caps_unref(mode);
    }
    gst_caps_unref(gray);
    if (gst_caps_is_empty(color)) {
        gst_caps_unref(color);
    } else {
        gst_caps_unref(caps);
        caps = color;
    }
    // PipeWire can otherwise choose the lower end of a range (1x1 at 0 fps).
    // Leave discrete camera modes intact, including compressed video.
    for (guint i = 0; i < gst_caps_get_size(caps); ++i) {
        auto* mode = gst_caps_get_structure(caps, i);
        if (gst_structure_has_field_typed(mode, "width", GST_TYPE_INT_RANGE)) {
            gst_structure_fixate_field_nearest_int(mode, "width", 1280);
        }
        if (gst_structure_has_field_typed(mode, "height", GST_TYPE_INT_RANGE)) {
            gst_structure_fixate_field_nearest_int(mode, "height", 720);
        }
        if (gst_structure_has_field_typed(mode, "framerate", GST_TYPE_FRACTION_RANGE)) {
            gst_structure_fixate_field_nearest_fraction(mode, "framerate", 25, 1);
        }
    }
    // PipeWire takes the first mode, which can be a small one. Put the mode closest
    // to 1280x720 in front and keep the others as fallback.
    int best = -1;
    int bestDistance = G_MAXINT;
    for (guint i = 0; i < gst_caps_get_size(caps); ++i) {
        const auto* mode = gst_caps_get_structure(caps, i);
        int width = 0;
        int height = 0;
        if (gst_structure_get_int(mode, "width", &width) && gst_structure_get_int(mode, "height", &height)) {
            int distance = std::abs(width - 1280) + std::abs(height - 720);
            if (distance < bestDistance) {
                best = static_cast<int>(i);
                bestDistance = distance;
            }
        }
    }
    if (best > 0) {
        caps = gst_caps_merge(gst_caps_copy_nth(caps, static_cast<guint>(best)), caps);
    }
    return caps;
}

void CameraDialog::start(GstDevice* device) {
    stop();
    gtk_dialog_set_response_sensitive(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT, false);
    gtk_label_set_text(GTK_LABEL(status), _("Starting camera…"));
    gtk_widget_queue_draw(preview);

    constexpr auto previewPipeline =
            "decodebin name=decoder ! videoconvert ! gdkpixbufsink name=preview sync=false post-messages=false";
    pipeline.reset(gst_parse_launch_full(previewPipeline, nullptr, GST_PARSE_FLAG_FATAL_ERRORS, nullptr), adopt);
    if (!pipeline) {
        fail(_("Camera preview requires the GStreamer Base and Good plugins."));
        return;
    }
    auto* source = gst_device_create_element(device, nullptr);
    if (!source) {
        fail(_("Could not open the selected camera."));
        return;
    }
    // The preview holds its frame between draws. Release PipeWire's limited
    // capture buffers immediately, even when videoconvert passes RGB through.
    if (g_object_class_find_property(G_OBJECT_GET_CLASS(source), "always-copy")) {
        g_object_set(source, "always-copy", true, nullptr);
    }
    gst_bin_add(GST_BIN(pipeline.get()), source);
    GObjectSPtr<GstElement> decoder(gst_bin_get_by_name(GST_BIN(pipeline.get()), "decoder"), adopt);
    sink.reset(gst_bin_get_by_name(GST_BIN(pipeline.get()), "preview"), adopt);
    bus.reset(gst_element_get_bus(pipeline.get()), adopt);
    auto* caps = cameraFormats(device);
    bool linked = decoder && !gst_caps_is_empty(caps) && gst_element_link_filtered(source, decoder.get(), caps);
    gst_caps_unref(caps);
    if (!sink || !linked) {
        fail(_("No compatible video format found for this camera."));
        return;
    }
    if (gst_element_set_state(pipeline.get(), GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        auto* message = gst_bus_pop_filtered(bus.get(), GST_MESSAGE_ERROR);
        streamFailed(message);
        if (message) {
            gst_message_unref(message);
        }
        return;
    }

    // Poll only the newest frame so a slow UI never queues up video buffers.
    deadline = g_get_monotonic_time() + FRAME_TIMEOUT;
    timer = g_timeout_add(
            50,
            +[](gpointer data) -> gboolean {
                static_cast<CameraDialog*>(data)->update();
                return G_SOURCE_CONTINUE;
            },
            this);
}

void CameraDialog::update() {
    if (auto* msg = gst_bus_pop_filtered(bus.get(), GstMessageType(GST_MESSAGE_ERROR | GST_MESSAGE_EOS))) {
        streamFailed(msg);
        gst_message_unref(msg);
        return;
    }
    GdkPixbuf* image = nullptr;
    g_object_get(sink.get(), "last-pixbuf", &image, nullptr);
    GObjectSPtr<GdkPixbuf> latest(image, adopt);
    if (!latest || latest.get() == frame.get()) {
        if (g_get_monotonic_time() >= deadline) {
            fail(_("Timed out waiting for a camera image."));
        }
        return;
    }
    if (!frame) {
        gtk_label_set_text(GTK_LABEL(status), "");
        gtk_dialog_set_response_sensitive(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT, true);
    }
    deadline = g_get_monotonic_time() + FRAME_TIMEOUT;
    frame = std::move(latest);
    gtk_widget_queue_draw(preview);
}

// Preview and insertion share the same crop, independent of the dialog size.
GObjectSPtr<GdkPixbuf> CameraDialog::crop() const {
    double scale = gtk_range_get_value(GTK_RANGE(zoom));
    int w = gdk_pixbuf_get_width(frame.get());
    int h = gdk_pixbuf_get_height(frame.get());
    int width = std::max(1, static_cast<int>(w / scale));
    int height = std::max(1, static_cast<int>(h / scale));
    return GObjectSPtr<GdkPixbuf>(
            gdk_pixbuf_new_subpixbuf(frame.get(), (w - width) / 2, (h - height) / 2, width, height), adopt);
}

void CameraDialog::draw(cairo_t* cr) const {
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_paint(cr);
    if (!frame) {
        return;
    }
    auto image = crop();
    double width = gtk_widget_get_allocated_width(preview);
    double height = gtk_widget_get_allocated_height(preview);
    int w = gdk_pixbuf_get_width(image.get());
    int h = gdk_pixbuf_get_height(image.get());
    double scale = std::min(width / w, height / h);
    cairo_translate(cr, (width - w * scale) / 2, (height - h * scale) / 2);
    cairo_scale(cr, scale, scale);
    gdk_cairo_set_source_pixbuf(cr, image.get(), 0, 0);
    cairo_paint(cr);
}
}  // namespace

void showCameraDialog(GtkWindow* parent, std::function<void(GdkPixbuf*)> insert) {
    // The dialog's destroy signal releases the camera and deletes the instance.
    new CameraDialog(parent, std::move(insert));
}
#endif
