//
// Created by ulrich on 17.05.19.
//

#include "InputEvents.h"

#include "control/settings/Settings.h"       // for Settings
#include "control/settings/SettingsEnums.h"  // for InputDeviceTypeOption
#include "util/Point.h"

static auto translateEventType(GdkEventType type) -> InputEventType {
    switch (type) {
        case GDK_MOTION_NOTIFY:
        case GDK_TOUCH_UPDATE:
            return MOTION_EVENT;
        case GDK_BUTTON_PRESS:
        case GDK_TOUCH_BEGIN:
            return BUTTON_PRESS_EVENT;
        case GDK_BUTTON_RELEASE:
        case GDK_TOUCH_END:
        case GDK_TOUCH_CANCEL:
            return BUTTON_RELEASE_EVENT;
        case GDK_ENTER_NOTIFY:
            return ENTER_EVENT;
        case GDK_LEAVE_NOTIFY:
            return LEAVE_EVENT;
        case GDK_PROXIMITY_IN:
            return PROXIMITY_IN_EVENT;
        case GDK_PROXIMITY_OUT:
            return PROXIMITY_OUT_EVENT;
        case GDK_SCROLL:
            return SCROLL_EVENT;
        case GDK_GRAB_BROKEN:
            return GRAB_BROKEN_EVENT;
        default:
            // Events we do not care about or handle otherwise (e.g. key events)
            return UNKNOWN;
    }
}

auto InputEvents::translateDeviceType(const std::string& name, GdkInputSource source, Settings* settings)
        -> InputDeviceClass {
    InputDeviceTypeOption deviceType = settings->getDeviceClassForDevice(name, source);
    switch (deviceType) {
        case InputDeviceTypeOption::Disabled:
            return INPUT_DEVICE_IGNORE;
        case InputDeviceTypeOption::Mouse:
        case InputDeviceTypeOption::MouseKeyboardCombo:
            return INPUT_DEVICE_MOUSE;
        case InputDeviceTypeOption::Pen:
            return INPUT_DEVICE_PEN;
        case InputDeviceTypeOption::Eraser:
            return INPUT_DEVICE_ERASER;
        case InputDeviceTypeOption::Touchscreen:
            return INPUT_DEVICE_TOUCHSCREEN;
        default:
            return INPUT_DEVICE_IGNORE;
    }
}

auto InputEvents::translateDeviceType(GdkDevice* device, Settings* settings) -> InputDeviceClass {
    return translateDeviceType(device, device ? gdk_device_get_device_tool(device) : nullptr, settings);
}

auto InputEvents::resolveDevice(GdkDevice* device, GdkDeviceTool* tool) -> GdkDevice* {
    if (!device || !tool || gdk_device_get_source(device) == GDK_SOURCE_PEN) {
        return device;
    }

    // Wayland delivers tablet events on a logical pointer with GDK_SOURCE_MOUSE.
    // Look up the physical tablet so its device mapping applies to both ends of the stylus.
    GdkSeat* seat = gdk_device_get_seat(device);
    if (!seat) {
        return device;
    }
    GList* tablets = gdk_seat_get_devices(seat, GDK_SEAT_CAPABILITY_TABLET_STYLUS);
    for (GList* node = tablets; node; node = node->next) {
        auto* tablet = GDK_DEVICE(node->data);
        if (gdk_device_get_device_tool(tablet) == tool) {
            device = tablet;
            break;
        }
    }
    g_list_free(tablets);
    return device;
}

auto InputEvents::translateDeviceType(GdkDevice* device, GdkDeviceTool* tool, Settings* settings) -> InputDeviceClass {
    if (!device) {
        return INPUT_DEVICE_IGNORE;
    }

    const char* name = gdk_device_get_name(device);
    const auto source = tool ? GDK_SOURCE_PEN : gdk_device_get_source(device);
    InputDeviceClass deviceClass = translateDeviceType(name ? std::string(name) : std::string(), source, settings);

    // In GTK4, tablet erasers report GDK_SOURCE_PEN on the device and GDK_DEVICE_TOOL_TYPE_ERASER on GdkDeviceTool
    if (deviceClass == INPUT_DEVICE_PEN && tool && gdk_device_tool_get_tool_type(tool) == GDK_DEVICE_TOOL_TYPE_ERASER) {
        return INPUT_DEVICE_ERASER;
    }

    return deviceClass;
}

auto InputEvents::translateEvent(GdkEvent* sourceEvent, Settings* settings,
                                 const xoj::util::Point<double>& relativeOffset) -> InputEvent {
    InputEvent targetEvent{};
    if (!sourceEvent) {
        return targetEvent;
    }

    // Map the event type to our internal ones
    GdkEventType sourceEventType = gdk_event_get_event_type(sourceEvent);
    targetEvent.type = translateEventType(sourceEventType);

    GdkDeviceTool* tool = gdk_event_get_device_tool(sourceEvent);
    targetEvent.device = resolveDevice(gdk_event_get_device(sourceEvent), tool);
    if (!targetEvent.device) {
        return targetEvent;
    }

    targetEvent.deviceClass = translateDeviceType(targetEvent.device, tool, settings);

    targetEvent.deviceName = gdk_device_get_name(targetEvent.device);
    targetEvent.deviceId = DeviceId(targetEvent.device);

    // Copy both coordinates of the event
    gdk_event_get_position(sourceEvent, &targetEvent.absolute.x, &targetEvent.absolute.y);
    targetEvent.relative = targetEvent.absolute + relativeOffset;

    // Copy the event button if there is any
    if (sourceEventType == GDK_BUTTON_PRESS || sourceEventType == GDK_BUTTON_RELEASE) {
        targetEvent.button = gdk_button_event_get_button(sourceEvent);
    } else if (sourceEventType == GDK_TOUCH_BEGIN || sourceEventType == GDK_TOUCH_END ||
               sourceEventType == GDK_TOUCH_CANCEL) {
        // As we only handle single finger events we can set the button statically to 1
        targetEvent.button = 1;
    }
    targetEvent.state = gdk_event_get_modifier_state(sourceEvent);

    // Copy the timestamp
    targetEvent.timestamp = gdk_event_get_time(sourceEvent);

    // Copy the pressure & tilt data if available
    if (!gdk_event_get_axis(sourceEvent, GDK_AXIS_PRESSURE, &targetEvent.pressure)) {
        targetEvent.pressure = Point::NO_PRESSURE;
    }
    gdk_event_get_axis(sourceEvent, GDK_AXIS_XTILT, &targetEvent.xTilt);
    gdk_event_get_axis(sourceEvent, GDK_AXIS_YTILT, &targetEvent.yTilt);

    // Copy the event sequence if there is any, and report no pressure
    if (sourceEventType == GDK_TOUCH_BEGIN || sourceEventType == GDK_TOUCH_UPDATE || sourceEventType == GDK_TOUCH_END ||
        sourceEventType == GDK_TOUCH_CANCEL) {
        targetEvent.sequence = gdk_event_get_event_sequence(sourceEvent);
        targetEvent.pressure = Point::NO_PRESSURE;
    }

    return targetEvent;
}
