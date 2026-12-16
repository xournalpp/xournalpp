/*
 * Xournal++
 *
 * Optional canvas performance instrumentation (XOJ_PERF=1): frame clock timings and active-stroke motion latency,
 * logged to stderr one line per presented frame.
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <cstddef>  // for size_t
#include <deque>    // for deque
#include <vector>   // for vector

#include <gdk/gdk.h>  // for GdkFrameClock
#include <glib.h>     // for gint64, guint32
#include <gtk/gtk.h>  // for GtkWidget

class CanvasProfiler final {
public:
    CanvasProfiler() = default;
    ~CanvasProfiler();
    CanvasProfiler(const CanvasProfiler&) = delete;
    CanvasProfiler& operator=(const CanvasProfiler&) = delete;

    /// Returns whether XOJ_PERF=1 is set. The environment is read once.
    static bool enabled();

    /**
     * Compositor time (in microseconds) of an input event, or 0 if unknown.
     * The Wayland compositor may use monotonic milliseconds with a 32-bit wrap. Only timestamps consistent with that
     * clock are used. The dispatch timestamp is available on every backend.
     */
    static gint64 eventTimeUs(bool wayland, guint32 eventTimeMs, gint64 dispatchUs);

    /// Start listening to the frame clock of the (mapped) widget
    void attach(GtkWidget* widget);
    /// Flush the pending frames and stop listening to the frame clock
    void detach();

    /// Records an active-stroke motion sample arrival and handler duration
    void recordMotion(guint32 eventTimeMs, gint64 dispatchUs, gint64 handlerUs);

    /// Start / end of the canvas snapshot of the current frame
    void beginSnapshot(GtkWidget* widget, int width, int height, int scale);
    void endSnapshot();

    /// Per frame counters
    void setPages(size_t pages) { frame.pages = pages; }
    void setRasterPixels(gint64 pixels) { frame.rasterPixels = pixels; }
    void addRasterPixels(gint64 pixels) { frame.rasterPixels += pixels; }
    /// One or more tile textures have been re-rasterized
    void addTile(gint64 pixels) {
        ++frame.texturesUpdated;
        frame.rasterPixels += pixels;
    }
    void addTiles(size_t count, gint64 pixels) {
        frame.texturesUpdated += count;
        frame.rasterPixels += pixels;
    }

private:
    struct MotionSample {
        gint64 dispatchUs;
        gint64 eventUs;
        gint64 handlerUs;
    };

    struct Frame {
        gint64 counter = 0;
        gint64 startUs = 0;
        gint64 snapshotStartUs = 0;
        gint64 snapshotEndUs = 0;
        gint64 afterPaintUs = 0;
        int width = 0;
        int height = 0;
        int scale = 1;
        size_t pages = 0;
        size_t texturesUpdated = 0;
        gint64 rasterPixels = 0;
        const char* renderer = "unknown";
        std::vector<MotionSample> motion;
    };

    void flushCompleted(bool force = false);
    static void onBeforePaint(GdkFrameClock* clock, gpointer data);
    static void onAfterPaint(GdkFrameClock* clock, gpointer data);

    GdkFrameClock* clock = nullptr;
    Frame frame;
    std::vector<MotionSample> motion;
    std::deque<Frame> pendingFrames;
    bool wayland = false;
};
