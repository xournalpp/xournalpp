#include "MediaAnimationController.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <shared_mutex>
#include <utility>

#include "control/Control.h"
#include "control/settings/Settings.h"
#include "control/tools/EditSelection.h"
#include "gui/Layout.h"
#include "gui/PageView.h"
#include "gui/XournalView.h"
#include "gui/widgets/XournalWidget.h"
#include "model/Document.h"
#include "model/Element.h"
#include "model/Image.h"
#include "model/Layer.h"
#include "model/PageRef.h"
#include "model/XojPage.h"
#include "util/Util.h"

namespace xoj::gui {

namespace {

constexpr int MIN_ANIMATION_INTERVAL_MS = 33;

size_t hashCombine(size_t seed, size_t v) noexcept {
    return seed ^ (v + 0x9e3779b97f4a7c15ULL + (seed << 6U) + (seed >> 2U));
}

bool isStatePaused(GdkToplevelState state) {
    if ((state & GDK_TOPLEVEL_STATE_MINIMIZED) != 0) {
        return true;
    }
#if GTK_CHECK_VERSION(4, 12, 0)
    if ((state & GDK_TOPLEVEL_STATE_SUSPENDED) != 0) {
        return true;
    }
#endif
    return false;
}

xoj::util::GObjectSPtr<GdkTexture> createTextureFromSurface(const xoj::util::raii::CairoSurfaceSPtr& surface) {
    if (!surface) {
        return {};
    }
    cairo_surface_t* raw = surface.get();
    if (cairo_surface_get_type(raw) != CAIRO_SURFACE_TYPE_IMAGE ||
        cairo_image_surface_get_format(raw) != CAIRO_FORMAT_ARGB32) {
        return {};
    }
    cairo_surface_flush(raw);
    const int w = cairo_image_surface_get_width(raw);
    const int h = cairo_image_surface_get_height(raw);
    const auto stride = static_cast<gsize>(cairo_image_surface_get_stride(raw));
    const unsigned char* data = cairo_image_surface_get_data(raw);
    if (w <= 0 || h <= 0 || !data) {
        return {};
    }

    cairo_surface_reference(raw);
    GBytes* bytes = g_bytes_new_with_free_func(
            data, stride * static_cast<gsize>(h),
            [](gpointer p) { cairo_surface_destroy(static_cast<cairo_surface_t*>(p)); }, raw);
    xoj::util::GObjectSPtr<GdkTexture> texture(gdk_memory_texture_new(w, h, GDK_MEMORY_DEFAULT, bytes, stride),
                                               xoj::util::adopt);
    g_bytes_unref(bytes);
    return texture;
}

}  // namespace

size_t MediaAnimationController::MediaKeyHash::operator()(const MediaKey& k) const noexcept {
    size_t h = std::hash<const void*>{}(k.element);
    h = hashCombine(h, std::hash<const void*>{}(k.payloadPtr));
    h = hashCombine(h, std::hash<const void*>{}(k.pageView));
    return h;
}

MediaAnimationController::MediaAnimationController(XournalView* xournal): xournal(xournal) {
    g_weak_ref_init(&this->widgetWeak, nullptr);
    g_weak_ref_init(&this->toplevelWeak, nullptr);
}

MediaAnimationController::~MediaAnimationController() {
    shutdown();
    g_weak_ref_clear(&this->toplevelWeak);
    g_weak_ref_clear(&this->widgetWeak);
}

void MediaAnimationController::attachWidget(GtkWidget* widget) {
    if (this->isShutDown || !widget) {
        return;
    }
    g_weak_ref_set(&this->widgetWeak, widget);
    this->mapHandlerId = g_signal_connect(widget, "map", G_CALLBACK(onWidgetMap), this);
    this->unmapHandlerId = g_signal_connect(widget, "unmap", G_CALLBACK(onWidgetUnmap), this);
    this->realizeHandlerId = g_signal_connect(widget, "realize", G_CALLBACK(onWidgetRealize), this);
    this->unrealizeHandlerId = g_signal_connect(widget, "unrealize", G_CALLBACK(onWidgetUnrealize), this);

    if (gtk_widget_get_realized(widget)) {
        attachToplevelWatcher(widget);
    }
    if (gtk_widget_get_mapped(widget)) {
        sync();
    }
}

void MediaAnimationController::shutdown() {
    if (this->isShutDown) {
        return;
    }
    this->isShutDown = true;
    this->syncIdle.cancel();
    stopTimer();
    detachToplevelWatcher();

    if (xoj::util::GObjectSPtr<GtkWidget> widget{static_cast<GtkWidget*>(g_weak_ref_get(&this->widgetWeak)),
                                                 xoj::util::adopt}) {
        auto disconnectIfSet = [&](gulong& id) {
            if (id != 0) {
                g_signal_handler_disconnect(widget.get(), id);
                id = 0;
            }
        };
        disconnectIfSet(this->mapHandlerId);
        disconnectIfSet(this->unmapHandlerId);
        disconnectIfSet(this->realizeHandlerId);
        disconnectIfSet(this->unrealizeHandlerId);
    }
    g_weak_ref_set(&this->widgetWeak, nullptr);

    this->sessions.clear();
    {
        std::lock_guard lock(this->renderSnapshotMutex);
        this->renderSnapshotByPage.clear();
        this->verifiedCleanByPage.clear();
        this->pageSnapshotEpochs.clear();
    }
    this->xournal = nullptr;
}

void MediaAnimationController::attachToplevelWatcher(GtkWidget* widget) {
    if (this->isShutDown || !widget) {
        return;
    }
    GtkNative* native = gtk_widget_get_native(widget);
    GdkSurface* surface = native ? gtk_native_get_surface(native) : nullptr;
    GdkToplevel* toplevel = (surface && GDK_IS_TOPLEVEL(surface)) ? GDK_TOPLEVEL(surface) : nullptr;

    xoj::util::GObjectSPtr<GdkToplevel> current{static_cast<GdkToplevel*>(g_weak_ref_get(&this->toplevelWeak)),
                                                xoj::util::adopt};
    if (current.get() == toplevel) {
        return;
    }

    detachToplevelWatcher();
    if (toplevel) {
        g_weak_ref_set(&this->toplevelWeak, toplevel);
        this->toplevelStateHandlerId =
                g_signal_connect(toplevel, "notify::state", G_CALLBACK(onToplevelStateChanged), this);
    }
}

void MediaAnimationController::detachToplevelWatcher() {
    if (xoj::util::GObjectSPtr<GdkToplevel> tl{static_cast<GdkToplevel*>(g_weak_ref_get(&this->toplevelWeak)),
                                               xoj::util::adopt}) {
        if (this->toplevelStateHandlerId != 0) {
            g_signal_handler_disconnect(tl.get(), this->toplevelStateHandlerId);
        }
    }
    this->toplevelStateHandlerId = 0;
    g_weak_ref_set(&this->toplevelWeak, nullptr);
}

bool MediaAnimationController::isToplevelPaused() const {
    if (this->forcedToplevelStateForTesting.has_value()) {
        return isStatePaused(*this->forcedToplevelStateForTesting);
    }
    if (xoj::util::GObjectSPtr<GdkToplevel> tl{static_cast<GdkToplevel*>(g_weak_ref_get(&this->toplevelWeak)),
                                               xoj::util::adopt}) {
        return isStatePaused(gdk_toplevel_get_state(tl.get()));
    }
    if (xoj::util::GObjectSPtr<GtkWidget> widget{static_cast<GtkWidget*>(g_weak_ref_get(&this->widgetWeak)),
                                                 xoj::util::adopt}) {
        GtkNative* native = gtk_widget_get_native(widget.get());
        GdkSurface* surface = native ? gtk_native_get_surface(native) : nullptr;
        if (surface && GDK_IS_TOPLEVEL(surface)) {
            return isStatePaused(gdk_toplevel_get_state(GDK_TOPLEVEL(surface)));
        }
    }
    return false;
}

bool MediaAnimationController::hasToplevelWatcher() const { return this->toplevelStateHandlerId != 0; }

void MediaAnimationController::setForcedToplevelStateForTesting(std::optional<GdkToplevelState> state) {
    this->forcedToplevelStateForTesting = state;
    sync();
}

void MediaAnimationController::stopTimer() {
    this->timer.cancel();
    this->timerDeadlineUs = 0;
}

void MediaAnimationController::clear() {
    this->syncIdle.cancel();
    stopTimer();
    const bool hadOverlays = std::any_of(this->sessions.begin(), this->sessions.end(),
                                         [](const ActiveSession& s) { return !s.occluded && !s.inSelection; });
    this->sessions.clear();
    {
        std::lock_guard lock(this->renderSnapshotMutex);
        this->renderSnapshotByPage.clear();
        this->pageSnapshotEpochs.clear();
    }
    if (hadOverlays) {
        if (xoj::util::GObjectSPtr<GtkWidget> widget{static_cast<GtkWidget*>(g_weak_ref_get(&this->widgetWeak)),
                                                     xoj::util::adopt}) {
            gtk_widget_queue_draw(widget.get());
        }
    }
}

void MediaAnimationController::onPageViewRemoved(const XojPageView* pageView) {
    if (!pageView) {
        return;
    }
    std::erase_if(this->sessions, [pageView](const ActiveSession& s) { return s.key.pageView == pageView; });
    {
        std::lock_guard lock(this->renderSnapshotMutex);
        this->renderSnapshotByPage.erase(pageView);
        this->verifiedCleanByPage.erase(pageView);
        this->pageSnapshotEpochs.erase(pageView);
    }
    if (this->sessions.empty()) {
        stopTimer();
    }
}

void MediaAnimationController::scheduleSync() {
    if (this->isShutDown || this->syncIdle) {
        return;
    }
    this->syncIdle = g_idle_add(onIdleSyncCallback, this);
}

void MediaAnimationController::sync() {
    if (this->isShutDown || this->reconciling) {
        return;
    }
    (void)reconcile(g_get_monotonic_time());
}

bool MediaAnimationController::reconcile(gint64 nowMonotonicUs) {
    if (this->isShutDown || !this->xournal || this->reconciling) {
        return false;
    }
    this->reconciling = true;
    struct ReconcileGuard {
        bool& flag;
        ~ReconcileGuard() { flag = false; }
    } guard{this->reconciling};

    xoj::util::GObjectSPtr<GtkWidget> widget{static_cast<GtkWidget*>(g_weak_ref_get(&this->widgetWeak)),
                                             xoj::util::adopt};
    if (!widget || !gtk_widget_get_mapped(widget.get())) {
        stopTimer();
        this->sessions.clear();
        {
            std::lock_guard lock(this->renderSnapshotMutex);
            this->renderSnapshotByPage.clear();
        }
        return true;
    }

    attachToplevelWatcher(widget.get());
    if (isToplevelPaused()) {
        stopTimer();
        this->sessions.clear();
        {
            std::lock_guard lock(this->renderSnapshotMutex);
            this->renderSnapshotByPage.clear();
        }
        return true;
    }

    // Step 1 (outside Document lock): gather visible pages, viewport rects, and selection.
    // LayoutMapper models Presentation Mode as a single-page layout, so layout->getVisiblePages() already excludes
    // non-presented pages.
    const auto& viewPages = this->xournal->getViewPages();
    Control* control = this->xournal->getControl();
    if (!control || viewPages.empty()) {
        stopTimer();
        this->sessions.clear();
        {
            std::lock_guard lock(this->renderSnapshotMutex);
            this->renderSnapshotByPage.clear();
        }
        return true;
    }

    std::vector<size_t> candidatePageIndices;
    if (Layout* layout = this->xournal->getLayout()) {
        candidatePageIndices = layout->getVisiblePages();
    }

    struct VisiblePageRect {
        XojPageView* view = nullptr;
        xoj::util::Rectangle<double> visibleRect;
    };
    std::vector<VisiblePageRect> visiblePages;
    visiblePages.reserve(candidatePageIndices.size());

    for (const size_t pageIdx: candidatePageIndices) {
        if (pageIdx >= viewPages.size()) {
            continue;
        }
        XojPageView* pv = viewPages[pageIdx].get();
        if (!pv) {
            continue;
        }
        auto visRect = this->xournal->getVisibleRect(pv);
        if (!visRect || visRect->width <= 0.0 || visRect->height <= 0.0) {
            continue;
        }
        visiblePages.push_back({pv, *visRect});
    }

    std::vector<CandidateTarget> targets;

    if (EditSelection* selection = this->xournal->getSelection()) {
        XojPageView* selView = selection->getView();
        auto visIt = std::find_if(visiblePages.begin(), visiblePages.end(),
                                  [selView](const VisiblePageRect& vp) { return vp.view == selView; });
        if (visIt != visiblePages.end()) {
            const auto boundsInView = selection->getBoundingBoxInView();
            const auto pagePos = selView->getPixelPosition();
            const double zoom = this->xournal->getZoom();
            if (zoom > 0.0) {
                const xoj::util::Rectangle<double> selPageBounds{(boundsInView.x - pagePos.x) / zoom,
                                                                 (boundsInView.y - pagePos.y) / zoom,
                                                                 boundsInView.width / zoom, boundsInView.height / zoom};
                if (selPageBounds.intersects(visIt->visibleRect)) {
                    for (const Element* elem: selection->getElementsView()) {
                        if (!elem || elem->getType() != ELEMENT_IMAGE) {
                            continue;
                        }
                        const auto* img = static_cast<const Image*>(elem);
                        if (!img->isAnimated()) {
                            continue;
                        }
                        const auto& sharedData = img->getSharedData();
                        targets.push_back({MediaKey{img, sharedData.get(), selView}, sharedData, img->getProbeInfo(),
                                           img->getTransformation(), selPageBounds, /*occluded=*/false,
                                           /*inSelection=*/true});
                    }
                }
            }
        }
    }

    // Step 2 (Document::lock_shared ONLY): scan live visible layers of visible pages and classify occlusion.
    // Use try_to_lock because some callers (e.g. EraseHandler::finalize) fire PageListener events while holding
    // an exclusive Document::lock() on the same thread; defer to idle if the lock is currently held exclusively.
    if (!visiblePages.empty()) {
        Document* doc = control->getDocument();
        std::shared_lock<Document> docLock(*doc, std::try_to_lock);
        if (!docLock.owns_lock()) {
            scheduleSync();
            return false;
        }

        std::vector<const Layer*> visibleLayers;
        for (const auto& vp: visiblePages) {
            PageRef page = vp.view->getPage();
            if (!page) {
                continue;
            }
            visibleLayers.clear();
            for (const Layer* layer: page->getLayersView()) {
                if (layer && layer->isVisible()) {
                    visibleLayers.push_back(layer);
                }
            }

            for (size_t li = 0; li < visibleLayers.size(); ++li) {
                const auto elems = visibleLayers[li]->getElementsView();
                for (size_t ei = 0; ei < elems.size(); ++ei) {
                    const Element* elem = elems[ei];
                    if (!elem || elem->getType() != ELEMENT_IMAGE) {
                        continue;
                    }
                    const auto* img = static_cast<const Image*>(elem);
                    if (!img->isAnimated()) {
                        continue;
                    }

                    const auto bounds = img->getBoundingBox();
                    if (!bounds.intersects(vp.visibleRect)) {
                        continue;
                    }

                    bool occluded = false;
                    for (size_t ej = ei + 1; ej < elems.size(); ++ej) {
                        if (elems[ej] && elems[ej]->getBoundingBox().intersects(bounds)) {
                            occluded = true;
                            break;
                        }
                    }
                    if (!occluded) {
                        for (size_t lj = li + 1; lj < visibleLayers.size(); ++lj) {
                            for (const Element* higher: visibleLayers[lj]->getElementsView()) {
                                if (higher && higher->getBoundingBox().intersects(bounds)) {
                                    occluded = true;
                                    break;
                                }
                            }
                            if (occluded) {
                                break;
                            }
                        }
                    }

                    const auto& sharedData = img->getSharedData();
                    targets.push_back({MediaKey{img, sharedData.get(), vp.view}, sharedData, img->getProbeInfo(),
                                       img->getTransformation(), bounds, occluded, /*inSelection=*/false});
                }
            }
        }
    }

    // Prune verifiedCleanByPage for destroyed pages or expired payloads.
    {
        std::lock_guard lock(this->renderSnapshotMutex);
        for (auto it = this->verifiedCleanByPage.begin(); it != this->verifiedCleanByPage.end();) {
            const bool pageAlive = std::any_of(viewPages.begin(), viewPages.end(),
                                               [pv = it->first](const auto& p) { return p.get() == pv; });
            if (!pageAlive) {
                it = this->verifiedCleanByPage.erase(it);
            } else {
                std::erase_if(it->second, [](const VerifiedCleanEntry& e) { return e.payloadWeak.expired(); });
                ++it;
            }
        }
    }

    auto isVerifiedClean = [&](const MediaKey& key, uint64_t curGen) -> bool {
        std::lock_guard lock(this->renderSnapshotMutex);
        auto it = this->verifiedCleanByPage.find(key.pageView);
        if (it == this->verifiedCleanByPage.end()) {
            return false;
        }
        return std::any_of(it->second.begin(), it->second.end(), [&](const VerifiedCleanEntry& e) {
            return e.element == key.element && e.payloadPtr == key.payloadPtr && !e.payloadWeak.expired() &&
                   e.bufferGen == curGen;
        });
    };

    auto eraseVerifiedClean = [&](const MediaKey& key) {
        std::lock_guard lock(this->renderSnapshotMutex);
        auto it = this->verifiedCleanByPage.find(key.pageView);
        if (it == this->verifiedCleanByPage.end()) {
            return;
        }
        std::erase_if(it->second, [&](const VerifiedCleanEntry& e) {
            return e.element == key.element && e.payloadPtr == key.payloadPtr;
        });
    };

    // Step 3 (outside Document lock): reconcile active sessions without ever dereferencing stale pointers.
    std::vector<std::pair<XojPageView*, xoj::util::Rectangle<double>>> rerenderRects;
    std::vector<ActiveSession> nextSessions;
    nextSessions.reserve(targets.size());
    bool overlayCompositionChanged = false;

    for (const auto& prev: this->sessions) {
        if (!prev.occluded && !prev.inSelection) {
            const bool stillUnobstructed = std::any_of(
                    targets.begin(), targets.end(),
                    [&prev](const CandidateTarget& t) { return t.key == prev.key && !t.occluded && !t.inSelection; });
            if (!stillUnobstructed) {
                overlayCompositionChanged = true;
            }
        }
    }

    for (const auto& target: targets) {
        auto existingIt = std::find_if(this->sessions.begin(), this->sessions.end(), [&target](const ActiveSession& s) {
            return s.key == target.key && s.inSelection == target.inSelection;
        });

        if (existingIt != this->sessions.end()) {
            ActiveSession moved = std::move(*existingIt);
            const bool wasUnobstructed = !moved.occluded && !moved.inSelection;
            const bool isUnobstructed = !target.occluded && !target.inSelection;

            moved.transform = target.transform;
            moved.bounds = target.bounds;
            moved.occluded = target.occluded;

            if (wasUnobstructed && !isUnobstructed) {
                // Transition unobstructed -> occluded: static tile must now composite image + occluder in z-order.
                eraseVerifiedClean(target.key);
                if (target.key.pageView->hasBuffer()) {
                    rerenderRects.emplace_back(target.key.pageView, target.bounds);
                }
                moved.cachedTexture.reset();
                overlayCompositionChanged = true;
            } else if (!wasUnobstructed && isUnobstructed) {
                // Transition occluded -> unobstructed: upload cached texture & clear static tile under image.
                if (!moved.cachedTexture && moved.session) {
                    moved.cachedTexture = createTextureFromSurface(moved.session->getCurrentFrame());
                }
                if (target.key.pageView->hasBuffer() &&
                    !isVerifiedClean(target.key, target.key.pageView->getBufferGeneration())) {
                    rerenderRects.emplace_back(target.key.pageView, target.bounds);
                }
                overlayCompositionChanged = true;
            }

            nextSessions.push_back(std::move(moved));
            continue;
        }

        // Newly visible/eligible animated media target: decode per-instance AnimatedMediaSession lazily.
        auto decoded = xoj::media::decodeEncodedImage(target.payload, target.probeInfo,
                                                      xoj::media::DEFAULT_MAX_SINGLE_FRAME_PIXELS,
                                                      xoj::media::DEFAULT_MAX_ANIMATION_BYTES, nowMonotonicUs);
        if (!decoded.animationSession) {
            // Budget degraded or non-animated container: let normal static rendering handle it.
            continue;
        }

        ActiveSession created;
        created.key = target.key;
        created.payloadKeepAlive = target.payload;
        created.session = std::move(decoded.animationSession);
        created.transform = target.transform;
        created.bounds = target.bounds;
        created.occluded = target.occluded;
        created.inSelection = target.inSelection;

        if (!created.occluded && !created.inSelection) {
            created.cachedTexture = createTextureFromSurface(created.session->getCurrentFrame());
            overlayCompositionChanged = true;

            if (target.key.pageView->hasBuffer() &&
                !isVerifiedClean(target.key, target.key.pageView->getBufferGeneration())) {
                rerenderRects.emplace_back(target.key.pageView, target.bounds);
            }
        } else if (created.occluded && !created.inSelection) {
            if (isVerifiedClean(target.key, target.key.pageView->getBufferGeneration())) {
                eraseVerifiedClean(target.key);
                if (target.key.pageView->hasBuffer()) {
                    rerenderRects.emplace_back(target.key.pageView, target.bounds);
                }
            }
        }

        nextSessions.push_back(std::move(created));
    }

    this->sessions = std::move(nextSessions);
    rebuildRenderSnapshot();

    for (const auto& [pv, rect]: rerenderRects) {
        pv->rerenderRect(rect.x, rect.y, rect.width, rect.height);
    }

    if (overlayCompositionChanged) {
        gtk_widget_queue_draw(widget.get());
    }

    rescheduleTimer(nowMonotonicUs);
    return true;
}

void MediaAnimationController::rebuildRenderSnapshot() {
    std::unordered_map<const XojPageView*, std::vector<xoj::view::MediaRenderOverride>> nextMap;
    for (const auto& s: this->sessions) {
        if (s.inSelection || !s.session) {
            continue;
        }
        auto& vec = nextMap[s.key.pageView];
        vec.push_back({s.key.element, s.key.payloadPtr, s.payloadKeepAlive, s.bounds, !s.occluded,
                       s.occluded ? s.session->getCurrentFrame() : xoj::util::raii::CairoSurfaceSPtr{}});
    }

    std::lock_guard lock(this->renderSnapshotMutex);
    const uint64_t epoch = this->nextRenderEpoch++;
    for (const auto& [pv, _]: nextMap) {
        this->pageSnapshotEpochs[pv] = epoch;
    }
    this->renderSnapshotByPage = std::move(nextMap);
}

void MediaAnimationController::rescheduleTimer(gint64 nowMonotonicUs) {
    if (this->isShutDown || this->sessions.empty()) {
        stopTimer();
        return;
    }

    int minDelayMs = std::numeric_limits<int>::max();
    for (const auto& s: this->sessions) {
        if (!s.session) {
            continue;
        }
        const int delay = s.session->getDelayMs(nowMonotonicUs);
        if (delay >= 0) {
            minDelayMs = std::min(minDelayMs, delay);
        }
    }

    if (minDelayMs == std::numeric_limits<int>::max()) {
        stopTimer();
        return;
    }

    const guint intervalMs = static_cast<guint>(std::max<int>(minDelayMs, MIN_ANIMATION_INTERVAL_MS));
    const gint64 deadlineUs = nowMonotonicUs + static_cast<gint64>(intervalMs) * 1000LL;
    if (this->timer && this->timerDeadlineUs <= deadlineUs) {
        return;
    }

    this->timerDeadlineUs = deadlineUs;
    this->timer = g_timeout_add_full(G_PRIORITY_LOW, intervalMs, onTimerCallback, this, nullptr);
}

void MediaAnimationController::onTick(gint64 nowMonotonicUs) {
    if (this->isShutDown || !this->xournal) {
        stopTimer();
        return;
    }

    // Reconcile FIRST so no stale/offscreen/unmapped/paused session is ever advanced or dereferenced.
    if (!reconcile(nowMonotonicUs) || this->sessions.empty()) {
        return;
    }

    bool anySnapshotUpdated = false;
    bool anyStaticPageGpuOverlayChanged = false;
    bool selectionChanged = false;
    std::vector<std::pair<XojPageView*, xoj::util::Rectangle<double>>> occludedRerenders;
    std::vector<std::pair<XojPageView*, xoj::util::Rectangle<double>>> activeOverlayPageRepaints;

    for (auto& s: this->sessions) {
        if (!s.session) {
            continue;
        }
        const auto [changed, nextDelayMs] = s.session->advance(nowMonotonicUs);
        (void)nextDelayMs;
        if (!changed) {
            continue;
        }
        anySnapshotUpdated = true;

        if (s.inSelection) {
            selectionChanged = true;
        } else if (s.occluded) {
            occludedRerenders.emplace_back(s.key.pageView, s.bounds);
        } else {
            s.cachedTexture = createTextureFromSurface(s.session->getCurrentFrame());
            if (s.key.pageView->hasOverlayViews()) {
                activeOverlayPageRepaints.emplace_back(s.key.pageView, s.bounds);
            } else {
                anyStaticPageGpuOverlayChanged = true;
            }
        }
    }

    if (anySnapshotUpdated) {
        rebuildRenderSnapshot();
    }

    for (const auto& [pv, rect]: occludedRerenders) {
        pv->rerenderRect(rect.x, rect.y, rect.width, rect.height);
    }

    if (selectionChanged) {
        if (EditSelection* sel = this->xournal->getSelection()) {
            sel->invalidateRenderBuffer();
            this->xournal->repaintSelection();
        }
    }

    for (const auto& [pv, rect]: activeOverlayPageRepaints) {
        pv->repaintArea(rect.x, rect.y, rect.x + rect.width, rect.y + rect.height);
    }

    if (anyStaticPageGpuOverlayChanged) {
        if (xoj::util::GObjectSPtr<GtkWidget> widget{static_cast<GtkWidget*>(g_weak_ref_get(&this->widgetWeak)),
                                                     xoj::util::adopt}) {
            gtk_widget_queue_draw(widget.get());
        }
    }

    rescheduleTimer(nowMonotonicUs);
}

bool MediaAnimationController::advanceForTesting(gint64 nowMonotonicUs) {
    if (this->isShutDown) {
        return false;
    }
    this->timer.cancel();
    this->timerDeadlineUs = 0;
    onTick(nowMonotonicUs);
    return true;
}

void MediaAnimationController::collectPageOverlays(const XojPageView* pageView,
                                                   std::vector<OverlayDrawItem>& out) const {
    out.clear();
    if (!pageView || this->isShutDown) {
        return;
    }
    for (const auto& s: this->sessions) {
        if (s.key.pageView == pageView && !s.occluded && !s.inSelection && s.cachedTexture) {
            out.push_back({s.cachedTexture, s.transform});
        }
    }
}

void MediaAnimationController::paintPageOverlays(const XojPageView* pageView, cairo_t* cr, bool fadeOutNonAudio) const {
    if (!pageView || !cr || this->isShutDown) {
        return;
    }
    for (const auto& s: this->sessions) {
        if (s.key.pageView != pageView || s.occluded || s.inSelection || !s.session) {
            continue;
        }
        auto frame = s.session->getCurrentFrame();
        if (!frame) {
            continue;
        }
        cairo_save(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
        s.transform.transformCairo(cr);
        cairo_set_source_surface(cr, frame.get(), 0, 0);
        if (fadeOutNonAudio) {
            cairo_paint_with_alpha(cr, xoj::view::OPACITY_NO_AUDIO);
        } else {
            cairo_paint(cr);
        }
        cairo_restore(cr);
    }
}

MediaAnimationController::RenderOverrideSnapshot MediaAnimationController::snapshotRenderOverridesForPage(
        const XojPageView* pageView) const {
    std::lock_guard lock(this->renderSnapshotMutex);
    RenderOverrideSnapshot snap;
    if (auto epochIt = this->pageSnapshotEpochs.find(pageView); epochIt != this->pageSnapshotEpochs.end()) {
        snap.epoch = epochIt->second;
    }
    if (auto it = this->renderSnapshotByPage.find(pageView); it != this->renderSnapshotByPage.end()) {
        snap.overrides = it->second;
    }
    return snap;
}

void MediaAnimationController::recordPageRenderCompleted(const XojPageView* pageView, uint64_t newBufferGen,
                                                         bool fullPage,
                                                         const std::vector<xoj::util::Rectangle<double>>& rects,
                                                         const RenderOverrideSnapshot& usedSnapshot) {
    xoj::util::GObjectSPtr<GtkWidget> resyncWidget;
    {
        std::lock_guard lock(this->renderSnapshotMutex);
        if (this->isShutDown || !pageView) {
            return;
        }

        auto& cleanVec = this->verifiedCleanByPage[pageView];
        if (fullPage) {
            cleanVec.clear();
            for (const auto& ov: usedSnapshot.overrides) {
                if (ov.skipInStaticTile) {
                    cleanVec.push_back({static_cast<const Image*>(ov.element),
                                        static_cast<const std::string*>(ov.payloadPtr), ov.payloadWeak, ov.bounds,
                                        newBufferGen});
                }
            }
        } else {
            auto intersectsAnyRect = [&rects](const xoj::util::Rectangle<double>& b) {
                return std::any_of(rects.begin(), rects.end(),
                                   [&b](const auto& r) { return r.intersects(b).has_value(); });
            };
            std::vector<VerifiedCleanEntry> nextClean;
            nextClean.reserve(cleanVec.size() + usedSnapshot.overrides.size());
            for (auto& entry: cleanVec) {
                if (entry.payloadWeak.expired()) {
                    continue;
                }
                if (!intersectsAnyRect(entry.bounds)) {
                    entry.bufferGen = newBufferGen;
                    nextClean.push_back(std::move(entry));
                }
            }
            for (const auto& ov: usedSnapshot.overrides) {
                if (!ov.skipInStaticTile) {
                    continue;
                }
                const bool alreadyKept = std::any_of(nextClean.begin(), nextClean.end(), [&ov](const auto& e) {
                    return e.element == ov.element && e.payloadPtr == ov.payloadPtr;
                });
                if (!alreadyKept && intersectsAnyRect(ov.bounds)) {
                    nextClean.push_back({static_cast<const Image*>(ov.element),
                                         static_cast<const std::string*>(ov.payloadPtr), ov.payloadWeak, ov.bounds,
                                         newBufferGen});
                }
            }
            cleanVec = std::move(nextClean);
        }

        const auto epochIt = this->pageSnapshotEpochs.find(pageView);
        if (epochIt != this->pageSnapshotEpochs.end() && epochIt->second > usedSnapshot.epoch) {
            resyncWidget.reset(static_cast<GtkWidget*>(g_weak_ref_get(&this->widgetWeak)), xoj::util::adopt);
        }
    }

    if (resyncWidget) {
        auto* weak = new GWeakRef;
        g_weak_ref_init(weak, resyncWidget.get());
        auto weakPtr = std::shared_ptr<GWeakRef>(weak, [](GWeakRef* r) {
            g_weak_ref_clear(r);
            delete r;
        });
        Util::execInUiThread([weakPtr]() {
            if (xoj::util::GObjectSPtr<GtkWidget> w{static_cast<GtkWidget*>(g_weak_ref_get(weakPtr.get())),
                                                    xoj::util::adopt}) {
                auto* xoj = GTK_XOURNAL(w.get());
                if (xoj && xoj->view) {
                    xoj->view->syncMediaAnimations();
                }
            }
        });
    }
}

void MediaAnimationController::recordToolDrawOnBuffer(const XojPageView* pageView, uint64_t newBufferGen) {
    std::lock_guard lock(this->renderSnapshotMutex);
    if (this->isShutDown || !pageView) {
        return;
    }
    auto it = this->verifiedCleanByPage.find(pageView);
    if (it == this->verifiedCleanByPage.end()) {
        return;
    }
    std::erase_if(it->second, [](const VerifiedCleanEntry& e) { return e.payloadWeak.expired(); });
    for (auto& entry: it->second) {
        entry.bufferGen = newBufferGen;
    }
}

void MediaAnimationController::recordViewBufferCleared(const XojPageView* pageView) {
    std::lock_guard lock(this->renderSnapshotMutex);
    if (!pageView) {
        return;
    }
    this->verifiedCleanByPage.erase(pageView);
}

std::vector<xoj::view::MediaRenderOverride> MediaAnimationController::snapshotSelectionOverrides(
        const std::vector<Element*>& elements) const {
    std::vector<xoj::view::MediaRenderOverride> out;
    if (this->isShutDown || this->sessions.empty()) {
        return out;
    }
    for (const Element* elem: elements) {
        if (!elem || elem->getType() != ELEMENT_IMAGE) {
            continue;
        }
        const auto* img = static_cast<const Image*>(elem);
        const std::string* payloadPtr = img->getSharedData().get();
        for (const auto& s: this->sessions) {
            if (s.inSelection && s.key.element == img && s.key.payloadPtr == payloadPtr && s.session) {
                out.push_back({img, payloadPtr, s.payloadKeepAlive, s.bounds, false, s.session->getCurrentFrame()});
                break;
            }
        }
    }
    return out;
}

size_t MediaAnimationController::getActiveSessionCount() const { return this->sessions.size(); }

size_t MediaAnimationController::getUnobstructedOverlayCount() const {
    return static_cast<size_t>(std::count_if(this->sessions.begin(), this->sessions.end(),
                                             [](const ActiveSession& s) { return !s.occluded && !s.inSelection; }));
}

size_t MediaAnimationController::getOccludedSessionCount() const {
    return static_cast<size_t>(std::count_if(this->sessions.begin(), this->sessions.end(),
                                             [](const ActiveSession& s) { return s.occluded && !s.inSelection; }));
}

bool MediaAnimationController::isTimerActive() const { return static_cast<bool>(this->timer); }

void MediaAnimationController::onWidgetMap(GtkWidget* widget, gpointer data) {
    auto* self = static_cast<MediaAnimationController*>(data);
    self->attachToplevelWatcher(widget);
    self->sync();
}

void MediaAnimationController::onWidgetUnmap(GtkWidget*, gpointer data) {
    auto* self = static_cast<MediaAnimationController*>(data);
    self->detachToplevelWatcher();
    self->clear();
}

void MediaAnimationController::onWidgetRealize(GtkWidget* widget, gpointer data) {
    auto* self = static_cast<MediaAnimationController*>(data);
    self->attachToplevelWatcher(widget);
}

void MediaAnimationController::onWidgetUnrealize(GtkWidget*, gpointer data) {
    auto* self = static_cast<MediaAnimationController*>(data);
    self->detachToplevelWatcher();
}

void MediaAnimationController::onToplevelStateChanged(GObject*, GParamSpec*, gpointer data) {
    static_cast<MediaAnimationController*>(data)->sync();
}

gboolean MediaAnimationController::onTimerCallback(gpointer data) {
    auto* self = static_cast<MediaAnimationController*>(data);
    self->timer.consume();
    self->timerDeadlineUs = 0;
    self->onTick(g_get_monotonic_time());
    return G_SOURCE_REMOVE;
}

gboolean MediaAnimationController::onIdleSyncCallback(gpointer data) {
    auto* self = static_cast<MediaAnimationController*>(data);
    self->syncIdle.consume();
    self->sync();
    return G_SOURCE_REMOVE;
}

}  // namespace xoj::gui
