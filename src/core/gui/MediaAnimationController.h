/*
 * Xournal++
 *
 * Visibility- and power-gated controller for animated media playback and GPU overlay compositing
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <cairo.h>
#include <gdk/gdk.h>
#include <glib-object.h>
#include <glib.h>
#include <gtk/gtk.h>

#include "model/ImageCodec.h"
#include "util/Matrix.h"
#include "util/Rectangle.h"
#include "util/raii/CairoWrappers.h"
#include "util/raii/GObjectSPtr.h"
#include "util/raii/GSourceURef.h"
#include "view/View.h"

class Element;
class Image;
class XojPageView;
class XournalView;

namespace xoj::gui {

class MediaAnimationController final {
public:
    explicit MediaAnimationController(XournalView* xournal);
    ~MediaAnimationController();

    MediaAnimationController(const MediaAnimationController&) = delete;
    MediaAnimationController& operator=(const MediaAnimationController&) = delete;
    MediaAnimationController(MediaAnimationController&&) = delete;
    MediaAnimationController& operator=(MediaAnimationController&&) = delete;

    /// Connect map/unmap/realize/unrealize lifecycle watchers to the canvas widget.
    void attachWidget(GtkWidget* widget);

    /// Disconnect all GTK/GDK signal watchers, cancel timers, and drop active sessions.
    /// Safe to call before viewPages teardown while in-flight RenderJobs may still report completion.
    void shutdown();

    /// Reconcile active animated sessions against live viewPages, visible layers, viewport rects,
    /// presentation mode, widget mapped state, and toplevel minimized/suspended state.
    void sync();

    /// Drop any sessions and buffer-clean records bound to `pageView` before it is erased.
    void onPageViewRemoved(const XojPageView* pageView);

    /// Drop all active sessions and stop the timer (e.g. on document clear/replace or widget unmap).
    void clear();

    struct OverlayDrawItem {
        xoj::util::GObjectSPtr<GdkTexture> texture;
        xoj::util::Matrix transform;
    };

    /// Collect unobstructed GPU texture overlays for `pageView` (UI thread).
    void collectPageOverlays(const XojPageView* pageView, std::vector<OverlayDrawItem>& out) const;

    /// Paint unobstructed animated overlays onto a Cairo context already in page coordinates (UI thread,
    /// used only when a page has active tool/text overlays).
    void paintPageOverlays(const XojPageView* pageView, cairo_t* cr, bool fadeOutNonAudio) const;

    struct RenderOverrideSnapshot {
        uint64_t epoch = 0;
        std::vector<xoj::view::MediaRenderOverride> overrides;
    };

    /// Thread-safe snapshot of per-page media overrides for `RenderJob::renderToBuffer()`.
    RenderOverrideSnapshot snapshotRenderOverridesForPage(const XojPageView* pageView) const;

    /// Thread-safe completion notification from `RenderJob::run()` after updating `pageView->buffer`.
    void recordPageRenderCompleted(const XojPageView* pageView, uint64_t newBufferGen, bool fullPage,
                                   const std::vector<xoj::util::Rectangle<double>>& rects,
                                   const RenderOverrideSnapshot& usedSnapshot);

    /// Updates verified-clean buffer generation when `drawAndDeleteToolView()` paints a finished stroke onto `buffer`.
    void recordToolDrawOnBuffer(const XojPageView* pageView, uint64_t newBufferGen);

    /// Clears verified-clean records when `pageView->buffer` is reset/freed.
    void recordViewBufferCleared(const XojPageView* pageView);

    /// Snapshot of current frames for animated images currently inside `EditSelection` (UI thread).
    std::vector<xoj::view::MediaRenderOverride> snapshotSelectionOverrides(
            const std::vector<Element*>& elements) const;

    /// Introspection / testing helpers
    size_t getActiveSessionCount() const;
    size_t getUnobstructedOverlayCount() const;
    size_t getOccludedSessionCount() const;
    bool isTimerActive() const;
    bool isToplevelPaused() const;
    bool hasToplevelWatcher() const;

    /// Deterministic testing hooks for toplevel minimized/suspended states and monotonic tick advancement.
    void setForcedToplevelStateForTesting(std::optional<GdkToplevelState> state);
    bool advanceForTesting(gint64 nowMonotonicUs);

private:
    struct MediaKey {
        const Image* element = nullptr;
        const std::string* payloadPtr = nullptr;
        XojPageView* pageView = nullptr;

        bool operator==(const MediaKey&) const = default;
    };

    struct MediaKeyHash {
        size_t operator()(const MediaKey& k) const noexcept;
    };

    struct ActiveSession {
        MediaKey key;
        std::shared_ptr<const std::string> payloadKeepAlive;
        std::unique_ptr<xoj::media::AnimatedMediaSession> session;
        xoj::util::GObjectSPtr<GdkTexture> cachedTexture;
        xoj::util::Matrix transform;
        xoj::util::Rectangle<double> bounds;
        bool occluded = false;
        bool inSelection = false;
    };

    struct VerifiedCleanEntry {
        const Image* element = nullptr;
        const std::string* payloadPtr = nullptr;
        std::weak_ptr<const std::string> payloadWeak;
        xoj::util::Rectangle<double> bounds{};
        uint64_t bufferGen = 0;
    };

    struct CandidateTarget {
        MediaKey key;
        std::shared_ptr<const std::string> payload;
        xoj::media::ImageProbeInfo probeInfo{};
        xoj::util::Matrix transform;
        xoj::util::Rectangle<double> bounds;
        bool occluded = false;
        bool inSelection = false;
    };

    void attachToplevelWatcher(GtkWidget* widget);
    void detachToplevelWatcher();

    bool reconcile(gint64 nowMonotonicUs);
    void scheduleSync();
    void rebuildRenderSnapshot();
    void rescheduleTimer(gint64 nowMonotonicUs);
    void stopTimer();
    void onTick(gint64 nowMonotonicUs);

    static void onWidgetMap(GtkWidget* widget, gpointer data);
    static void onWidgetUnmap(GtkWidget* widget, gpointer data);
    static void onWidgetRealize(GtkWidget* widget, gpointer data);
    static void onWidgetUnrealize(GtkWidget* widget, gpointer data);
    static void onToplevelStateChanged(GObject* object, GParamSpec* pspec, gpointer data);
    static gboolean onTimerCallback(gpointer data);
    static gboolean onIdleSyncCallback(gpointer data);

    XournalView* xournal = nullptr;
    bool isShutDown = false;
    bool reconciling = false;

    mutable GWeakRef widgetWeak{};
    mutable GWeakRef toplevelWeak{};
    gulong mapHandlerId = 0;
    gulong unmapHandlerId = 0;
    gulong realizeHandlerId = 0;
    gulong unrealizeHandlerId = 0;
    gulong toplevelStateHandlerId = 0;

    std::optional<GdkToplevelState> forcedToplevelStateForTesting;

    std::vector<ActiveSession> sessions;

    mutable std::mutex renderSnapshotMutex;
    uint64_t nextRenderEpoch = 1;
    std::unordered_map<const XojPageView*, uint64_t> pageSnapshotEpochs;
    std::unordered_map<const XojPageView*, std::vector<xoj::view::MediaRenderOverride>> renderSnapshotByPage;
    std::unordered_map<const XojPageView*, std::vector<VerifiedCleanEntry>> verifiedCleanByPage;

    xoj::util::GSourceURef timer;
    xoj::util::GSourceURef syncIdle;
    gint64 timerDeadlineUs = 0;
};

}  // namespace xoj::gui
