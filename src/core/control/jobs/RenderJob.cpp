#include "RenderJob.h"

#include <memory>  // for shared_ptr
#include <mutex>    // for mutex
#include <utility>  // for move
#include <vector>   // for vector

#include <cairo.h>  // for cairo_create, cairo_destroy, cairo_...
#include <glib-object.h>  // for GWeakRef
#include <gtk/gtk.h>      // for GtkWidget

#include "control/Control.h"            // for Control
#include "control/ToolEnums.h"          // for TOOL_PLAY_OBJECT
#include "control/ToolHandler.h"        // for ToolHandler
#include "control/jobs/Job.h"           // for JOB_TYPE_RENDER, JobType
#include "gui/MediaAnimationController.h"
#include "gui/PageView.h"               // for XojPageView
#include "gui/XournalView.h"            // for XournalView
#include "gui/widgets/XournalWidget.h"  // for gtk_xournal_repaint_area
#include "model/Document.h"             // for Document
#include "model/XojPage.h"              // for Page
#include "util/Assert.h"                // for xoj_assert
#include "util/Rectangle.h"             // for Rectangle
#include "util/Util.h"                  // for execInUiThread
#include "util/raii/CairoWrappers.h"    // for CairoSurfaceSPtr, CairoSPtr
#include "util/raii/GObjectSPtr.h"      // for GObjectSPtr
#include "util/safe_casts.h"            // for strict_cast, as_signed, as_si...
#include "view/DocumentView.h"          // for DocumentView
#include "view/Mask.h"                  // for Mask

#if defined(__has_cpp_attribute) && __has_cpp_attribute(likely)
#define XOJ_CPP20_UNLIKELY [[unlikely]]
#else
#define XOJ_CPP20_UNLIKELY
#endif

using xoj::util::Rectangle;

// Redrawing the fringe prevents artefacts when a stroke is removed.
static constexpr int RENDER_PADDING = 1;

RenderJob::RenderJob(XojPageView* view): view(view) {}

RenderJob::RenderJob(XojPageView* view, std::uint64_t preloadGeneration):
        view(view), preloadGeneration(preloadGeneration) {}

auto RenderJob::getSource() -> void* { return this->view; }

bool RenderJob::isPreload() const { return this->preloadGeneration.has_value(); }

std::optional<std::uint64_t> RenderJob::getPreloadGeneration() const { return this->preloadGeneration; }

/// Thread-safe weak reference to a widget, to be resolved in the UI thread
static auto makeWidgetRef(GtkWidget* widget) -> std::shared_ptr<GWeakRef> {
    auto* ref = new GWeakRef;
    g_weak_ref_init(ref, widget);
    return {ref, [](GWeakRef* r) {
                g_weak_ref_clear(r);
                delete r;
            }};
}

static void scheduleFullRerenderOnUiThread(XojPageView* pageView, GtkWidget* rawWidget) {
    Util::execInUiThread([pageView, w = makeWidgetRef(rawWidget)]() {
        if (xoj::util::GObjectSPtr<GtkWidget> widget{static_cast<GtkWidget*>(g_weak_ref_get(w.get())),
                                                     xoj::util::adopt}) {
            auto* xoj = GTK_XOURNAL(widget.get());
            if (xoj && xoj->view) {
                for (const auto& pv: xoj->view->getViewPages()) {
                    if (pv.get() == pageView) {
                        pv->rerenderPage();
                        break;
                    }
                }
            }
        }
    });
}

bool RenderJob::rerenderRectangle(Rectangle<double> const& rect, double jobZoom, int jobDpiScale) {
    Range maskRange(rect);
    maskRange.addPadding(RENDER_PADDING);
    xoj::view::Mask newMask(jobDpiScale, maskRange, jobZoom, CAIRO_CONTENT_COLOR_ALPHA);

    xoj::gui::MediaAnimationController::RenderOverrideSnapshot usedSnapshot;
    renderToBuffer(newMask.get(), &usedSnapshot);

    bool stale = false;
    uint64_t newBufferGen = 0;
    {
        std::lock_guard lock(this->view->drawingMutex);
        if (!view->buffer.isInitialized()) {
            // Todo: the buffer must not be uninitializable here, either by moving it into the job or by locking it at
            // job creation a shared prt may also be suffice.
            XOJ_CPP20_UNLIKELY return false;
        }
        if (view->buffer.getZoom() != jobZoom || view->buffer.getDpiScale() != static_cast<double>(jobDpiScale)) {
            stale = true;
        } else {
            newMask.paintTo(view->buffer.get());
            view->markBufferRangeDirtyLocked(maskRange);
            newBufferGen = view->bufferGeneration;
        }
    }
    if (stale) {
        scheduleFullRerenderOnUiThread(this->view, view->xournal->getWidget());
        return false;
    }
    if (auto* mc = this->view->xournal->getMediaAnimationController()) {
        mc->recordPageRenderCompleted(this->view, newBufferGen, /*fullPage=*/false, {rect}, usedSnapshot);
    }
    return true;
}

void RenderJob::run() {
    if (this->preloadGeneration &&
        !this->view->getXournal()->isPreloadGenerationCurrent(*this->preloadGeneration)) {
        this->view->clearCancelledPreload(*this->preloadGeneration);
        return;
    }

    bool rerenderComplete = false;
    bool sizeChanged = false;
    std::vector<Rectangle<double>> rerenderRects;
    double jobZoom = 1.0;
    int jobDpiScale = 1;
    {
        std::lock_guard lock(this->view->repaintRectMutex);
        rerenderComplete = std::exchange(this->view->rerenderComplete, false);
        sizeChanged = std::exchange(this->view->sizeChanged, false);
        rerenderRects = std::move(this->view->rerenderRects);
        jobZoom = this->view->requestedZoom;
        jobDpiScale = this->view->requestedDpiScale;
        if (rerenderComplete) {
            this->view->pendingPreloadGeneration.reset();
        }
    }

    if (rerenderComplete) {
        xoj::view::Mask newMask(jobDpiScale, Range(0, 0, view->page->getWidth(), view->page->getHeight()), jobZoom,
                                CAIRO_CONTENT_COLOR_ALPHA);

        xoj::gui::MediaAnimationController::RenderOverrideSnapshot usedSnapshot;
        renderToBuffer(newMask.get(), &usedSnapshot);
        uint64_t newBufferGen = 0;
        {
            std::lock_guard lock(this->view->drawingMutex);
            std::swap(this->view->buffer, newMask);
            this->view->markBufferFullDirtyLocked();
            newBufferGen = this->view->bufferGeneration;
        }
        if (auto* mc = this->view->xournal->getMediaAnimationController()) {
            mc->recordPageRenderCompleted(this->view, newBufferGen, /*fullPage=*/true, {}, usedSnapshot);
        }
        {
            std::lock_guard lock(this->view->repaintRectMutex);
            if (!this->view->rerenderComplete && this->view->requestedZoom == jobZoom &&
                this->view->requestedDpiScale == jobDpiScale) {
                this->view->rerenderTargetScheduled = false;
            }
        }
        if (sizeChanged) {
            // We do not have any control on what portion of the widget needs to be redrawn. Redraw it all.
            Util::execInUiThread([w = makeWidgetRef(view->xournal->getWidget())]() {
                if (xoj::util::GObjectSPtr<GtkWidget> widget{static_cast<GtkWidget*>(g_weak_ref_get(w.get())),
                                                             xoj::util::adopt}) {
                    gtk_xournal_repaint(widget.get());
                }
            });
        } else {
            repaintPage(jobZoom);
        }
    } else {
        for (Rectangle<double> const& rect: rerenderRects) {
            if (!rerenderRectangle(rect, jobZoom, jobDpiScale)) {
                break;
            }
            repaintPageArea(rect.x - RENDER_PADDING, rect.y - RENDER_PADDING, rect.x + rect.width + RENDER_PADDING,
                            rect.y + rect.height + RENDER_PADDING, jobZoom);
        }
    }
}

static void repaintWidgetArea(GtkWidget* widget, int x1, int y1, int x2, int y2) {
    // The callback runs later, in the UI thread: the widget may have been destroyed (document/window closed) by then
    Util::execInUiThread([w = makeWidgetRef(widget), x1, y1, x2, y2]() {
        if (xoj::util::GObjectSPtr<GtkWidget> widget{static_cast<GtkWidget*>(g_weak_ref_get(w.get())),
                                                     xoj::util::adopt}) {
            gtk_xournal_repaint_area(widget.get(), x1, y1, x2, y2);
        }
    });
}

void RenderJob::repaintPage(double jobZoom) const {
    repaintPageArea(0, 0, view->getWidth(), view->getHeight(), jobZoom);
}

void RenderJob::repaintPageArea(double x1, double y1, double x2, double y2, double jobZoom) const {
    auto p = this->view->getPixelPosition();
    repaintWidgetArea(view->xournal->getWidget(), p.x + floor_cast<int>(jobZoom * x1),
                      p.y + floor_cast<int>(jobZoom * y1), p.x + ceil_cast<int>(jobZoom * x2),
                      p.y + ceil_cast<int>(jobZoom * y2));
}

void RenderJob::renderToBuffer(cairo_t* cr,
                               xoj::gui::MediaAnimationController::RenderOverrideSnapshot* outSnapshot) const {
    xoj::gui::MediaAnimationController::RenderOverrideSnapshot snap;
    if (auto* mc = this->view->xournal->getMediaAnimationController()) {
        snap = mc->snapshotRenderOverridesForPage(this->view);
    }

    DocumentView localView;
    localView.setMarkAudioStroke(this->view->getXournal()->getControl()->getToolHandler()->getToolType() ==
                                 TOOL_PLAY_OBJECT);
    localView.setPdfCache(this->view->xournal->getCache());
    localView.setMediaOverrides(snap.overrides.empty() ? nullptr : &snap.overrides);

    std::shared_lock<Document> lock(*this->view->xournal->getDocument());
    localView.drawPage(this->view->page, cr, false);
    if (outSnapshot) {
        *outSnapshot = std::move(snap);
    }
}

auto RenderJob::getType() -> JobType { return JOB_TYPE_RENDER; }
