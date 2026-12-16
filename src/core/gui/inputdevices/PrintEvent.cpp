#include "PrintEvent.h"

#include <bitset>
#include <iomanip>

using namespace xoj::input;

namespace {

struct TimeToReadable {
    guint32 ts;
    guint32 reference;
};

template <typename StreamType>
StreamType& operator<<(StreamType& str, TimeToReadable t) {
    if (t.ts > t.reference) {
        static constexpr guint32 SECOND = 1000;
        static constexpr guint32 MINUTE = 60 * SECOND;
        static constexpr guint32 HOUR = 60 * MINUTE;

        guint32 diff = t.ts - t.reference;
        auto h = diff / HOUR;
        auto m = (diff % HOUR) / MINUTE;
        auto s = (diff % MINUTE) / SECOND;
        auto ms = diff % SECOND;

        auto fill = str.fill();
        str.fill('0');
        str << h << ":" << std::setw(2) << m << ":" << std::setw(2) << s << "." << std::setw(3) << ms;
        str.fill(fill);
    } else {
        str << "Erronous value";
    }
    str << "  (" << t.ts << ")";
    return str;
}

const char* inputSourceToString(GdkInputSource source) {
    switch (source) {
        case GDK_SOURCE_MOUSE:
            return "GDK_SOURCE_MOUSE";
        case GDK_SOURCE_PEN:
            return "GDK_SOURCE_PEN";
        case GDK_SOURCE_KEYBOARD:
            return "GDK_SOURCE_KEYBOARD";
        case GDK_SOURCE_TOUCHSCREEN:
            return "GDK_SOURCE_TOUCHSCREEN";
        case GDK_SOURCE_TOUCHPAD:
            return "GDK_SOURCE_TOUCHPAD";
        case GDK_SOURCE_TRACKPOINT:
            return "GDK_SOURCE_TRACKPOINT";
        case GDK_SOURCE_TABLET_PAD:
            return "GDK_SOURCE_TABLET_PAD";
        default:
            return "GDK_SOURCE_UNKNOWN";
    }
}

const char* deviceToolTypeToString(GdkDeviceToolType type) {
    switch (type) {
        case GDK_DEVICE_TOOL_TYPE_PEN:
            return "GDK_DEVICE_TOOL_TYPE_PEN";
        case GDK_DEVICE_TOOL_TYPE_ERASER:
            return "GDK_DEVICE_TOOL_TYPE_ERASER";
        case GDK_DEVICE_TOOL_TYPE_BRUSH:
            return "GDK_DEVICE_TOOL_TYPE_BRUSH";
        case GDK_DEVICE_TOOL_TYPE_PENCIL:
            return "GDK_DEVICE_TOOL_TYPE_PENCIL";
        case GDK_DEVICE_TOOL_TYPE_AIRBRUSH:
            return "GDK_DEVICE_TOOL_TYPE_AIRBRUSH";
        case GDK_DEVICE_TOOL_TYPE_MOUSE:
            return "GDK_DEVICE_TOOL_TYPE_MOUSE";
        case GDK_DEVICE_TOOL_TYPE_LENS:
            return "GDK_DEVICE_TOOL_TYPE_LENS";
        case GDK_DEVICE_TOOL_TYPE_UNKNOWN:
        default:
            return "GDK_DEVICE_TOOL_TYPE_UNKNOWN";
    }
}

const char* gdkEventTypeToString(GdkEventType type) {
    switch (type) {
        case GDK_DELETE:
            return "GDK_DELETE";
        case GDK_MOTION_NOTIFY:
            return "GDK_MOTION_NOTIFY";
        case GDK_BUTTON_PRESS:
            return "GDK_BUTTON_PRESS";
        case GDK_BUTTON_RELEASE:
            return "GDK_BUTTON_RELEASE";
        case GDK_KEY_PRESS:
            return "GDK_KEY_PRESS";
        case GDK_KEY_RELEASE:
            return "GDK_KEY_RELEASE";
        case GDK_ENTER_NOTIFY:
            return "GDK_ENTER_NOTIFY";
        case GDK_LEAVE_NOTIFY:
            return "GDK_LEAVE_NOTIFY";
        case GDK_FOCUS_CHANGE:
            return "GDK_FOCUS_CHANGE";
        case GDK_PROXIMITY_IN:
            return "GDK_PROXIMITY_IN";
        case GDK_PROXIMITY_OUT:
            return "GDK_PROXIMITY_OUT";
        case GDK_DRAG_ENTER:
            return "GDK_DRAG_ENTER";
        case GDK_DRAG_LEAVE:
            return "GDK_DRAG_LEAVE";
        case GDK_DRAG_MOTION:
            return "GDK_DRAG_MOTION";
        case GDK_DROP_START:
            return "GDK_DROP_START";
        case GDK_SCROLL:
            return "GDK_SCROLL";
        case GDK_GRAB_BROKEN:
            return "GDK_GRAB_BROKEN";
        case GDK_TOUCH_BEGIN:
            return "GDK_TOUCH_BEGIN";
        case GDK_TOUCH_UPDATE:
            return "GDK_TOUCH_UPDATE";
        case GDK_TOUCH_END:
            return "GDK_TOUCH_END";
        case GDK_TOUCH_CANCEL:
            return "GDK_TOUCH_CANCEL";
        case GDK_TOUCHPAD_SWIPE:
            return "GDK_TOUCHPAD_SWIPE";
        case GDK_TOUCHPAD_PINCH:
            return "GDK_TOUCHPAD_PINCH";
        case GDK_PAD_BUTTON_PRESS:
            return "GDK_PAD_BUTTON_PRESS";
        case GDK_PAD_BUTTON_RELEASE:
            return "GDK_PAD_BUTTON_RELEASE";
        case GDK_PAD_RING:
            return "GDK_PAD_RING";
        case GDK_PAD_STRIP:
            return "GDK_PAD_STRIP";
        case GDK_PAD_GROUP_MODE:
            return "GDK_PAD_GROUP_MODE";
        case GDK_TOUCHPAD_HOLD:
            return "GDK_TOUCHPAD_HOLD";
        default:
            return "GDK_EVENT_UNKNOWN";
    }
}

const char* scrollDirectionToString(GdkScrollDirection dir) {
    switch (dir) {
        case GDK_SCROLL_UP:
            return "GDK_SCROLL_UP";
        case GDK_SCROLL_DOWN:
            return "GDK_SCROLL_DOWN";
        case GDK_SCROLL_LEFT:
            return "GDK_SCROLL_LEFT";
        case GDK_SCROLL_RIGHT:
            return "GDK_SCROLL_RIGHT";
        case GDK_SCROLL_SMOOTH:
            return "GDK_SCROLL_SMOOTH";
        default:
            return "GDK_SCROLL_UNKNOWN";
    }
}

}  // namespace

void xoj::input::printEvent(std::ostream& str, const InputEvent& e, guint32 referenceTime) {
    static constexpr const char* deviceClassToString[] = {"INPUT_DEVICE_MOUSE", "INPUT_DEVICE_PEN",
                                                          "INPUT_DEVICE_ERASER", "INPUT_DEVICE_TOUCHSCREEN",
                                                          "INPUT_DEVICE_IGNORE"};

    static constexpr const char* inputEventTypeToString[] = {"UNKNOWN",
                                                             "BUTTON_PRESS_EVENT",
                                                             "BUTTON_2_PRESS_EVENT",
                                                             "BUTTON_3_PRESS_EVENT",
                                                             "BUTTON_RELEASE_EVENT",
                                                             "MOTION_EVENT",
                                                             "ENTER_EVENT",
                                                             "LEAVE_EVENT",
                                                             "PROXIMITY_IN_EVENT",
                                                             "PROXIMITY_OUT_EVENT",
                                                             "SCROLL_EVENT",
                                                             "GRAB_BROKEN_EVENT"};

    str << "Device " << e.device << ": " << deviceClassToString[e.deviceClass]
        << " - Name: " << (e.deviceName ? e.deviceName : "(null)") << "\n";
    str << "   Timestamp: " << TimeToReadable{e.timestamp, referenceTime} << "\n";
    if (e.device) {
        str << "   GdkInputSource: " << inputSourceToString(gdk_device_get_source(e.device)) << "\n";
    }
    str << "   EvType: " << inputEventTypeToString[e.type] << "\n";
    str << "   Button: " << e.button << "\n";
    str << "   Touch Seq.: " << e.sequence << "\n";
    str << "   x: " << e.absolute.x << "  y: " << e.absolute.y << "  pressure: " << e.pressure << "\n";
    str << "   State: " << std::bitset<8 * sizeof(decltype(e.state))>(e.state) << std::endl;
}

void xoj::input::printGdkEvent(std::ostream& str, GdkEvent* e, guint32 referenceTime) {
    if (!e) {
        return;
    }

    const GdkEventType type = gdk_event_get_event_type(e);
    str << "Event:          " << e << "\n";
    str << "   Timestamp:   " << TimeToReadable{gdk_event_get_time(e), referenceTime} << "\n";
    str << "   Type:        " << gdkEventTypeToString(type) << "\n";
    if (GdkDevice* d = gdk_event_get_device(e); d) {
        const char* name = gdk_device_get_name(d);
        str << "   Device:      " << d << " : " << inputSourceToString(gdk_device_get_source(d)) << " -- "
            << (name ? name : "(null)") << "\n";
    }
    if (GdkDeviceTool* t = gdk_event_get_device_tool(e); t) {
        str << "   DeviceTool:  " << t << " (" << deviceToolTypeToString(gdk_device_tool_get_tool_type(t)) << ")\n";
    }
    if (type == GDK_BUTTON_PRESS || type == GDK_BUTTON_RELEASE) {
        str << "   Button:      " << gdk_button_event_get_button(e) << "\n";
    }
    if (type == GDK_KEY_PRESS || type == GDK_KEY_RELEASE) {
        str << "   Key:         " << gdk_key_event_get_keyval(e) << "\n";
    }
    if (auto* seq = gdk_event_get_event_sequence(e); seq) {
        str << "   Sequence:    " << seq << "\n";
    }
    if (GdkModifierType state = gdk_event_get_modifier_state(e); state != 0) {
        str << "   State:       " << std::bitset<8 * sizeof(decltype(state))>(state) << std::endl;
    }
    if (double x = 0.0, y = 0.0; gdk_event_get_position(e, &x, &y)) {
        str << "   Coords:      " << x << "   " << y << "\n";
    }
    if (double p = 0.0; gdk_event_get_axis(e, GDK_AXIS_PRESSURE, &p)) {
        str << "   Pressure:    " << p << "\n";
    }
    if (type == GDK_SCROLL) {
        const GdkScrollDirection dir = gdk_scroll_event_get_direction(e);
        str << "   ScrollDir:   " << scrollDirectionToString(dir) << "\n";
        if (dir == GDK_SCROLL_SMOOTH) {
            double dx = 0.0, dy = 0.0;
            gdk_scroll_event_get_deltas(e, &dx, &dy);
            str << "   ScrollDelta: " << dx << "   " << dy << "\n";
        }
    }
}
