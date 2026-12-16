#include <gtest/gtest.h>
#include <gtk/gtk.h>

#include "control/zoom/TouchpadZoomGuard.h"
#include "control/zoom/ZoomControl.h"

namespace {

void processEventsFor(gint64 milliseconds) {
    const auto deadline = g_get_monotonic_time() + milliseconds * G_TIME_SPAN_MILLISECOND;
    do {
        while (g_main_context_iteration(nullptr, false)) {}
        g_usleep(1000);
    } while (g_get_monotonic_time() < deadline);
}

class TouchpadZoomGuardTest: public ::testing::Test {
protected:
    void SetUp() override {
        if (!gtk_init_check()) {
            GTEST_SKIP() << "Requires a GTK display";
        }

        window = gtk_window_new();
        gtk_window_set_default_size(GTK_WINDOW(window), 400, 400);
        scrolled = GTK_SCROLLED_WINDOW(gtk_scrolled_window_new());
        auto* content = gtk_drawing_area_new();
        gtk_widget_set_size_request(content, 2000, 20000);
        gtk_scrolled_window_set_child(scrolled, content);
        gtk_window_set_child(GTK_WINDOW(window), GTK_WIDGET(scrolled));
        gtk_window_present(GTK_WINDOW(window));
        processEventsFor(30);

        auto* display = gtk_widget_get_display(window);
        pointer = gdk_seat_get_pointer(gdk_display_get_default_seat(display));
        adjustment = gtk_scrolled_window_get_vadjustment(scrolled);
        gtk_adjustment_set_value(adjustment, 5000);
    }

    void TearDown() override {
        if (window) {
            gtk_window_destroy(GTK_WINDOW(window));
            window = nullptr;
        }
    }

    // Distinct non-null sentinel pointers for source identity checks without dereferencing.
    const GdkDevice* fakeTouchpad = reinterpret_cast<const GdkDevice*>(0x1001);
    const GdkDevice* fakeMouse = reinterpret_cast<const GdkDevice*>(0x1002);

    TouchpadZoomGuard guard;
    GtkWidget* window = nullptr;
    GtkScrolledWindow* scrolled = nullptr;
    GtkAdjustment* adjustment = nullptr;
    GdkDevice* pointer = nullptr;
};

TEST_F(TouchpadZoomGuardTest, blocksSmoothTouchpadScrollDuringPinch) {
    // Wayland reports pinch and finger scrolling through different source devices.
    guard.begin(scrolled, pointer);
    EXPECT_TRUE(guard.isActive());
    EXPECT_TRUE(guard.blocksScroll(GDK_SCROLL_SMOOTH, GDK_SOURCE_TOUCHPAD, fakeTouchpad));
    EXPECT_FALSE(guard.blocksScroll(nullptr));
}

TEST_F(TouchpadZoomGuardTest, suppressesTailThenResumesNormalTouchpadScrolling) {
    guard.begin(scrolled, pointer);
    guard.end();
    EXPECT_FALSE(guard.isActive());
    EXPECT_TRUE(guard.blocksScroll(GDK_SCROLL_SMOOTH, GDK_SOURCE_TOUCHPAD, fakeTouchpad));
    processEventsFor(250);
    EXPECT_FALSE(guard.blocksScroll(GDK_SCROLL_SMOOTH, GDK_SOURCE_TOUCHPAD, fakeTouchpad));
}

TEST_F(TouchpadZoomGuardTest, preservesDiscreteWheelsAndSeparateSmoothMouse) {
    guard.begin(scrolled, pointer);
    EXPECT_FALSE(guard.blocksScroll(GDK_SCROLL_DOWN, GDK_SOURCE_MOUSE, fakeMouse));
    EXPECT_FALSE(guard.blocksScroll(GDK_SCROLL_UP, GDK_SOURCE_TOUCHPAD, fakeTouchpad));
    EXPECT_FALSE(guard.blocksScroll(GDK_SCROLL_SMOOTH, GDK_SOURCE_MOUSE, fakeMouse));
}

TEST_F(TouchpadZoomGuardTest, handlesPinchReportedThroughLogicalPointerAndResets) {
    guard.begin(scrolled, pointer);
    EXPECT_TRUE(guard.blocksScroll(GDK_SCROLL_SMOOTH, GDK_SOURCE_MOUSE, pointer));
    EXPECT_FALSE(guard.blocksScroll(GDK_SCROLL_DOWN, GDK_SOURCE_MOUSE, pointer));
    guard.reset();
    EXPECT_FALSE(guard.isActive());
    EXPECT_FALSE(guard.blocksScroll(GDK_SCROLL_SMOOTH, GDK_SOURCE_MOUSE, pointer));
    // A late end event after losing focus must not start another cooldown.
    guard.end();
    EXPECT_FALSE(guard.blocksScroll(GDK_SCROLL_SMOOTH, GDK_SOURCE_MOUSE, pointer));
}

TEST_F(TouchpadZoomGuardTest, newPinchDuringCooldownKeepsBlockingUntilItEnds) {
    guard.begin(scrolled, pointer);
    guard.end();
    guard.begin(scrolled, pointer);
    processEventsFor(250);
    EXPECT_TRUE(guard.blocksScroll(GDK_SCROLL_SMOOTH, GDK_SOURCE_TOUCHPAD, fakeTouchpad));
    guard.end();
    EXPECT_TRUE(guard.blocksScroll(GDK_SCROLL_SMOOTH, GDK_SOURCE_TOUCHPAD, fakeTouchpad));
    processEventsFor(250);
    EXPECT_FALSE(guard.blocksScroll(GDK_SCROLL_SMOOTH, GDK_SOURCE_TOUCHPAD, fakeTouchpad));
}

TEST_F(TouchpadZoomGuardTest, cancelZoomSequenceIsSafeWhenIdle) {
    ZoomControl zoom;
    zoom.cancelZoomSequence();
    EXPECT_FALSE(zoom.isZoomSequenceActive());
    EXPECT_DOUBLE_EQ(zoom.getZoom(), 1.0);
}

TEST_F(TouchpadZoomGuardTest, preservesKineticScrollingSettingOnBegin) {
    for (bool kinetic: {true, false}) {
        guard.reset();
        gtk_scrolled_window_set_kinetic_scrolling(scrolled, kinetic);
        guard.begin(scrolled, pointer);
        EXPECT_EQ(static_cast<bool>(gtk_scrolled_window_get_kinetic_scrolling(scrolled)), kinetic);
    }
}

}  // namespace
