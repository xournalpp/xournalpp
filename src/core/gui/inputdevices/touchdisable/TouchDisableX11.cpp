#include "TouchDisableX11.h"

#include "config-features.h"  // for ENABLE_X11
#ifdef ENABLE_X11

#include <vector>  // for vector

#include <X11/Xatom.h>          // for XA_INTEGER
#include <X11/extensions/XI.h>  // for XI_TOUCHSCREEN
#include <gdk/gdk.h>            // for gdk_display_get_default
#include <gdk/x11/gdkx.h>       // for GDK_IS_X11_DISPLAY, gdk_x11_display_get_xdisplay
#include <glib.h>               // for g_message, g_warning

TouchDisableX11::TouchDisableX11() = default;

TouchDisableX11::~TouchDisableX11() {
    for (auto dev: touchdevs) {
        XCloseDevice(display, dev);
    }
    touchdevs.clear();

    display = nullptr;
}

void TouchDisableX11::init() {
    // Get display from GTK, verifying X11 backend at runtime (safe on Wayland)
    GdkDisplay* gdkDisplay = gdk_display_get_default();
    if (!gdkDisplay || !GDK_IS_X11_DISPLAY(gdkDisplay)) {
        g_warning("X11 Touch disabler requested, but active GDK display is not X11");
        return;
    }

    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    display = gdk_x11_display_get_xdisplay(gdkDisplay);
    G_GNUC_END_IGNORE_DEPRECATIONS
    if (display == nullptr) {
        g_warning("Could not open X11 display");
        return;
    }

    touchAtom = XInternAtom(display, "TOUCHSCREEN", true);
    if (touchAtom == None) {
        touchAtom = XInternAtom(display, XI_TOUCHSCREEN, false);
    }


    int inputDeviceCount = 0;
    XDeviceInfo* devices = XListInputDevices(display, &inputDeviceCount);
    for (int i = 0; i < inputDeviceCount; i++) {
        if (devices[i].type == touchAtom) {
            const auto dev = XOpenDevice(display, devices[i].id);
            if (!dev) {
                g_warning("Failed to open touch device \"%s\"", devices[i].name);
                continue;
            }

            g_message("X11 Touch disabler active for device \"%s\"", devices[i].name);
            touchdevs.emplace_back(dev);
        }
    }
    XFreeDeviceList(devices);

    if (touchdevs.empty()) {
        g_warning("Could not find touchscreen device for disabling");
        return;
    }

    enabledAtom = XInternAtom(display, "Device Enabled", false);
}

void TouchDisableX11::enableTouch() {
    if (touchdevs.empty()) {
        return;
    }

    unsigned char value = 1;
    for (auto dev: touchdevs) {
        XChangeDeviceProperty(display, dev, enabledAtom, XA_INTEGER, 8, PropModeReplace, &value, 1);
    }
    g_message("X11 Touch enabled");
}

void TouchDisableX11::disableTouch() {
    if (touchdevs.empty()) {
        return;
    }

    unsigned char value = 0;
    for (auto dev: touchdevs) {
        XChangeDeviceProperty(display, dev, enabledAtom, XA_INTEGER, 8, PropModeReplace, &value, 1);
    }
    g_message("X11 Touch disabled");
}

#endif
