#include "CanvasProfiler.h"

#include <cstdio>       // for fprintf, stderr
#include <cstdlib>      // for getenv
#include <string_view>  // for string_view
#include <utility>      // for exchange, move

CanvasProfiler::~CanvasProfiler() { detach(); }

bool CanvasProfiler::enabled() {
    static const auto* value = std::getenv("XOJ_PERF");
    return value && std::string_view(value) == "1";
}

gint64 CanvasProfiler::eventTimeUs(bool wayland, guint32 eventTimeMs, gint64 dispatchUs) {
    const auto ageMs = static_cast<guint32>(dispatchUs / 1000) - eventTimeMs;
    return wayland && eventTimeMs && ageMs < 10000 ? (dispatchUs / 1000 - ageMs) * 1000 : 0;
}

void CanvasProfiler::recordMotion(guint32 eventTimeMs, gint64 dispatchUs, gint64 handlerUs) {
    motion.push_back({dispatchUs, eventTimeUs(wayland, eventTimeMs, dispatchUs), handlerUs});
}

void CanvasProfiler::beginSnapshot(GtkWidget* widget, int width, int height, int scale) {
    frame.snapshotStartUs = g_get_monotonic_time();
    frame.width = width;
    frame.height = height;
    frame.scale = scale;
    frame.pages = 0;
    frame.texturesUpdated = 0;
    frame.rasterPixels = 0;
    frame.motion = std::exchange(motion, {});
    if (auto* renderer = gtk_native_get_renderer(gtk_widget_get_native(widget))) {
        frame.renderer = G_OBJECT_TYPE_NAME(renderer);
    }
}

void CanvasProfiler::endSnapshot() { frame.snapshotEndUs = g_get_monotonic_time(); }

void CanvasProfiler::attach(GtkWidget* widget) {
    if (auto* frameClock = gtk_widget_get_frame_clock(widget)) {
        clock = GDK_FRAME_CLOCK(g_object_ref(frameClock));
        wayland = g_type_is_a(G_OBJECT_TYPE(gtk_widget_get_display(widget)), g_type_from_name("GdkWaylandDisplay"));
        g_signal_connect(frameClock, "before-paint", G_CALLBACK(&CanvasProfiler::onBeforePaint), this);
        g_signal_connect(frameClock, "after-paint", G_CALLBACK(&CanvasProfiler::onAfterPaint), this);
    }
}

void CanvasProfiler::detach() {
    if (clock) {
        flushCompleted(true);
        g_signal_handlers_disconnect_by_data(clock, this);
        g_clear_object(&clock);
    }
    motion.clear();
}

void CanvasProfiler::onBeforePaint(GdkFrameClock* clock, gpointer data) {
    auto& self = *static_cast<CanvasProfiler*>(data);
    self.flushCompleted();
    self.frame = {};
    self.frame.counter = gdk_frame_clock_get_frame_counter(clock);
    self.frame.startUs = g_get_monotonic_time();
}

void CanvasProfiler::onAfterPaint(GdkFrameClock*, gpointer data) {
    auto& self = *static_cast<CanvasProfiler*>(data);
    if (self.frame.snapshotEndUs) {
        self.frame.afterPaintUs = g_get_monotonic_time();
        self.pendingFrames.push_back(std::move(self.frame));
    }
    self.flushCompleted();
}

void CanvasProfiler::flushCompleted(bool force) {
    while (!pendingFrames.empty()) {
        const auto& f = pendingFrames.front();
        auto* timings = gdk_frame_clock_get_timings(clock, f.counter);
        if (!force && timings && !gdk_frame_timings_get_complete(timings) && pendingFrames.size() <= 8) {
            break;
        }

        const gint64 actualUs = timings ? gdk_frame_timings_get_presentation_time(timings) : 0;
        const gint64 predictedUs = timings ? gdk_frame_timings_get_predicted_presentation_time(timings) : 0;
        const gint64 presentUs = actualUs > 0 ? actualUs : predictedUs;
        std::fprintf(stderr,
                     "XOJ_PERF frame=%" G_GINT64_FORMAT " w=%d h=%d scale=%d renderer=%s pages=%zu "
                     "tex_up=%zu raster_px=%" G_GINT64_FORMAT " snap_us=%" G_GINT64_FORMAT
                     " post_snapshot_us=%" G_GINT64_FORMAT " paint_us=%" G_GINT64_FORMAT
                     " motion_n=%zu pres_actual=%d samples=",
                     f.counter, f.width, f.height, f.scale, f.renderer, f.pages, f.texturesUpdated, f.rasterPixels,
                     f.snapshotEndUs - f.snapshotStartUs, f.afterPaintUs - f.snapshotEndUs, f.afterPaintUs - f.startUs,
                     f.motion.size(), actualUs > 0);
        // Each sample reports event-to-present, dispatch-to-present and handler time, in microseconds.
        for (const auto& sample: f.motion) {
            std::fprintf(stderr, "%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT ",",
                         presentUs && sample.eventUs ? presentUs - sample.eventUs : -1,
                         presentUs ? presentUs - sample.dispatchUs : -1, sample.handlerUs);
        }
        std::fputc('\n', stderr);
        pendingFrames.pop_front();
    }
}
