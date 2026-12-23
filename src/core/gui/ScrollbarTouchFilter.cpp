#include "ScrollbarTouchFilter.h"

#include <memory>   // for make_shared, shared_ptr
#include <set>      // for set
#include <utility>  // for move

#include "util/glib_casts.h"        // for closure_notify_cb
#include "util/raii/GObjectSPtr.h"  // for GObjectSPtr

#if GTK_MAJOR_VERSION == 3
namespace {
/**
 * A touch without any event for this long doesn't count: we may have missed its end, and the scrollbars must not stay
 * blocked then. Must be longer than GTK's long-press time (500 ms by default), after which the crash can't happen.
 */
constexpr guint32 TOUCH_TIMEOUT_MS = 1000;

struct Filter {
    /**
     * Tracks the touches on the content. It never recognizes or claims anything.
     *
     * The content widget can't do this: with kinetic scrolling, the scrolled window claims the touches in the capture
     * phase, so the content may not get their begin events. This gesture is attached to the scrolled window like the
     * one that crashes, so it sees the same touches.
     */
    xoj::util::GObjectSPtr<GtkGesture> touches;
    std::function<bool()> isContentInUse;
    std::set<GdkEventSequence*> ignored;

    bool isInUse(const GdkEvent* newTouch) const {
        if (isContentInUse && isContentInUse()) {
            return true;
        }
        GList* sequences = gtk_gesture_get_sequences(touches.get());
        bool res = false;
        for (const GList* l = sequences; l; l = l->next) {
            // Without overlay scrolling, the gesture also tracks the touch on the scrollbar itself
            auto* sequence = static_cast<GdkEventSequence*>(l->data);
            if (sequence != gdk_event_get_event_sequence(newTouch)) {
                const GdkEvent* last = gtk_gesture_get_last_event(touches.get(), sequence);
                res = res || gdk_event_get_time(newTouch) - gdk_event_get_time(last) < TOUCH_TIMEOUT_MS;
            }
        }
        g_list_free(sequences);
        return res;
    }

    bool shouldIgnore(const GdkEvent* event) {
        GdkEventSequence* sequence = gdk_event_get_event_sequence(event);
        switch (gdk_event_get_event_type(event)) {
            case GDK_TOUCH_BEGIN:
                if (isInUse(event)) {
                    g_debug("Ignoring a touch on a scrollbar: the content is in use");
                    ignored.insert(sequence);
                    return true;
                }
                ignored.erase(sequence);  // In case we missed the end of an earlier touch
                return false;
            case GDK_TOUCH_END:
            case GDK_TOUCH_CANCEL:
                return ignored.erase(sequence) != 0;
            default:
                return ignored.count(sequence) != 0;
        }
    }
};
};  // namespace

void xoj::gui::ignoreScrollbarTouchWhileInUse(GtkScrolledWindow* scrolledWindow, std::function<bool()> isContentInUse) {
    // Any gesture that can track several touches would do. More fingers than "n-points" would be denied.
    constexpr guint MAX_TOUCHES = 20;
    const auto filter = std::make_shared<Filter>();
    filter->touches.reset(
            GTK_GESTURE(g_object_new(GTK_TYPE_GESTURE_SWIPE, "widget", scrolledWindow, "n-points", MAX_TOUCHES,
                                     "touch-only", true, "propagation-phase", GTK_PHASE_CAPTURE, nullptr)),
            xoj::util::adopt);
    filter->isContentInUse = std::move(isContentInUse);

    for (GtkWidget* scrollbar:
         {gtk_scrolled_window_get_hscrollbar(scrolledWindow), gtk_scrolled_window_get_vscrollbar(scrolledWindow)}) {
        using Data = std::shared_ptr<Filter>;
        g_signal_connect_data(scrollbar, "touch-event",
                              G_CALLBACK(+[](GtkWidget*, GdkEvent* event, gpointer d) -> gboolean {
                                  return (*static_cast<Data*>(d))->shouldIgnore(event);
                              }),
                              new Data(filter), xoj::util::closure_notify_cb<Data>, GConnectFlags(0));
    }
}
#else
// GTK 4 has neither the crash nor touch events as signals
void xoj::gui::ignoreScrollbarTouchWhileInUse(GtkScrolledWindow*, std::function<bool()>) {}
#endif
