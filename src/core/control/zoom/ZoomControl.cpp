#include "ZoomControl.h"

#include <algorithm>  // for find, max
#include <cmath>      // for isfinite
#include <cstdlib>    // for abs

#include <glib-object.h>  // for G_CALLBACK, g_signal_connect
#include <glib.h>         // for g_warning, guint
#include <graphene.h>     // for graphene_point_t, GRAPHENE_POINT_INIT

#include "control/Control.h"  // for Control
#include "control/ScrollHandler.h"
#include "control/actions/ActionDatabase.h"
#include "control/jobs/XournalScheduler.h"
#include "control/settings/Settings.h"  // for Settings
#include "control/zoom/ZoomListener.h"  // for ZoomListener
#include "gui/Layout.h"                 // for Layout
#include "gui/MainWindow.h"
#include "gui/PageView.h"                   // for XojPageView
#include "gui/XournalView.h"                // for XournalView
#include "gui/inputdevices/InputContext.h"  // for InputContext
#include "gui/scroll/ScrollHandling.h"      // for ScrollHandling
#include "gui/widgets/XournalWidget.h"      // for GTK_XOURNAL
#include "util/Assert.h"                    // for xoj_assert
#include "util/Util.h"                      // for execInUiThread
#include "util/glib_casts.h"                // for wrap_for_g_callback

using xoj::util::Rectangle;

namespace {
/// Touchpad scrolling in surface units: distance that makes one zoom step with Ctrl held
constexpr double SCROLL_PIXELS_PER_ZOOM_STEP = 40.0;
constexpr int MAX_ZOOM_STEPS_PER_SCROLL_EVENT = 4;
/// Touchpad scrolling in surface units: distance that flips one page in presentation mode
constexpr double SCROLL_PIXELS_PER_PAGE_FLIP = 60.0;
constexpr int MAX_PAGE_FLIPS_PER_SCROLL_EVENT = 2;
}  // namespace

auto ZoomControl::onScrolledWindowScroll(GtkEventControllerScroll* ctrl, double /*dx*/, double dy, ZoomControl* zoom)
        -> gboolean {
    GdkEvent* event = gtk_event_controller_get_current_event(GTK_EVENT_CONTROLLER(ctrl));
    if (zoom->touchpadZoomGuard.blocksScroll(event)) {
        zoom->zoomScrollAccumulator.reset();
        return GDK_EVENT_STOP;
    }

    auto state = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(ctrl)) &
                 gtk_accelerator_get_default_mod_mask();

    // do not handle e.g. ALT + Scroll (e.g. Compiz use this shortcut for setting transparency...)
    if (state & ~(GDK_CONTROL_MASK | GDK_SHIFT_MASK)) {
        zoom->zoomScrollAccumulator.reset();
        return GDK_EVENT_STOP;
    }

    if (state & GDK_CONTROL_MASK) {
        // One wheel notch is one zoom step. Smooth scrolling reports pixels (touchpad) or fractions of a notch
        // (high-resolution wheels): collect them until a whole step is due.
        const bool surfaceUnits = gtk_event_controller_scroll_get_unit(ctrl) == GDK_SCROLL_UNIT_SURFACE;
        const int steps = zoom->zoomScrollAccumulator.add(surfaceUnits ? dy / SCROLL_PIXELS_PER_ZOOM_STEP : dy);
        if (steps != 0) {
            const auto direction = steps < 0 ? ZOOM_IN : ZOOM_OUT;
            const auto center = GTK_XOURNAL(zoom->view->getWidget())->input->getLastPointerPosition();
            const int clampedSteps = std::min(std::abs(steps), MAX_ZOOM_STEPS_PER_SCROLL_EVENT);
            zoom->zoomScroll(direction, center, clampedSteps);
        }
        return GDK_EVENT_STOP;
    }
    zoom->zoomScrollAccumulator.reset();

    if (zoom->isZoomPresentationMode()) {
        // One page fills the window: the wheel (or two-finger swipe) flips pages instead of scrolling
        const bool surfaceUnits = gtk_event_controller_scroll_get_unit(ctrl) == GDK_SCROLL_UNIT_SURFACE;
        const int steps = zoom->presentationFlipAccumulator.add(surfaceUnits ? dy / SCROLL_PIXELS_PER_PAGE_FLIP : dy);
        auto* scrollHandler = zoom->control->getScrollHandler();
        for (int i = std::min(std::abs(steps), MAX_PAGE_FLIPS_PER_SCROLL_EVENT); i > 0; --i) {
            steps < 0 ? scrollHandler->goToPreviousPage() : scrollHandler->goToNextPage();
        }
        return GDK_EVENT_STOP;
    }
    zoom->presentationFlipAccumulator.reset();
    return GDK_EVENT_PROPAGATE;
}

void ZoomControl::cancelActiveTouchpadPinch() {
    if (this->touchpadZoomGuard.isActive()) {
        this->endZoomSequence();
        this->control->getScheduler()->endZoomGesture();
    }
    this->touchpadZoomGuard.reset();
}

auto ZoomControl::withZoomStep(ZoomDirection direction, double zoomStep, int steps) const -> double {
    if (steps <= 0) {
        return this->zoom;
    }
    const double base = 1.0 + zoomStep;
    if (steps == 1) {
        return direction == ZOOM_IN ? this->zoom * base : this->zoom / base;
    }
    return this->zoom * std::pow(base, direction == ZOOM_IN ? steps : -steps);
}

void ZoomControl::zoomOneStep(ZoomDirection direction, xoj::util::Point<double> zoomCenter) {
    if (this->zoomPresentationMode) {
        return;
    }
    this->setZoomFitMode(false);

    double newZoom = this->withZoomStep(direction, this->control->getSettings()->getZoomStep() / 100.);

    startZoomSequence(zoomCenter);
    this->zoomSequenceChange(newZoom, false);
    endZoomSequence();
}

void ZoomControl::zoomOneStep(ZoomDirection direction) {
    Rectangle rect = getVisibleRect();
    zoomOneStep(direction, {rect.width / 2.0, rect.height / 2.0});
}


void ZoomControl::zoomScroll(ZoomDirection direction, xoj::util::Point<double> zoomCenter, int steps) {
    if (this->zoomPresentationMode || steps <= 0) {
        return;
    }

    if (this->isZoomFitMode()) {
        this->setZoomFitMode(false);
    }

    double newZoom = this->withZoomStep(direction, this->control->getSettings()->getZoomStepScroll() / 100., steps);
    startZoomSequence(zoomCenter);
    this->zoomSequenceChange(newZoom, false);
    endZoomSequence();
}

void ZoomControl::startZoomSequence() {
    Rectangle rect = getVisibleRect();
    startZoomSequence({rect.width / 2.0, rect.height / 2.0});
}

void ZoomControl::startZoomSequence(xoj::util::Point<double> zoomCenter) {
    // * set zoom center and zoom startlevel
    this->zoomWidgetPos = zoomCenter;  // widget space coordinates of the zoomCenter!
    this->zoomSequenceStartWidgetPos = zoomCenter;
    this->zoomSequenceStart = this->zoom;

    auto rect = getVisibleRect();
    auto view_pos = xoj::util::Point{rect.x, rect.y};

    // Not everything changes size as we zoom in/out: the padding remains constant
    auto fixedPadding = view->getLayout()->getFixedPaddingBeforePoint(view_pos + this->zoomWidgetPos);
    this->unscaledPixels = {static_cast<double>(fixedPadding.x), static_cast<double>(fixedPadding.y)};

    // Except the padding added to center the page when zoomed out
    auto centeringPadding = view->getLayout()->getCenteringPadding();

    // Use this->zoomWidgetPos to zoom into a location other than the top-left (e.g. where the user pinched).
    this->scrollPosition = (view_pos + this->zoomWidgetPos - this->unscaledPixels -
                            xoj::util::Point<double>(centeringPadding.x, centeringPadding.y)) /
                           this->zoom;
}

void ZoomControl::zoomSequenceChange(double zoom, bool relative) {
    if (relative) {
        if (isZoomSequenceActive()) {
            zoom *= zoomSequenceStart;
        } else {
            zoom *= this->zoom;
        }
    }

    setZoom(zoom);
}

void ZoomControl::zoomSequenceChange(double zoom, bool relative, xoj::util::Point<double> scrollVector) {
    if (relative) {
        if (isZoomSequenceActive()) {
            zoom *= zoomSequenceStart;
        } else {
            zoom *= this->zoom;
        }
    }

    // Keep following the fingers even when the scale is unchanged (or clamped).
    const double previousZoom = this->zoom;
    this->zoomWidgetPos += scrollVector;
    setZoom(zoom);
    if (this->zoom == previousZoom && (scrollVector.x != 0 || scrollVector.y != 0)) {
        fireZoomChanged();
    }
}

void ZoomControl::endZoomSequence() {
    scrollPosition = {-1, -1};
    zoomSequenceStart = -1;
}

void ZoomControl::cancelZoomSequence() {
    if (isZoomSequenceActive()) {
        zoomSequenceChange(zoomSequenceStart, false, this->zoomSequenceStartWidgetPos - this->zoomWidgetPos);
        endZoomSequence();
    }
}

auto ZoomControl::isZoomSequenceActive() const -> bool { return zoomSequenceStart != -1; }

auto ZoomControl::getVisibleRect() -> Rectangle<double> { return view->getLayout()->getVisibleRect(); }

auto ZoomControl::getScrollPositionAfterZoom() const -> xoj::util::Point<double> {
    //  If we aren't in a zoomSequence, `unscaledPixels`, `scrollPosition`, and `zoomWidgetPos
    // can't be used to determine the scroll position! Return now.
    // NOTE: this case should never happen currently.
    //       getScrollPositionAfterZoom is called from XournalView after setZoom() fired the ZoomListeners
    if (!this->isZoomSequenceActive()) {
        xoj_assert_message(false, "ZoomControl::getScrollPositionAfterZoom() was called outside of a zoom sequence.");
        return {0, 0};
    }

    auto centeringPadding = view->getLayout()->getCenteringPadding();
    return this->scrollPosition * this->zoom - this->zoomWidgetPos + this->unscaledPixels +
           xoj::util::Point<double>(centeringPadding.x, centeringPadding.y);
}

void ZoomControl::addZoomListener(ZoomListener* l) { this->listener.emplace_back(l); }

void ZoomControl::removeZoomListener(ZoomListener* l) {
    if (auto it = std::find(this->listener.begin(), this->listener.end(), l); it != this->listener.end()) {
        this->listener.erase(it);
    }
}

void ZoomControl::initZoomHandler(GtkWidget* window, GtkWidget* widget, XournalView* v, Control* c) {
    this->control = c;
    this->view = v;

    // Native GTK4 scroll controller (capture phase on GtkScrolledWindow) for Ctrl+Scroll zoom & touchpad scroll guard
    GtkEventController* scrollCtrl = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);
    gtk_event_controller_set_propagation_phase(scrollCtrl, GTK_PHASE_CAPTURE);
    g_signal_connect(scrollCtrl, "scroll", G_CALLBACK(onScrolledWindowScroll), this);
    g_signal_connect_swapped(scrollCtrl, "scroll-end",
                             G_CALLBACK((+[](ZoomControl* zoom) { zoom->zoomScrollAccumulator.reset(); })), this);
    gtk_widget_add_controller(widget, scrollCtrl);

    // Native GTK4 GtkGestureZoom (capture phase on GtkScrolledWindow) for 2-finger touchpad pinch
    GtkGesture* pinchGesture = gtk_gesture_zoom_new();
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(pinchGesture), GTK_PHASE_CAPTURE);

    g_signal_connect(pinchGesture, "begin", G_CALLBACK((+[](GtkGesture* gesture, GdkEventSequence*, gpointer d) {
                         auto* zoom = static_cast<ZoomControl*>(d);
                         auto* ctrl = GTK_EVENT_CONTROLLER(gesture);
                         GdkEvent* ev = gtk_event_controller_get_current_event(ctrl);
                         GdkDevice* dev = gtk_event_controller_get_current_event_device(ctrl);
                         // Only claim genuine 2-finger touchpad pinch events. GtkGestureZoom also emits "begin" on
                         // normal GDK_BUTTON_PRESS / GDK_TOUCH_BEGIN events, so matching GDK_SOURCE_TOUCHPAD here
                         // would claim and swallow regular laptop touchpad clicks and drags in capture phase!
                         if (!ev || gdk_event_get_event_type(ev) != GDK_TOUCHPAD_PINCH ||
                             gdk_touchpad_event_get_n_fingers(ev) != 2) {
                             gtk_gesture_set_state(gesture, GTK_EVENT_SEQUENCE_DENIED);
                             return;
                         }

                         gtk_gesture_set_state(gesture, GTK_EVENT_SEQUENCE_CLAIMED);
                         zoom->control->getScheduler()->beginZoomGesture();
                         GtkWidget* scrolled = gtk_event_controller_get_widget(ctrl);
                         zoom->touchpadZoomGuard.begin(GTK_SCROLLED_WINDOW(scrolled), dev);
                         if (zoom->isZoomFitMode()) {
                             zoom->setZoomFitMode(false);
                         }
                         auto center = GTK_XOURNAL(zoom->view->getWidget())->input->getLastPointerPosition();
                         double cx = 0.0;
                         double cy = 0.0;
                         if (gtk_gesture_get_bounding_box_center(gesture, &cx, &cy)) {
                             graphene_point_t src = GRAPHENE_POINT_INIT(static_cast<float>(cx), static_cast<float>(cy));
                             graphene_point_t dst{};
                             if (gtk_widget_compute_point(scrolled, zoom->view->getWidget(), &src, &dst)) {
                                 center = {dst.x, dst.y};
                             }
                         }
                         zoom->startZoomSequence(center);
                     })),
                     this);

    g_signal_connect(pinchGesture, "scale-changed",
                     G_CALLBACK((+[](GtkGestureZoom* gesture, gdouble scale, gpointer d) {
                         auto* zoom = static_cast<ZoomControl*>(d);
                         if (!zoom->touchpadZoomGuard.isActive()) {
                             return;
                         }
                         double dx = 0.0, dy = 0.0;
                         if (GdkEvent* ev = gtk_event_controller_get_current_event(GTK_EVENT_CONTROLLER(gesture));
                             ev && gdk_event_get_event_type(ev) == GDK_TOUCHPAD_PINCH) {
                             gdk_touchpad_event_get_deltas(ev, &dx, &dy);
                         }
                         zoom->zoomSequenceChange(scale, true, {dx, dy});
                     })),
                     this);

    g_signal_connect(pinchGesture, "end", G_CALLBACK((+[](GtkGesture*, GdkEventSequence*, gpointer d) {
                         auto* zoom = static_cast<ZoomControl*>(d);
                         if (zoom->touchpadZoomGuard.isActive()) {
                             zoom->touchpadZoomGuard.end();
                             zoom->endZoomSequence();
                             zoom->control->getScheduler()->endZoomGesture();
                         }
                     })),
                     this);

    g_signal_connect(pinchGesture, "cancel", G_CALLBACK((+[](GtkGesture*, GdkEventSequence*, gpointer d) {
                         auto* zoom = static_cast<ZoomControl*>(d);
                         if (zoom->touchpadZoomGuard.isActive()) {
                             zoom->touchpadZoomGuard.end();
                             zoom->cancelZoomSequence();
                             zoom->control->getScheduler()->endZoomGesture();
                         }
                     })),
                     this);

    gtk_widget_add_controller(widget, GTK_EVENT_CONTROLLER(pinchGesture));

    g_signal_connect_swapped(widget, "unmap",
                             G_CALLBACK((+[](ZoomControl* zoom) { zoom->cancelActiveTouchpadPinch(); })), this);

    GtkEventController* focusCtrl = gtk_event_controller_focus_new();
    g_signal_connect_swapped(focusCtrl, "leave",
                             G_CALLBACK((+[](ZoomControl* zoom) { zoom->cancelActiveTouchpadPinch(); })), this);
    gtk_widget_add_controller(window, focusCtrl);
    g_signal_connect(v->getScrollHandling()->getHorizontal(), "notify::page-size",
                     G_CALLBACK((+[](GObject*, GParamSpec*, gpointer self) {
                         static_cast<ZoomControl*>(self)->updateZoomFitValue();
                         static_cast<ZoomControl*>(self)->updateZoomPresentationValue();
                     })),
                     this);
    g_signal_connect(v->getScrollHandling()->getVertical(), "notify::page-size",
                     G_CALLBACK((+[](GObject*, GParamSpec*, gpointer self) {
                         static_cast<ZoomControl*>(self)->updateZoomPresentationValue();
                     })),
                     this);

    registerListener(this->control);
}

void ZoomControl::fireZoomChanged() {
    for (ZoomListener* z: this->listener) {
        z->zoomChanged();
    }
}

void ZoomControl::fireZoomRangeValueChanged() {
    for (ZoomListener* z: this->listener) {
        z->zoomRangeValuesChanged();
    }
}

auto ZoomControl::getZoom() const -> double { return this->zoom; }

auto ZoomControl::getZoomReal() const -> double { return this->zoom / this->zoom100Value; }

void ZoomControl::setZoom(double zoomI) {
    zoomI = std::clamp(zoomI, this->zoomMin, this->zoomMax);
    if (this->zoom == zoomI) {
        return;
    }
    this->zoom = zoomI;
    this->control->getActionDatabase()->setActionState(Action::ZOOM, getZoomReal());
    fireZoomChanged();
}

void ZoomControl::setZoom100Value(double zoom100Val) {
    // Reject invalid values: they would zero out zoomMin/zoomMax and poison paste/selection math with NaNs/Infs
    // (e.g. corrupted displayDpi settings, or bogus monitor metrics on Windows)
    if (!std::isfinite(zoom100Val) || zoom100Val <= 0.0) {
        g_warning("Ignoring invalid zoom100Value: %f", zoom100Val);
        return;
    }
    // zoom100Value = DPI / Util::DPI_NORMALIZATION_FACTOR, so these bounds mirror the [36, 720] DPI range the
    // automatic detection clamps to in xoj::util::gtk::getWidgetDPI() (36 / 72 = 0.5, 720 / 72 = 10.0). They also
    // contain the manual calibration slider's range [50, 400] DPI (see the adjustmentZoom in settings.glade).
    zoom100Val = std::clamp(zoom100Val, 0.5, 10.0);
    auto setWithRelZoom = [zoomOld = this->zoom100Value, zoom100Val](double& val) { val = val / zoomOld * zoom100Val; };
    setWithRelZoom(this->zoomMax);
    setWithRelZoom(this->zoomMin);
    this->zoom100Value = zoom100Val;
    fireZoomRangeValueChanged();
}

auto ZoomControl::updateZoomFitValue(size_t pageNo) -> bool {
    if (pageNo == 0) {
        pageNo = view->getCurrentPage();
    }
    XojPageView* page = view->getViewFor(pageNo);
    if (!page) {  // no page
        return false;
    }

    Rectangle widget_rect = getVisibleRect();
    const double usableWidth = std::max(1.0, widget_rect.width - 2.0 * view->getLayout()->getLeftInset());
    double zoom_fit_width = usableWidth / (page->getWidth() + 20.0);

    this->zoomFitValue = std::clamp(zoom_fit_width, this->zoomMin, this->zoomMax);
    fireZoomRangeValueChanged();
    if (this->isZoomFitMode() && !this->zoomPresentationMode) {
        this->zoomFit();
    }
    return true;
}

auto ZoomControl::getZoomFitValue() const -> double { return this->zoomFitValue; }

auto ZoomControl::updateZoomPresentationValue(size_t pageNo) -> bool {
    XojPageView* page = view->getViewFor(view->getCurrentPage());
    if (!page) {
        if (!view->getViewPages().empty()) {
            g_warning("Cannot update zoomPresentationValue: no page view for the current page.");
        }
        return false;
    }

    Rectangle widget_rect = getVisibleRect();
    double zoom_fit_width = widget_rect.width / (page->getWidth() + 14.0);
    double zoom_fit_height = widget_rect.height / (page->getHeight() + 14.0);
    double zoom_presentation = zoom_fit_width < zoom_fit_height ? zoom_fit_width : zoom_fit_height;

    this->zoomPresentationValue = std::clamp(zoom_presentation, this->zoomMin, this->zoomMax);
    if (this->zoomPresentationMode) {
        this->zoomPresentation();
    }
    return true;
}

auto ZoomControl::getZoom100Value() const -> double { return this->zoom100Value; }

void ZoomControl::zoom100() {
    if (this->zoomPresentationMode) {
        return;
    }

    if (this->zoomFitMode) {
        this->setZoomFitMode(false);
    }

    startZoomSequence();
    this->zoomSequenceChange(this->zoom100Value, false);
    endZoomSequence();
}

void ZoomControl::zoomFit() {
    // TODO: properly fix the zoom fit infinite recursion
    if (this->isZoomFittingNow) {
        return;
    }

    this->isZoomFittingNow = true;
    if (this->isZoomFitMode() && !this->zoomPresentationMode && this->zoom != this->zoomFitValue) {
        startZoomSequence();
        this->zoomSequenceChange(this->zoomFitValue, false);
        endZoomSequence();
    }
    this->isZoomFittingNow = false;
}

void ZoomControl::zoomPresentation() {
    if (this->zoomPresentationMode && this->zoom != this->zoomPresentationValue) {
        startZoomSequence();
        this->zoomSequenceChange(this->zoomPresentationValue, false);
        endZoomSequence();
    }
}

void ZoomControl::setZoomFitMode(bool isZoomFitMode) {
    if (this->zoomFitMode != isZoomFitMode) {
        this->zoomFitMode = isZoomFitMode;
        this->control->getActionDatabase()->setActionState(Action::ZOOM_FIT, this->zoomFitMode);
    }

    if (this->isZoomFitMode()) {
        zoomFit();
    }
}

auto ZoomControl::isZoomFitMode() const -> bool {
    // Todo(fabian): Remove this fix and make both modes possible in parallel, after fixing the infinite loop.
    //  Explanation: First of all, zoomFit never worked with paired pages. Also, using both resulted in a stackoverflow
    //               when different page sizes are used. This is caused by a logical loop.
    //               We decided to deactivate it in PR#2821 & I#2770. instead of fixing it, to get release 1.1.0 ready.
    //               Zoom presentation mode is also excluded, because it was never intended to work together.
    //               It is also excluded everywhere else (duplicate code).
    auto infiniteLoopFixup = !this->zoomPresentationMode && !this->control->getSettings()->isShowPairedPages();
    return this->zoomFitMode && infiniteLoopFixup;
}

void ZoomControl::setZoomPresentationMode(bool isZoomPresentationMode) {
    this->zoomPresentationMode = isZoomPresentationMode;

    if (isZoomPresentationMode) {
        zoomPresentation();
    }
}

auto ZoomControl::isZoomPresentationMode() const -> bool { return this->zoomPresentationMode; }

void ZoomControl::pageSizeChanged(size_t page) {
    updateZoomPresentationValue(page);
    updateZoomFitValue(page);
}

void ZoomControl::pageSelected(size_t page) {
    // Todo (fabian): page selected should do nothing here, since Zoom Controls, which page is selected.
    //                This results in a logical loop. See PR#2821 & I#2770
    if (current_page != page) {
        this->last_page = this->current_page;
        this->current_page = page;
    }

    updateZoomPresentationValue(this->current_page);
    if (view->isPageVisible(this->last_page, nullptr)) {
        return;
    }
    updateZoomFitValue(this->current_page);
}
