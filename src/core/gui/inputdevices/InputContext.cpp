//
// Created by ulrich on 06.04.19.
// Native GTK4 EventController & Gesture rewrite.
//

#include "InputContext.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <iostream>
#include <string>
#include <utility>

#include <glib-object.h>

#include "control/Control.h"                            // for Control
#include "control/DeviceListHelper.h"                   // for InputDevice
#include "control/settings/Settings.h"                  // for Settings
#include "control/tools/TextEditor.h"                   // for TextEditor
#include "control/zoom/ZoomControl.h"                   // for ZoomControl
#include "gui/XournalView.h"                            // for XournalView
#include "gui/dialog/DeviceTestingArea.h"               // for DeviceTestingArea
#include "gui/inputdevices/GeometryToolInputHandler.h"  // for GeometryToolInputHandler
#include "gui/inputdevices/HandRecognition.h"           // for HandRecognition
#include "gui/inputdevices/KeyboardInputHandler.h"      // for KeyboardInputHandler
#include "gui/inputdevices/MouseInputHandler.h"         // for MouseInputHandler
#include "gui/inputdevices/StylusInputHandler.h"        // for StylusInputHandler
#include "gui/inputdevices/TouchDrawingInputHandler.h"  // for TouchDrawingInputHandler
#include "gui/inputdevices/TouchInputHandler.h"         // for TouchInputHandler
#include "util/Assert.h"                                // for xoj_assert

#include "InputEvents.h"   // for InputEvent
#include "config-debug.h"  // for DEBUG_INPUT

#ifdef DEBUG_INPUT
#include "PrintEvent.h"
#endif

namespace {

KeyEvent buildKeyEvent(GtkEventControllerKey* self, guint keyval, GdkModifierType state) {
    GdkEvent* gdkEvent = gtk_event_controller_get_current_event(GTK_EVENT_CONTROLLER(self));
    GdkModifierType consumed =
            gdkEvent ? gdk_key_event_get_consumed_modifiers(gdkEvent) : static_cast<GdkModifierType>(0);
    KeyEvent e{};
    e.keyval = keyval;
    e.state = static_cast<GdkModifierType>(state & gtk_accelerator_get_default_mod_mask() & ~consumed);
    e.sourceEvent = gdkEvent;
    return e;
}

/// Bit representing a stylus button in InputContext::stylusButtonsHeld
guint32 stylusButtonBit(guint button) { return guint32(1) << std::min<guint>(button, 31); }

}  // namespace

InputContext::InputContext(XournalView* view, ScrollHandling* scrollHandling):
        view(view),
        scrollHandling(scrollHandling),
        settings(view->getControl()->getSettings()),
        stylusHandler(std::make_unique<StylusInputHandler>(this)),
        mouseHandler(std::make_unique<MouseInputHandler>(this)),
        touchDrawingHandler(std::make_unique<TouchDrawingInputHandler>(this)),
        keyboardHandler(std::make_unique<KeyboardInputHandler>(this)),
        touchHandler(std::make_unique<TouchInputHandler>(this)),
        handRecognition(std::make_unique<HandRecognition>(this)) {
    for (const InputDevice& savedDevices: this->view->getControl()->getSettings()->getKnownInputDevices()) {
        this->knownDevices.insert(savedDevices.getName());
    }
}

InputContext::InputContext(Settings* settings, DeviceTestingArea& testing):
        view(nullptr),
        scrollHandling(nullptr),
        settings(settings),
        stylusHandler(std::make_unique<TestingHandler<StylusInputHandler>>(this, DeviceTestingArea::HandlerType::STYLUS,
                                                                           testing)),
        mouseHandler(std::make_unique<TestingHandler<MouseInputHandler>>(this, DeviceTestingArea::HandlerType::MOUSE,
                                                                         testing)),
        touchHandler(std::make_unique<TestingHandler<TouchInputHandler>>(this, DeviceTestingArea::HandlerType::TOUCH,
                                                                         testing)),
        handRecognition(std::make_unique<HandRecognition>(this)) {
    for (const InputDevice& savedDevices: settings->getKnownInputDevices()) {
        this->knownDevices.insert(savedDevices.getName());
    }
}

InputContext::~InputContext() { disconnect(); }

void InputContext::disconnect() {
    if (this->widget) {
        g_signal_handlers_disconnect_by_data(this->widget, this);
    }
    for (const auto& ctrl: this->controllers) {
        g_signal_handlers_disconnect_by_data(ctrl.get(), this);
        if (auto* target = gtk_event_controller_get_widget(ctrl.get())) {
            gtk_widget_remove_controller(target, ctrl.get());
        }
    }
    this->controllers.clear();
    for (const auto& seat: this->watchedSeats) {
        g_signal_handlers_disconnect_by_data(seat.get(), this);
    }
    this->watchedSeats.clear();
    this->deviceCache.clear();
    this->widget = nullptr;

    // The controllers are gone: do not keep pointers to them or state that refers to their sequences.
    this->keyController = nullptr;
    this->stylusGesture = nullptr;
    this->mouseClickGesture = nullptr;
    this->mouseDragGesture = nullptr;
    this->touchZoomGesture = nullptr;
    this->touchDragGesture = nullptr;
    this->geomMouseDragGesture = nullptr;
    this->geomTouchDragGesture = nullptr;
    this->geomTouchZoomGesture = nullptr;
    this->geomTouchRotateGesture = nullptr;

    this->lastLoggedEvent = nullptr;
    this->touchDragSequence = nullptr;
    this->activeMouseSequence = nullptr;
    this->activeMouseDevice.reset();
    this->activeMouseButton = 0;
    this->stylusDown = false;
    this->activeStylusButton = 0;
    this->stylusButtonsHeld = 0;
    this->stylusTapCount = 0;
    this->geomStylusActive = false;
    this->geomMouseActive = false;
    this->geomTouchActive = false;
}

void InputContext::addController(GtkEventController* controller, GtkWidget* target) {
    this->controllers.emplace_back(controller, xoj::util::ref);
    gtk_widget_add_controller(target ? target : this->widget, controller);
}

auto InputContext::getScrollOffset() const -> xoj::util::Point<double> {
    if (!this->view) {
        return {0.0, 0.0};
    }
    GtkXournal* xournal = GTK_XOURNAL(this->view->getWidget());
    return {gtk_adjustment_get_value(xournal->hadjustment), gtk_adjustment_get_value(xournal->vadjustment)};
}

void InputContext::invalidateDeviceCache() {
    this->deviceCache.clear();
    if (this->settings) {
        this->cachedDeviceClassRevision = this->settings->getDeviceClassRevision();
    }
}

void InputContext::watchSeat(GdkSeat* seat) const {
    if (!seat) {
        return;
    }
    for (const auto& existing: this->watchedSeats) {
        if (existing.get() == seat) {
            return;
        }
    }
    auto onDeviceChanged =
            +[](GdkSeat*, GdkDevice*, gpointer data) { static_cast<InputContext*>(data)->invalidateDeviceCache(); };
    g_signal_connect(seat, "device-added", G_CALLBACK(onDeviceChanged), const_cast<InputContext*>(this));
    g_signal_connect(seat, "device-removed", G_CALLBACK(onDeviceChanged), const_cast<InputContext*>(this));
    this->watchedSeats.emplace_back(seat, xoj::util::ref);
}

auto InputContext::classifyDevice(GdkDevice* device, GdkDeviceTool* tool) const -> const CachedDeviceInfo& {
    static const CachedDeviceInfo emptyInfo{nullptr, INPUT_DEVICE_IGNORE, DeviceId{}, ""};
    if (!device) {
        return emptyInfo;
    }

    const auto revision = this->settings ? this->settings->getDeviceClassRevision() : 0;
    if (this->cachedDeviceClassRevision != revision) {
        this->deviceCache.clear();
        this->cachedDeviceClassRevision = revision;
    }

    const DeviceCacheKey key{device, tool};
    if (auto it = this->deviceCache.find(key); it != this->deviceCache.end()) {
        return it->second;
    }

    if (GdkSeat* seat = gdk_device_get_seat(device)) {
        watchSeat(seat);
    }

    GdkDevice* resolved = InputEvents::resolveDevice(device, tool);
    const InputDeviceClass deviceClass = InputEvents::translateDeviceType(resolved, tool, this->settings);
    const gchar* name = resolved ? gdk_device_get_name(resolved) : nullptr;
    CachedDeviceInfo info{resolved, deviceClass, DeviceId(resolved), name ? name : ""};
    return this->deviceCache.emplace(key, info).first->second;
}

bool InputContext::shouldReplayMotionBacklog(const InputEvent& event) const {
    if (!this->view || this->geomStylusActive || this->geomMouseActive || this->geomTouchActive) {
        return false;
    }

    const PenInputHandler* handler = nullptr;
    switch (event.deviceClass) {
        case INPUT_DEVICE_MOUSE:
            handler = this->mouseHandler.get();
            break;
        case INPUT_DEVICE_PEN:
        case INPUT_DEVICE_ERASER:
            handler = this->stylusHandler.get();
            break;
        case INPUT_DEVICE_TOUCHSCREEN:
            if (this->settings && this->settings->getTouchDrawingEnabled()) {
                handler = this->touchDrawingHandler.get();
            }
            break;
        case INPUT_DEVICE_IGNORE:
        default:
            return false;
    }
    return handler && handler->isActiveFreehandStroke();
}

void InputContext::recordKnownDevice(GdkDevice* device) {
    if (!device) {
        return;
    }
    const GdkInputSource inputSource = gdk_device_get_source(device);
    if (inputSource == GDK_SOURCE_KEYBOARD) {
        return;
    }
    const char* name = gdk_device_get_name(device);
    if (!name || !*name) {
        return;
    }
    if (this->knownDevices.find(name) == this->knownDevices.end()) {
        this->knownDevices.insert(name);
        this->getSettings()->transactionStart();
        auto deviceClassOption = this->getSettings()->getDeviceClassForDevice(std::string(name), inputSource);
        this->getSettings()->setDeviceClassForDevice(device, deviceClassOption);
        this->getSettings()->transactionEnd();
    }
}

void InputContext::maybeLogCurrentEvent(GtkEventController* controller) {
    GdkEvent* ev = gtk_event_controller_get_current_event(controller);
    if (!ev || ev == this->lastLoggedEvent) {
        return;
    }
    this->lastLoggedEvent = ev;
    printDebug(ev);
    if (this->logFunction) {
        (*this->logFunction)(ev);
    }
}

void InputContext::cancelActiveTouchGestures() {
    auto denyAndReset = [](GtkGesture* gesture) {
        if (!gesture) {
            return;
        }
        gtk_gesture_set_state(gesture, GTK_EVENT_SEQUENCE_DENIED);
        gtk_event_controller_reset(GTK_EVENT_CONTROLLER(gesture));
    };
    denyAndReset(this->touchZoomGesture);
    denyAndReset(this->touchDragGesture);
    denyAndReset(this->geomTouchZoomGesture);
    denyAndReset(this->geomTouchRotateGesture);
    denyAndReset(this->geomTouchDragGesture);
    this->geomTouchActive = false;
}

bool InputContext::isStylusEvent(GtkEventController* controller) {
    // Match GtkGestureStylus (stylus_only = true), which only accepts events with a GdkDeviceTool.
    // Pen devices without a GdkDeviceTool fall through to the pointer controllers and are routed
    // to stylusHandler via dispatchMouseEvent() based on InputEvent::deviceClass.
    GdkEvent* ev = gtk_event_controller_get_current_event(controller);
    return ev && gdk_event_get_device_tool(ev) != nullptr;
}

bool InputContext::isTouchEvent(GtkEventController* controller) {
    GdkEvent* ev = gtk_event_controller_get_current_event(controller);
    if (ev) {
        const GdkEventType type = gdk_event_get_event_type(ev);
        if (type == GDK_TOUCH_BEGIN || type == GDK_TOUCH_UPDATE || type == GDK_TOUCH_END || type == GDK_TOUCH_CANCEL) {
            return true;
        }
        if (gdk_event_get_pointer_emulated(ev)) {
            return true;
        }
    }
    GdkDevice* dev = gtk_event_controller_get_current_event_device(controller);
    return dev && gdk_device_get_source(dev) == GDK_SOURCE_TOUCHSCREEN;
}

bool InputContext::isTouchscreenClassEvent(GtkEventController* controller) const {
    if (!isTouchEvent(controller)) {
        return false;
    }
    // A touchscreen the user mapped to mouse or pen must reach the pointer pipeline instead of the touch gestures.
    GdkDevice* dev = gtk_event_controller_get_current_event_device(controller);
    return !dev || classifyDevice(dev, nullptr).deviceClass == INPUT_DEVICE_TOUCHSCREEN;
}

bool InputContext::isGestureActive(GtkGesture* gesture) { return gesture && gtk_gesture_is_active(gesture); }

bool InputContext::isTouchpadEvent(GtkEventController* controller) {
    GdkEvent* ev = gtk_event_controller_get_current_event(controller);
    if (ev) {
        const GdkEventType type = gdk_event_get_event_type(ev);
        if (type == GDK_TOUCHPAD_PINCH || type == GDK_TOUCHPAD_SWIPE || type == GDK_TOUCHPAD_HOLD) {
            return true;
        }
    }
    GdkDevice* dev = gtk_event_controller_get_current_event_device(controller);
    return dev && gdk_device_get_source(dev) == GDK_SOURCE_TOUCHPAD;
}

InputEvent InputContext::makeInputEvent(GtkEventController* controller, InputEventType type, double x, double y,
                                        GdkDevice* device, GdkDeviceTool* tool, guint button,
                                        GdkEventSequence* sequence) const {
    InputEvent ev{};
    const auto& info = classifyDevice(device, tool);
    ev.type = type;
    ev.device = info.resolvedDevice;
    ev.deviceClass = info.deviceClass;
    ev.deviceName = info.deviceName;
    ev.deviceId = info.deviceId;
    ev.absolute = {x, y};
    ev.relative = ev.absolute + getScrollOffset();
    ev.button = button;
    if (controller) {
        ev.state = gtk_event_controller_get_current_event_state(controller);
        if (GdkEvent* source = gtk_event_controller_get_current_event(controller)) {
            double axis;
            if (gdk_event_get_axis(source, GDK_AXIS_PRESSURE, &axis)) {
                ev.pressure = axis;
            }
            gdk_event_get_axis(source, GDK_AXIS_XTILT, &ev.xTilt);
            gdk_event_get_axis(source, GDK_AXIS_YTILT, &ev.yTilt);
        }
        ev.timestamp = gtk_event_controller_get_current_event_time(controller);
    }
    ev.sequence = sequence;
    return ev;
}

void InputContext::dispatchMotion(GtkEventController* controller, InputEvent event,
                                  const std::function<void(const InputEvent&)>& dispatch) const {
    if (shouldReplayMotionBacklog(event)) {
        GdkEvent* source = gtk_event_controller_get_current_event(controller);
        GdkTimeCoord* history = nullptr;
        guint count = 0;
        xoj::util::Point<double> origin{0, 0};
        if (GTK_IS_GESTURE_STYLUS(controller)) {
            // GtkGestureStylus translates its backlog to widget coordinates.
            gtk_gesture_stylus_get_backlog(GTK_GESTURE_STYLUS(controller), &history, &count);
        } else if (source) {
            // GDK's history is surface-relative. The current point is available in both spaces.
            xoj::util::Point<double> surface;
            if (gdk_event_get_position(source, &surface.x, &surface.y)) {
                history = gdk_event_get_history(source, &count);
                origin = event.absolute - surface;
            }
        }

        const auto scrollOffset = getScrollOffset();
        constexpr auto positionAxes = GDK_AXIS_FLAG_X | GDK_AXIS_FLAG_Y;
        for (guint i = 0; i < count; ++i) {
            const auto& coord = history[i];
            if ((coord.flags & positionAxes) != positionAxes) {
                continue;
            }
            InputEvent sample = event;
            sample.isBacklog = true;
            sample.timestamp = coord.time;
            sample.absolute = origin + xoj::util::Point<double>{coord.axes[GDK_AXIS_X], coord.axes[GDK_AXIS_Y]};
            sample.relative = sample.absolute + scrollOffset;
            sample.pressure = coord.flags & GDK_AXIS_FLAG_PRESSURE ? coord.axes[GDK_AXIS_PRESSURE] : Point::NO_PRESSURE;
            sample.xTilt = coord.flags & GDK_AXIS_FLAG_XTILT ? coord.axes[GDK_AXIS_XTILT] : 0.0;
            sample.yTilt = coord.flags & GDK_AXIS_FLAG_YTILT ? coord.axes[GDK_AXIS_YTILT] : 0.0;
            dispatch(sample);
        }
        g_free(history);
    }

    event.isBacklog = false;
    event.relative = event.absolute + getScrollOffset();
    dispatch(event);
}

/// Eyedropper mode: a press picks the color under the pointer (any button but the first cancels), the rest of
/// the gesture is swallowed. Returns true when the event has been consumed.
static bool handleColorPick(XournalView* view, InputEvent const& event) {
    if (!view || !view->isPickingColor()) {
        return false;
    }
    if (event.type == MOTION_EVENT || event.type == ENTER_EVENT) {
        view->updateColorPickLoupe(event.absolute, event.relative);
    } else if (event.type == BUTTON_PRESS_EVENT) {
        if (event.button <= 1) {
            view->finishColorPick(event.relative);
        } else {
            view->cancelColorPick();
        }
    }
    return true;
}

bool InputContext::dispatchStylusEvent(InputEvent const& event) {
    if (event.deviceClass == INPUT_DEVICE_IGNORE) {
        return true;
    }
    if (handleColorPick(this->view, event)) {
        return true;
    }
    if (event.deviceClass == INPUT_DEVICE_MOUSE) {
        return this->mouseHandler->handle(event);
    }
    if (event.deviceClass == INPUT_DEVICE_TOUCHSCREEN) {
        if (this->getSettings()->getTouchDrawingEnabled() && this->touchDrawingHandler) {
            return this->touchDrawingHandler->handle(event) || this->touchHandler->handle(event);
        }
        return this->touchHandler->handle(event);
    }
    return this->stylusHandler->handle(event);
}

bool InputContext::dispatchMouseEvent(InputEvent const& event) {
    if (event.deviceClass != INPUT_DEVICE_IGNORE && handleColorPick(this->view, event)) {
        return true;
    }
    if (event.deviceClass == INPUT_DEVICE_IGNORE) {
        return true;
    }
    if (event.deviceClass == INPUT_DEVICE_PEN || event.deviceClass == INPUT_DEVICE_ERASER) {
        return this->stylusHandler->handle(event);
    }
    if (event.deviceClass == INPUT_DEVICE_TOUCHSCREEN) {
        if (this->getSettings()->getTouchDrawingEnabled() && this->touchDrawingHandler) {
            return this->touchDrawingHandler->handle(event) || this->touchHandler->handle(event);
        }
        return this->touchHandler->handle(event);
    }
    return this->mouseHandler->handle(event);
}

void InputContext::connect(GtkWidget* pWidget, bool connectKeyboardHandler,
                           std::optional<std::function<void(GdkEvent*)>> logfunction) {
    xoj_assert(!this->widget && pWidget);
    this->widget = pWidget;
    this->logFunction = std::move(logfunction);
    this->invalidateDeviceCache();

    if (GdkDisplay* display = gtk_widget_get_display(pWidget)) {
        GList* seats = gdk_display_list_seats(display);
        for (GList* node = seats; node; node = node->next) {
            watchSeat(GDK_SEAT(node->data));
        }
        g_list_free(seats);
        watchSeat(gdk_display_get_default_seat(display));
    }

    setupKeyboardAndFocusControllers(connectKeyboardHandler);
    if (this->view) {
        setupGeometryToolControllers();
    }
    setupStylusController();
    setupMouseControllers();
    setupTouchControllers();
    setupScrollController();
}

void InputContext::setupKeyboardAndFocusControllers(bool connectKeyboardHandler) {
    if (connectKeyboardHandler && this->keyboardHandler) {
        GtkEventController* keyCtrl = gtk_event_controller_key_new();
        // GTK dispatches application accelerators during window capture. Let the focused canvas handle its keys first.
        gtk_event_controller_set_propagation_phase(keyCtrl, GTK_PHASE_CAPTURE);
        g_signal_connect(keyCtrl, "key-pressed",
                         G_CALLBACK(+[](GtkEventControllerKey* keys, guint key, guint, GdkModifierType state,
                                        gpointer data) -> gboolean {
                             auto* self = static_cast<InputContext*>(data);
                             return gtk_widget_has_focus(self->widget) &&
                                    self->keyboardHandler->keyPressed(buildKeyEvent(keys, key, state));
                         }),
                         this);
        g_signal_connect(
                keyCtrl, "key-released",
                G_CALLBACK(+[](GtkEventControllerKey* keys, guint key, guint, GdkModifierType state, gpointer data) {
                    auto* self = static_cast<InputContext*>(data);
                    if (gtk_widget_has_focus(self->widget)) {
                        self->keyboardHandler->keyReleased(buildKeyEvent(keys, key, state));
                    }
                }),
                this);
        // The controller lives on the toplevel, which does not exist until the canvas is rooted.
        this->keyController = keyCtrl;
        this->controllers.emplace_back(keyCtrl, xoj::util::adopt);
        g_signal_connect(this->widget, "notify::root", G_CALLBACK(+[](GObject*, GParamSpec*, gpointer data) {
                             static_cast<InputContext*>(data)->updateKeyControllerRoot();
                         }),
                         this);
        updateKeyControllerRoot();
    }

    GtkEventController* focusCtrl = gtk_event_controller_focus_new();
    g_signal_connect(focusCtrl, "enter", G_CALLBACK((+[](GtkEventControllerFocus*, gpointer data) {
                         if (auto* v = static_cast<InputContext*>(data)->getView()) {
                             if (auto* te = v->getControl()->getTextEditor()) {
                                 te->setIMFocus(true);
                             }
                         }
                     })),
                     this);
    g_signal_connect(focusCtrl, "leave", G_CALLBACK((+[](GtkEventControllerFocus*, gpointer data) {
                         if (auto* v = static_cast<InputContext*>(data)->getView()) {
                             v->releaseSpacePan();
                             v->releaseAltColorPick();
                             if (auto* te = v->getControl()->getTextEditor()) {
                                 te->setIMFocus(false);
                             }
                         }
                     })),
                     this);
    addController(focusCtrl);
}

void InputContext::updateKeyControllerRoot() {
    if (!this->keyController || !this->widget) {
        return;
    }
    GtkWidget* root = GTK_WIDGET(gtk_widget_get_root(this->widget));
    GtkWidget* current = gtk_event_controller_get_widget(this->keyController);
    if (current == root) {
        return;
    }
    if (current) {
        // `controllers` keeps the controller alive
        gtk_widget_remove_controller(current, this->keyController);
    }
    if (root) {
        gtk_widget_add_controller(root, GTK_EVENT_CONTROLLER(g_object_ref(this->keyController)));
    }
}

void InputContext::setupGeometryToolControllers() {
    // Capture pointer drags that start on a geometry tool.
    this->geomMouseDragGesture = gtk_gesture_drag_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(this->geomMouseDragGesture), 0);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(this->geomMouseDragGesture), GTK_PHASE_CAPTURE);

    g_signal_connect(this->geomMouseDragGesture, "drag-begin",
                     G_CALLBACK((+[](GtkGestureDrag* drag, gdouble startX, gdouble startY, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         auto* ctrl = GTK_EVENT_CONTROLLER(drag);
                         if (!self->geometryToolInputHandler || (self->view && self->view->isPickingColor()) ||
                             isStylusEvent(ctrl) || self->isTouchscreenClassEvent(ctrl)) {
                             gtk_gesture_set_state(GTK_GESTURE(drag), GTK_EVENT_SEQUENCE_DENIED);
                             return;
                         }
                         GdkDevice* dev = gtk_event_controller_get_current_event_device(ctrl);
                         guint button = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(drag));
                         InputEvent ev =
                                 self->makeInputEvent(ctrl, BUTTON_PRESS_EVENT, startX, startY, dev, nullptr, button);
                         if (self->geometryToolInputHandler->handle(ev)) {
                             self->focusWidget();
                             self->geomMouseActive = true;
                             self->geomMouseDragStart = {startX, startY};
                             gtk_gesture_set_state(GTK_GESTURE(drag), GTK_EVENT_SEQUENCE_CLAIMED);
                         } else {
                             self->geomMouseActive = false;
                             gtk_gesture_set_state(GTK_GESTURE(drag), GTK_EVENT_SEQUENCE_DENIED);
                         }
                     })),
                     this);

    g_signal_connect(this->geomMouseDragGesture, "drag-update",
                     G_CALLBACK((+[](GtkGestureDrag* drag, gdouble offsetX, gdouble offsetY, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         if (!self->geomMouseActive || !self->geometryToolInputHandler) {
                             return;
                         }
                         auto* ctrl = GTK_EVENT_CONTROLLER(drag);
                         GdkDevice* dev = gtk_event_controller_get_current_event_device(ctrl);
                         const double x = self->geomMouseDragStart.x + offsetX;
                         const double y = self->geomMouseDragStart.y + offsetY;
                         InputEvent event = self->makeInputEvent(ctrl, MOTION_EVENT, x, y, dev, nullptr, 0);
                         self->dispatchMotion(ctrl, event, [self](const InputEvent& sample) {
                             self->geometryToolInputHandler->handle(sample);
                         });
                     })),
                     this);

    g_signal_connect(this->geomMouseDragGesture, "drag-end",
                     G_CALLBACK((+[](GtkGestureDrag* drag, gdouble offsetX, gdouble offsetY, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         if (!self->geomMouseActive || !self->geometryToolInputHandler) {
                             self->geomMouseActive = false;
                             return;
                         }
                         auto* ctrl = GTK_EVENT_CONTROLLER(drag);
                         GdkDevice* dev = gtk_event_controller_get_current_event_device(ctrl);
                         guint button = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(drag));
                         const double x = self->geomMouseDragStart.x + offsetX;
                         const double y = self->geomMouseDragStart.y + offsetY;
                         InputEvent ev = self->makeInputEvent(ctrl, BUTTON_RELEASE_EVENT, x, y, dev, nullptr, button);
                         self->geometryToolInputHandler->handle(ev);
                         self->geomMouseActive = false;
                     })),
                     this);

    // GTK emits "cancel" and then "drag-end" for a cancelled drag. The latter finds the drag inactive, so the geometry
    // tool must get its release here or it keeps its stroke open.
    g_signal_connect(
            this->geomMouseDragGesture, "cancel", G_CALLBACK((+[](GtkGesture* gesture, GdkEventSequence*, gpointer d) {
                auto* self = static_cast<InputContext*>(d);
                if (!std::exchange(self->geomMouseActive, false) || !self->geometryToolInputHandler) {
                    return;
                }
                auto* ctrl = GTK_EVENT_CONTROLLER(gesture);
                GdkDevice* dev = gtk_event_controller_get_current_event_device(ctrl);
                if (!dev) {
                    dev = gtk_gesture_get_device(gesture);
                }
                if (!dev) {
                    return;
                }
                double offsetX = 0.0, offsetY = 0.0;
                gtk_gesture_drag_get_offset(GTK_GESTURE_DRAG(gesture), &offsetX, &offsetY);
                InputEvent ev =
                        self->makeInputEvent(ctrl, BUTTON_RELEASE_EVENT, self->geomMouseDragStart.x + offsetX,
                                             self->geomMouseDragStart.y + offsetY, dev, nullptr,
                                             gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture)));
                self->geometryToolInputHandler->handle(ev);
            })),
            this);

    addController(GTK_EVENT_CONTROLLER(this->geomMouseDragGesture));

    // Capture touch drags and transforms that start on a geometry tool.
    this->geomTouchDragGesture = gtk_gesture_drag_new();
    gtk_gesture_single_set_touch_only(GTK_GESTURE_SINGLE(this->geomTouchDragGesture), true);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(this->geomTouchDragGesture), GTK_PHASE_CAPTURE);

    this->geomTouchZoomGesture = gtk_gesture_zoom_new();
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(this->geomTouchZoomGesture), GTK_PHASE_CAPTURE);

    this->geomTouchRotateGesture = gtk_gesture_rotate_new();
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(this->geomTouchRotateGesture), GTK_PHASE_CAPTURE);


    g_signal_connect(this->geomTouchDragGesture, "drag-begin",
                     G_CALLBACK((+[](GtkGestureDrag* drag, gdouble startX, gdouble startY, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         auto* ctrl = GTK_EVENT_CONTROLLER(drag);
                         if (!self->geometryToolInputHandler || (self->view && self->view->isPickingColor()) ||
                             !self->geometryToolInputHandler->canHandleTouch() ||
                             !self->isTouchscreenClassEvent(ctrl) || isTouchpadEvent(ctrl) ||
                             !self->geometryToolInputHandler->isInsideTool({startX, startY})) {
                             gtk_gesture_set_state(GTK_GESTURE(drag), GTK_EVENT_SEQUENCE_DENIED);
                             return;
                         }
                         self->geomTouchActive = true;
                         self->geomTouchDragStart = {startX, startY};
                         gtk_gesture_set_state(GTK_GESTURE(drag), GTK_EVENT_SEQUENCE_CLAIMED);
                         self->geometryToolInputHandler->onTouchPanBegin({startX, startY});
                     })),
                     this);

    g_signal_connect(this->geomTouchDragGesture, "drag-update",
                     G_CALLBACK((+[](GtkGestureDrag*, gdouble offsetX, gdouble offsetY, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         if (!self->geomTouchActive || !self->geometryToolInputHandler ||
                             isGestureActive(self->geomTouchZoomGesture)) {
                             return;
                         }
                         self->geometryToolInputHandler->onTouchPanUpdate(
                                 {self->geomTouchDragStart.x + offsetX, self->geomTouchDragStart.y + offsetY});
                     })),
                     this);

    g_signal_connect(this->geomTouchDragGesture, "drag-end",
                     G_CALLBACK((+[](GtkGestureDrag*, gdouble, gdouble, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         if (self->geometryToolInputHandler) {
                             self->geometryToolInputHandler->onTouchPanEnd();
                         }
                         if (!isGestureActive(self->geomTouchZoomGesture)) {
                             self->geomTouchActive = false;
                         }
                     })),
                     this);

    g_signal_connect(this->geomTouchDragGesture, "cancel", G_CALLBACK((+[](GtkGesture*, GdkEventSequence*, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         if (self->geometryToolInputHandler) {
                             self->geometryToolInputHandler->onTouchPanEnd();
                         }
                         if (!isGestureActive(self->geomTouchZoomGesture)) {
                             self->geomTouchActive = false;
                         }
                     })),
                     this);

    g_signal_connect(this->geomTouchZoomGesture, "begin",
                     G_CALLBACK((+[](GtkGesture* gesture, GdkEventSequence* seq, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         auto* ctrl = GTK_EVENT_CONTROLLER(gesture);
                         if (!self->geometryToolInputHandler || (self->view && self->view->isPickingColor()) ||
                             !self->geometryToolInputHandler->canHandleTouch() ||
                             !self->isTouchscreenClassEvent(ctrl) || isTouchpadEvent(ctrl)) {
                             gtk_gesture_set_state(gesture, GTK_EVENT_SEQUENCE_DENIED);
                             return;
                         }
                         if (!self->geomTouchActive) {
                             double px = 0.0, py = 0.0;
                             if (!gtk_gesture_get_point(gesture, seq, &px, &py) ||
                                 !self->geometryToolInputHandler->isInsideTool({px, py})) {
                                 gtk_gesture_set_state(gesture, GTK_EVENT_SEQUENCE_DENIED);
                                 return;
                             }
                             self->geomTouchActive = true;
                         }
                         if (gtk_gesture_is_active(gesture)) {
                             gtk_gesture_set_state(gesture, GTK_EVENT_SEQUENCE_CLAIMED);
                             double cx = 0.0, cy = 0.0;
                             if (gtk_gesture_get_bounding_box_center(gesture, &cx, &cy)) {
                                 self->geometryToolInputHandler->onTouchTransformBegin({cx, cy});
                             }
                         }
                     })),
                     this);

    g_signal_connect(this->geomTouchZoomGesture, "scale-changed",
                     G_CALLBACK((+[](GtkGestureZoom* zoom, gdouble scale, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         if (!self->geomTouchActive || !self->geometryToolInputHandler) {
                             return;
                         }
                         double cx = 0.0, cy = 0.0;
                         if (gtk_gesture_get_bounding_box_center(GTK_GESTURE(zoom), &cx, &cy)) {
                             self->geometryToolInputHandler->onTouchScaleUpdate(scale, {cx, cy});
                         }
                     })),
                     this);

    g_signal_connect(this->geomTouchZoomGesture, "end",
                     G_CALLBACK((+[](GtkGesture* gesture, GdkEventSequence*, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         if (self->geometryToolInputHandler && !gtk_gesture_is_active(gesture)) {
                             self->geometryToolInputHandler->onTouchTransformEnd();
                             if (!isGestureActive(self->geomTouchDragGesture)) {
                                 self->geomTouchActive = false;
                             }
                         }
                     })),
                     this);

    g_signal_connect(this->geomTouchZoomGesture, "cancel", G_CALLBACK((+[](GtkGesture*, GdkEventSequence*, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         if (self->geometryToolInputHandler) {
                             self->geometryToolInputHandler->onTouchTransformEnd();
                         }
                         self->geomTouchActive = false;
                     })),
                     this);

    g_signal_connect(this->geomTouchRotateGesture, "angle-changed",
                     G_CALLBACK((+[](GtkGestureRotate* rotate, gdouble /*angle*/, gdouble angleDelta, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         if (!self->geomTouchActive || !self->geometryToolInputHandler) {
                             return;
                         }
                         double cx = 0.0, cy = 0.0;
                         if (!gtk_gesture_get_bounding_box_center(GTK_GESTURE(rotate), &cx, &cy)) {
                             return;
                         }
                         // Allow moving without accidental rotation unless the second finger is also inside the tool
                         bool secondFingerInside = true;
                         GList* sequences = gtk_gesture_get_sequences(GTK_GESTURE(rotate));
                         if (sequences && sequences->next) {
                             auto* secondSeq = static_cast<GdkEventSequence*>(sequences->next->data);
                             double sx = 0.0, sy = 0.0;
                             if (gtk_gesture_get_point(GTK_GESTURE(rotate), secondSeq, &sx, &sy)) {
                                 secondFingerInside = self->geometryToolInputHandler->isInsideTool({sx, sy});
                             }
                         }
                         g_list_free(sequences);
                         self->geometryToolInputHandler->onTouchRotateUpdate(angleDelta, {cx, cy}, secondFingerInside);
                     })),
                     this);

    addController(GTK_EVENT_CONTROLLER(this->geomTouchDragGesture));
    addController(GTK_EVENT_CONTROLLER(this->geomTouchZoomGesture));
    addController(GTK_EVENT_CONTROLLER(this->geomTouchRotateGesture));
    gtk_gesture_group(this->geomTouchZoomGesture, this->geomTouchRotateGesture);
    gtk_gesture_group(this->geomTouchZoomGesture, this->geomTouchDragGesture);
}

void InputContext::setupStylusController() {
    this->stylusGesture = gtk_gesture_stylus_new();
    gtk_gesture_stylus_set_stylus_only(GTK_GESTURE_STYLUS(this->stylusGesture), true);

    // GtkGestureStylus stops propagation even when denied. Let the geometry tool
    // and the canvas share this controller so each press has only one owner.
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(this->stylusGesture), GTK_PHASE_CAPTURE);

    // Proximity / Hovering
    g_signal_connect(this->stylusGesture, "proximity",
                     G_CALLBACK((+[](GtkGestureStylus* stylus, gdouble x, gdouble y, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         auto* ctrl = GTK_EVENT_CONTROLLER(stylus);
                         self->maybeLogCurrentEvent(ctrl);
                         self->lastPointerPos = {x, y};

                         GdkEvent* gdkEv = gtk_event_controller_get_current_event(ctrl);
                         GdkDevice* dev = gtk_event_controller_get_current_event_device(ctrl);
                         if (!dev && gdkEv) {
                             dev = gdk_event_get_device(gdkEv);
                         }
                         if (!dev) {
                             return;
                         }
                         GdkDeviceTool* tool = gtk_gesture_stylus_get_device_tool(stylus);
                         if (!tool && gdkEv) {
                             tool = gdk_event_get_device_tool(gdkEv);
                         }

                         const GdkEventType gdkType = gdkEv ? gdk_event_get_event_type(gdkEv) : GDK_MOTION_NOTIFY;
                         InputEvent ev = self->makeInputEvent(ctrl, MOTION_EVENT, x, y, dev, tool, 0);
                         self->recordKnownDevice(ev.device);
                         if (ev.deviceClass == INPUT_DEVICE_IGNORE) {
                             return;
                         }

                         if (gdkType == GDK_PROXIMITY_OUT) {
                             ev.type = PROXIMITY_OUT_EVENT;
                             self->dispatchStylusEvent(ev);
                             ev.type = LEAVE_EVENT;
                             self->dispatchStylusEvent(ev);
                             return;
                         }

                         // Palm rejection on proximity/hover
                         self->handRecognition->event(ev.deviceClass);
                         if (self->isBlocked(TOUCHSCREEN)) {
                             self->cancelActiveTouchGestures();
                         }

                         if (gdkType == GDK_PROXIMITY_IN) {
                             ev.type = PROXIMITY_IN_EVENT;
                             self->dispatchStylusEvent(ev);
                             ev.type = ENTER_EVENT;
                             self->dispatchStylusEvent(ev);
                             return;
                         }

                         self->dispatchStylusEvent(ev);
                     })),
                     this);

    // Stylus tip down / barrel button press
    g_signal_connect(this->stylusGesture, "down",
                     G_CALLBACK((+[](GtkGestureStylus* stylus, gdouble x, gdouble y, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         auto* ctrl = GTK_EVENT_CONTROLLER(stylus);
                         self->maybeLogCurrentEvent(ctrl);
                         self->lastPointerPos = {x, y};

                         GdkEvent* gdkEv = gtk_event_controller_get_current_event(ctrl);
                         GdkDevice* dev = gtk_event_controller_get_current_event_device(ctrl);
                         if (!dev && gdkEv) {
                             dev = gdk_event_get_device(gdkEv);
                         }
                         if (!dev) {
                             return;
                         }
                         GdkDeviceTool* tool = gtk_gesture_stylus_get_device_tool(stylus);
                         if (!tool && gdkEv) {
                             tool = gdk_event_get_device_tool(gdkEv);
                         }

                         guint button = 1;
                         if (gdkEv && gdk_event_get_event_type(gdkEv) == GDK_BUTTON_PRESS) {
                             button = gdk_button_event_get_button(gdkEv);
                         } else if (guint curBtn = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(stylus));
                                    curBtn != 0) {
                             button = curBtn;
                         }

                         InputEvent ev = self->makeInputEvent(ctrl, BUTTON_PRESS_EVENT, x, y, dev, tool, button);
                         self->recordKnownDevice(ev.device);

                         if (ev.deviceClass == INPUT_DEVICE_IGNORE) {
                             gtk_gesture_set_state(GTK_GESTURE(stylus), GTK_EVENT_SEQUENCE_DENIED);
                             return;
                         }

                         // Palm rejection: notify HandRecognition and cancel any active touch gestures
                         self->handRecognition->event(ev.deviceClass);
                         if (ev.deviceClass == INPUT_DEVICE_PEN || ev.deviceClass == INPUT_DEVICE_ERASER) {
                             self->cancelActiveTouchGestures();
                         }

                         gtk_gesture_set_state(GTK_GESTURE(stylus), GTK_EVENT_SEQUENCE_CLAIMED);

                         // The tip and each barrel button emit their own "down"/"up". Track them separately so that
                         // releasing a barrel button mid-stroke does not end the stroke, and the other way round.
                         const guint32 buttonBit = stylusButtonBit(button);
                         if (self->stylusButtonsHeld & buttonBit) {
                             return;  // already pressed (synthesized from the button mask or a repeated "down")
                         }
                         const bool additionalButton = self->stylusButtonsHeld != 0;
                         self->stylusButtonsHeld |= buttonBit;
                         self->stylusDown = true;
                         if (additionalButton) {
                             if (self->geomStylusActive) {
                                 return;
                             }
                         } else {
                             self->activeStylusButton = button;
                             const bool pickingColor = self->view && self->view->isPickingColor();
                             self->geomStylusActive = !pickingColor && self->geometryToolInputHandler &&
                                                      self->geometryToolInputHandler->handle(ev);
                             if (self->geomStylusActive) {
                                 self->focusWidget();
                                 return;
                             }
                         }

                         self->dispatchStylusEvent(ev);

                         // Detect stylus double/triple tap on button 1 using GtkSettings double-click thresholds
                         if (button == 1) {
                             int dblTime = 400;
                             int dblDist = 5;
                             if (GtkSettings* gtkSettings = gtk_widget_get_settings(self->widget)) {
                                 g_object_get(gtkSettings, "gtk-double-click-time", &dblTime,
                                              "gtk-double-click-distance", &dblDist, nullptr);
                             }
                             const guint32 dt = ev.timestamp - self->lastStylusTapTime;
                             const double dist = self->lastStylusTapPos.distance(ev.absolute);
                             if (self->stylusTapCount > 0 && dt <= static_cast<guint32>(dblTime) && dist <= dblDist) {
                                 self->stylusTapCount = std::min(self->stylusTapCount + 1, 3);
                             } else {
                                 self->stylusTapCount = 1;
                             }
                             self->lastStylusTapTime = ev.timestamp;
                             self->lastStylusTapPos = ev.absolute;

                             if (self->stylusTapCount == 2) {
                                 InputEvent tapEv = ev;
                                 tapEv.type = BUTTON_2_PRESS_EVENT;
                                 self->dispatchStylusEvent(tapEv);
                             } else if (self->stylusTapCount == 3) {
                                 InputEvent tapEv = ev;
                                 tapEv.type = BUTTON_3_PRESS_EVENT;
                                 self->dispatchStylusEvent(tapEv);
                             }
                         }
                     })),
                     this);

    // Stylus motion while touching: unfold high-frequency backlog BEFORE the current point!
    g_signal_connect(this->stylusGesture, "motion",
                     G_CALLBACK((+[](GtkGestureStylus* stylus, gdouble x, gdouble y, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         auto* ctrl = GTK_EVENT_CONTROLLER(stylus);
                         self->maybeLogCurrentEvent(ctrl);
                         self->lastPointerPos = {x, y};

                         GdkEvent* gdkEv = gtk_event_controller_get_current_event(ctrl);
                         GdkDevice* dev = gtk_event_controller_get_current_event_device(ctrl);
                         if (!dev && gdkEv) {
                             dev = gdk_event_get_device(gdkEv);
                         }
                         if (!dev) {
                             return;
                         }
                         GdkDeviceTool* tool = gtk_gesture_stylus_get_device_tool(stylus);
                         if (!tool && gdkEv) {
                             tool = gdk_event_get_device_tool(gdkEv);
                         }

                         InputEvent baseEv = self->makeInputEvent(ctrl, MOTION_EVENT, x, y, dev, tool, 0);
                         if (baseEv.deviceClass == INPUT_DEVICE_IGNORE) {
                             return;
                         }

                         self->handRecognition->event(baseEv.deviceClass);
                         if (self->isBlocked(TOUCHSCREEN)) {
                             self->cancelActiveTouchGestures();
                         }

                         if (self->geomStylusActive) {
                             if (self->geometryToolInputHandler) {
                                 self->dispatchMotion(ctrl, baseEv, [self](const InputEvent& sample) {
                                     self->geometryToolInputHandler->handle(sample);
                                 });
                             }
                             return;
                         }

                         // Synthesize mid-stroke barrel button changes if modifier button masks changed
                         // Compare with the buttons we already reported, whether through "down"/"up" or earlier here.
                         const auto checkBarrelMask = [&](GdkModifierType mask, guint btn) {
                             const bool wasDown = (self->stylusButtonsHeld & stylusButtonBit(btn)) != 0;
                             const bool isDown = (baseEv.state & mask) != 0;
                             if (wasDown != isDown) {
                                 self->stylusButtonsHeld ^= stylusButtonBit(btn);
                                 InputEvent btnEv = baseEv;
                                 btnEv.type = isDown ? BUTTON_PRESS_EVENT : BUTTON_RELEASE_EVENT;
                                 btnEv.button = btn;
                                 self->dispatchStylusEvent(btnEv);
                             }
                         };
                         checkBarrelMask(GDK_BUTTON2_MASK, 2);
                         checkBarrelMask(GDK_BUTTON3_MASK, 3);

                         self->dispatchMotion(ctrl, baseEv,
                                              [self](const InputEvent& sample) { self->dispatchStylusEvent(sample); });
                     })),
                     this);

    // Stylus lift / barrel button release
    g_signal_connect(
            this->stylusGesture, "up", G_CALLBACK((+[](GtkGestureStylus* stylus, gdouble x, gdouble y, gpointer d) {
                auto* self = static_cast<InputContext*>(d);
                auto* ctrl = GTK_EVENT_CONTROLLER(stylus);
                self->maybeLogCurrentEvent(ctrl);
                self->lastPointerPos = {x, y};

                GdkEvent* gdkEv = gtk_event_controller_get_current_event(ctrl);
                GdkDevice* dev = gtk_event_controller_get_current_event_device(ctrl);
                if (!dev && gdkEv) {
                    dev = gdk_event_get_device(gdkEv);
                }
                GdkDeviceTool* tool = gtk_gesture_stylus_get_device_tool(stylus);
                if (!tool && gdkEv) {
                    tool = gdk_event_get_device_tool(gdkEv);
                }

                guint button = self->activeStylusButton ? self->activeStylusButton : 1;
                if (gdkEv && gdk_event_get_event_type(gdkEv) == GDK_BUTTON_RELEASE) {
                    button = gdk_button_event_get_button(gdkEv);
                }

                self->stylusButtonsHeld &= ~stylusButtonBit(button);
                if (self->stylusButtonsHeld != 0) {
                    // Another button is still held (e.g. the tip lifted while a barrel button stays pressed, or a
                    // barrel button was released mid-stroke): the stylus is still down, only this button ends.
                    if (self->activeStylusButton == button) {
                        self->activeStylusButton = static_cast<guint>(std::countr_zero(self->stylusButtonsHeld));
                    }
                    if (dev && !self->geomStylusActive) {
                        self->dispatchStylusEvent(
                                self->makeInputEvent(ctrl, BUTTON_RELEASE_EVENT, x, y, dev, tool, button));
                    }
                    return;
                }

                self->stylusDown = false;
                self->activeStylusButton = 0;
                // Reset unconditionally, also when the device is unknown
                const bool geomActive = std::exchange(self->geomStylusActive, false);

                if (dev) {
                    InputEvent ev = self->makeInputEvent(ctrl, BUTTON_RELEASE_EVENT, x, y, dev, tool, button);
                    if (geomActive) {
                        if (self->geometryToolInputHandler) {
                            self->geometryToolInputHandler->handle(ev);
                        }
                    } else {
                        self->dispatchStylusEvent(ev);
                    }
                }
            })),
            this);

    g_signal_connect(
            this->stylusGesture, "cancel", G_CALLBACK((+[](GtkGesture* gesture, GdkEventSequence*, gpointer d) {
                auto* self = static_cast<InputContext*>(d);
                if (!self->stylusDown) {
                    return;
                }
                auto* ctrl = GTK_EVENT_CONTROLLER(gesture);
                GdkDevice* dev = gtk_event_controller_get_current_event_device(ctrl);
                GdkDeviceTool* tool = gtk_gesture_stylus_get_device_tool(GTK_GESTURE_STYLUS(gesture));
                self->stylusDown = false;
                self->activeStylusButton = 0;
                self->stylusButtonsHeld = 0;
                if (std::exchange(self->geomStylusActive, false)) {
                    if (dev && self->geometryToolInputHandler) {
                        InputEvent ev = self->makeInputEvent(ctrl, BUTTON_RELEASE_EVENT, self->lastPointerPos.x,
                                                             self->lastPointerPos.y, dev, tool, 1);
                        self->geometryToolInputHandler->handle(ev);
                    }
                    return;
                }
                if (dev) {
                    InputEvent ev = self->makeInputEvent(ctrl, GRAB_BROKEN_EVENT, self->lastPointerPos.x,
                                                         self->lastPointerPos.y, dev, tool, 0);
                    self->dispatchStylusEvent(ev);
                }
            })),
            this);

    addController(GTK_EVENT_CONTROLLER(this->stylusGesture));
}

void InputContext::finishMouseGesture(GtkEventController* controller, xoj::util::Point<double> position,
                                      bool cancelled) {
    if (!this->activeMouseDevice) {
        return;
    }

    GdkEvent* source = gtk_event_controller_get_current_event(controller);
    GdkDevice* device = source ? gdk_event_get_device(source) : gtk_gesture_get_device(GTK_GESTURE(controller));
    if (device && device != this->activeMouseDevice.get()) {
        return;
    }
    if (!cancelled) {
        if (!source || isStylusEvent(controller) || isTouchscreenClassEvent(controller)) {
            return;
        }
        const GdkEventType type = gdk_event_get_event_type(source);
        // A touchscreen mapped to mouse/pen ends its press with the end of its touch sequence
        const bool released =
                type == GDK_BUTTON_RELEASE ?
                        gdk_button_event_get_button(source) == this->activeMouseButton :
                        type == GDK_TOUCH_END && gdk_event_get_event_sequence(source) == this->activeMouseSequence;
        if (!released) {
            return;
        }
    }

    auto pressedDevice = std::move(this->activeMouseDevice);
    auto button = std::exchange(this->activeMouseButton, 0);
    this->activeMouseSequence = nullptr;
    this->lastPointerPos = position;
    maybeLogCurrentEvent(controller);
    InputEvent event = makeInputEvent(controller, cancelled ? GRAB_BROKEN_EVENT : BUTTON_RELEASE_EVENT, position.x,
                                      position.y, pressedDevice.get(), nullptr, button);
    dispatchMouseEvent(event);
}

void InputContext::setupMouseControllers() {
    // 1. GtkGestureClick (button = 0) for press/release and native n_press (double/triple click)
    this->mouseClickGesture = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(this->mouseClickGesture), 0);

    // 2. GtkGestureDrag (button = 0) grouped with click for drag motion (including outside widget bounds)
    this->mouseDragGesture = gtk_gesture_drag_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(this->mouseDragGesture), 0);

    g_signal_connect(this->mouseClickGesture, "pressed",
                     G_CALLBACK((+[](GtkGestureClick* click, gint nPress, gdouble x, gdouble y, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         auto* ctrl = GTK_EVENT_CONTROLLER(click);
                         if (isStylusEvent(ctrl) || self->isTouchscreenClassEvent(ctrl)) {
                             gtk_gesture_set_state(GTK_GESTURE(click), GTK_EVENT_SEQUENCE_DENIED);
                             return;
                         }
                         self->maybeLogCurrentEvent(ctrl);
                         self->lastPointerPos = {x, y};

                         GdkDevice* dev = gtk_event_controller_get_current_event_device(ctrl);
                         if (!dev || self->activeMouseDevice) {
                             return;
                         }
                         self->recordKnownDevice(dev);

                         const guint button = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(click));
                         InputEvent ev = self->makeInputEvent(ctrl, BUTTON_PRESS_EVENT, x, y, dev, nullptr, button);
                         if (ev.deviceClass == INPUT_DEVICE_IGNORE) {
                             gtk_gesture_set_state(GTK_GESTURE(click), GTK_EVENT_SEQUENCE_DENIED);
                             return;
                         }

                         // Claim the grouped click+drag sequence so ancestor gestures (e.g. AdwOverlaySplitView
                         // swipe tracker or GtkScrolledWindow) cannot hijack or cancel active canvas strokes.
                         gtk_gesture_set_state(GTK_GESTURE(click), GTK_EVENT_SEQUENCE_CLAIMED);
                         self->mouseDragStart = {x, y};
                         self->activeMouseDevice.reset(dev, xoj::util::ref);
                         self->activeMouseButton = button;
                         self->activeMouseSequence = gtk_gesture_single_get_current_sequence(GTK_GESTURE_SINGLE(click));
                         self->dispatchMouseEvent(ev);

                         if (nPress == 2) {
                             InputEvent dblEv = ev;
                             dblEv.type = BUTTON_2_PRESS_EVENT;
                             self->dispatchMouseEvent(dblEv);
                         } else if (nPress == 3) {
                             InputEvent triEv = ev;
                             triEv.type = BUTTON_3_PRESS_EVENT;
                             self->dispatchMouseEvent(triEv);
                         }
                     })),
                     this);

    g_signal_connect(this->mouseClickGesture, "released",
                     G_CALLBACK((+[](GtkGestureClick* click, gint /*nPress*/, gdouble x, gdouble y, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         self->finishMouseGesture(GTK_EVENT_CONTROLLER(click), {x, y});
                     })),
                     this);

    g_signal_connect(
            this->mouseClickGesture, "unpaired-release",
            G_CALLBACK((+[](GtkGestureClick* click, gdouble x, gdouble y, guint, GdkEventSequence*, gpointer d) {
                static_cast<InputContext*>(d)->finishMouseGesture(GTK_EVENT_CONTROLLER(click), {x, y});
            })),
            this);

    g_signal_connect(this->mouseDragGesture, "drag-update",
                     G_CALLBACK((+[](GtkGestureDrag* drag, gdouble offsetX, gdouble offsetY, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         auto* ctrl = GTK_EVENT_CONTROLLER(drag);
                         GdkDevice* device = gtk_event_controller_get_current_event_device(ctrl);
                         if (!device || device != self->activeMouseDevice.get() || isStylusEvent(ctrl) ||
                             self->isTouchscreenClassEvent(ctrl)) {
                             return;
                         }
                         self->maybeLogCurrentEvent(ctrl);
                         const double x = self->mouseDragStart.x + offsetX;
                         const double y = self->mouseDragStart.y + offsetY;
                         self->lastPointerPos = {x, y};

                         InputEvent event = self->makeInputEvent(ctrl, MOTION_EVENT, x, y, device, nullptr, 0);
                         self->dispatchMotion(ctrl, event,
                                              [self](const InputEvent& sample) { self->dispatchMouseEvent(sample); });
                     })),
                     this);

    g_signal_connect(this->mouseDragGesture, "drag-end",
                     G_CALLBACK((+[](GtkGestureDrag* drag, gdouble offsetX, gdouble offsetY, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         auto* ctrl = GTK_EVENT_CONTROLLER(drag);
                         // Drag-end also runs when the gesture is cancelled.
                         self->finishMouseGesture(ctrl,
                                                  self->mouseDragStart + xoj::util::Point<double>{offsetX, offsetY});
                     })),
                     this);

    const auto cancel = +[](GtkGesture* gesture, GdkEventSequence* sequence, gpointer data) {
        auto* self = static_cast<InputContext*>(data);
        // Pointers cancel without a sequence. A touch sequence only concerns us if it started the active press.
        if (sequence == self->activeMouseSequence) {
            self->finishMouseGesture(GTK_EVENT_CONTROLLER(gesture), self->lastPointerPos, true);
        }
    };
    g_signal_connect(this->mouseClickGesture, "cancel", G_CALLBACK(cancel), this);
    g_signal_connect(this->mouseDragGesture, "cancel", G_CALLBACK(cancel), this);

    // 3. GtkEventControllerMotion for hover (enter, motion, leave)
    GtkEventController* motionCtrl = gtk_event_controller_motion_new();

    g_signal_connect(motionCtrl, "enter",
                     G_CALLBACK((+[](GtkEventControllerMotion* motion, gdouble x, gdouble y, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         auto* ctrl = GTK_EVENT_CONTROLLER(motion);
                         self->lastPointerPos = {x, y};
                         if (isStylusEvent(ctrl) || isTouchEvent(ctrl)) {
                             return;
                         }
                         self->maybeLogCurrentEvent(ctrl);
                         if (GdkDevice* dev = gtk_event_controller_get_current_event_device(ctrl)) {
                             self->recordKnownDevice(dev);
                             InputEvent ev = self->makeInputEvent(ctrl, ENTER_EVENT, x, y, dev, nullptr, 0);
                             self->dispatchMouseEvent(ev);
                         }
                     })),
                     this);

    g_signal_connect(motionCtrl, "motion",
                     G_CALLBACK((+[](GtkEventControllerMotion* motion, gdouble x, gdouble y, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         auto* ctrl = GTK_EVENT_CONTROLLER(motion);
                         self->lastPointerPos = {x, y};
                         if (isStylusEvent(ctrl) || isTouchEvent(ctrl) || self->activeMouseDevice) {
                             return;
                         }
                         self->maybeLogCurrentEvent(ctrl);
                         if (GdkDevice* dev = gtk_event_controller_get_current_event_device(ctrl)) {
                             InputEvent ev = self->makeInputEvent(ctrl, MOTION_EVENT, x, y, dev, nullptr, 0);
                             self->dispatchMouseEvent(ev);
                         }
                     })),
                     this);

    g_signal_connect(motionCtrl, "leave", G_CALLBACK((+[](GtkEventControllerMotion* motion, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         auto* ctrl = GTK_EVENT_CONTROLLER(motion);
                         if (isStylusEvent(ctrl) || isTouchEvent(ctrl)) {
                             return;
                         }
                         self->maybeLogCurrentEvent(ctrl);
                         if (GdkDevice* dev = gtk_event_controller_get_current_event_device(ctrl)) {
                             InputEvent ev = self->makeInputEvent(ctrl, LEAVE_EVENT, self->lastPointerPos.x,
                                                                  self->lastPointerPos.y, dev, nullptr, 0);
                             self->dispatchMouseEvent(ev);
                         }
                     })),
                     this);

    addController(GTK_EVENT_CONTROLLER(this->mouseClickGesture));
    addController(GTK_EVENT_CONTROLLER(this->mouseDragGesture));
    gtk_gesture_group(this->mouseClickGesture, this->mouseDragGesture);
    addController(motionCtrl);
}

void InputContext::setupTouchControllers() {
    // Pinch-to-zoom + 2-finger pan (GtkGestureZoom) grouped with 1-finger touch drag/drawing (GtkGestureDrag)
    this->touchZoomGesture = gtk_gesture_zoom_new();
    this->touchDragGesture = gtk_gesture_drag_new();
    gtk_gesture_single_set_touch_only(GTK_GESTURE_SINGLE(this->touchDragGesture), true);

    g_signal_connect(this->touchDragGesture, "drag-begin",
                     G_CALLBACK((+[](GtkGestureDrag* drag, gdouble startX, gdouble startY, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         auto* ctrl = GTK_EVENT_CONTROLLER(drag);
                         if (self->isBlocked(TOUCHSCREEN) || isTouchpadEvent(ctrl) || isStylusEvent(ctrl)) {
                             gtk_gesture_set_state(GTK_GESTURE(drag), GTK_EVENT_SEQUENCE_DENIED);
                             return;
                         }
                         self->maybeLogCurrentEvent(ctrl);
                         GdkDevice* dev = gtk_event_controller_get_current_event_device(ctrl);
                         if (!dev) {
                             return;
                         }
                         self->recordKnownDevice(dev);

                         GdkEventSequence* seq = gtk_gesture_single_get_current_sequence(GTK_GESTURE_SINGLE(drag));
                         InputEvent ev =
                                 self->makeInputEvent(ctrl, BUTTON_PRESS_EVENT, startX, startY, dev, nullptr, 1, seq);
                         if (ev.deviceClass != INPUT_DEVICE_TOUCHSCREEN) {
                             if (ev.deviceClass == INPUT_DEVICE_IGNORE) {
                                 gtk_gesture_set_state(GTK_GESTURE(drag), GTK_EVENT_SEQUENCE_DENIED);
                             }
                             return;
                         }

                         GdkEvent* source = gtk_event_controller_get_current_event(ctrl);
                         if (!self->view || !source || gdk_event_get_event_type(source) != GDK_TOUCH_BEGIN ||
                             self->touchHandler->isZooming()) {
                             return;
                         }
                         if (handleColorPick(self->view, ev)) {
                             return;
                         }

                         self->touchDragSequence = seq;
                         self->touchDragStart = {startX, startY};
                         if (self->getSettings()->getTouchDrawingEnabled() && self->touchDrawingHandler) {
                             self->touchDrawingHandler->handle(ev);
                         }
                         self->touchHandler->onPanBegin({startX, startY});
                     })),
                     this);

    g_signal_connect(
            this->touchDragGesture, "drag-update",
            G_CALLBACK((+[](GtkGestureDrag* drag, gdouble offsetX, gdouble offsetY, gpointer d) {
                auto* self = static_cast<InputContext*>(d);
                auto* ctrl = GTK_EVENT_CONTROLLER(drag);
                GdkEvent* source = gtk_event_controller_get_current_event(ctrl);
                if (!self->touchDragSequence || !source || gdk_event_get_event_type(source) != GDK_TOUCH_UPDATE ||
                    gdk_event_get_event_sequence(source) != self->touchDragSequence || self->isBlocked(TOUCHSCREEN)) {
                    return;
                }
                self->maybeLogCurrentEvent(ctrl);
                const double x = self->touchDragStart.x + offsetX;
                const double y = self->touchDragStart.y + offsetY;

                if (self->getSettings()->getTouchDrawingEnabled() && self->touchDrawingHandler) {
                    GdkDevice* dev = gdk_event_get_device(source);
                    InputEvent event =
                            self->makeInputEvent(ctrl, MOTION_EVENT, x, y, dev, nullptr, 0, self->touchDragSequence);
                    if (self->touchDrawingHandler->handle(event)) {
                        return;
                    }
                }
                self->touchHandler->onPanUpdate({x, y});
            })),
            this);

    g_signal_connect(this->touchDragGesture, "drag-end",
                     G_CALLBACK((+[](GtkGestureDrag* drag, gdouble offsetX, gdouble offsetY, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         auto* ctrl = GTK_EVENT_CONTROLLER(drag);
                         GdkEvent* source = gtk_event_controller_get_current_event(ctrl);
                         // Drag recognition also ends when a second finger lands. Zoom-begin cancels that stroke.
                         if (!self->touchDragSequence || !source || gdk_event_get_event_type(source) != GDK_TOUCH_END ||
                             gdk_event_get_event_sequence(source) != self->touchDragSequence) {
                             return;
                         }
                         auto* sequence = std::exchange(self->touchDragSequence, nullptr);
                         self->maybeLogCurrentEvent(ctrl);
                         const double x = self->touchDragStart.x + offsetX;
                         const double y = self->touchDragStart.y + offsetY;
                         if (self->getSettings()->getTouchDrawingEnabled() && self->touchDrawingHandler) {
                             GdkDevice* dev = gdk_event_get_device(source);
                             InputEvent event =
                                     self->makeInputEvent(ctrl, BUTTON_RELEASE_EVENT, x, y, dev, nullptr, 1, sequence);
                             self->touchDrawingHandler->handle(event);
                         }
                         self->touchHandler->onPanEnd();
                     })),
                     this);

    g_signal_connect(this->touchDragGesture, "cancel",
                     G_CALLBACK((+[](GtkGesture* gesture, GdkEventSequence* seq, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         if (!self->touchDragSequence || seq != self->touchDragSequence) {
                             return;
                         }
                         self->touchDragSequence = nullptr;
                         auto* ctrl = GTK_EVENT_CONTROLLER(gesture);
                         if (self->touchDrawingHandler) {
                             GdkDevice* dev = gtk_event_controller_get_current_event_device(ctrl);
                             InputEvent ev = self->makeInputEvent(ctrl, GRAB_BROKEN_EVENT, self->touchDragStart.x,
                                                                  self->touchDragStart.y, dev, nullptr, 1, seq);
                             self->touchDrawingHandler->cancelActiveStroke(ev);
                         }
                         self->touchHandler->onPanEnd();
                     })),
                     this);

    // GtkGestureZoom: handles 2-finger pinch-to-zoom + 2-finger pan (and touch sequence forwarding for
    // DeviceTestingArea)
    g_signal_connect(this->touchZoomGesture, "begin",
                     G_CALLBACK((+[](GtkGesture* gesture, GdkEventSequence* seq, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         auto* ctrl = GTK_EVENT_CONTROLLER(gesture);
                         // Deny touchpad pinch here: ZoomControl handles touchpad pinch with TouchpadZoomGuard
                         if (self->isBlocked(TOUCHSCREEN) || isTouchpadEvent(ctrl) || !isTouchEvent(ctrl)) {
                             gtk_gesture_set_state(gesture, GTK_EVENT_SEQUENCE_DENIED);
                             return;
                         }
                         self->maybeLogCurrentEvent(ctrl);
                         GdkDevice* dev = gtk_event_controller_get_current_event_device(ctrl);
                         if (!dev) {
                             return;
                         }
                         self->recordKnownDevice(dev);

                         double px = 0.0, py = 0.0;
                         gtk_gesture_get_point(gesture, seq, &px, &py);
                         InputEvent ev = self->makeInputEvent(ctrl, BUTTON_PRESS_EVENT, px, py, dev, nullptr, 1, seq);
                         if (ev.deviceClass != INPUT_DEVICE_TOUCHSCREEN) {
                             gtk_gesture_set_state(gesture, GTK_EVENT_SEQUENCE_DENIED);
                             return;
                         }

                         if (!self->view) {
                             // DeviceTestingArea testing mode
                             self->touchHandler->handle(ev);
                             return;
                         }

                         if (gtk_gesture_is_active(gesture)) {
                             // 2nd finger landed: transition cleanly from 1-finger drawing/pan to 2-finger pinch/pan
                             gtk_gesture_set_state(gesture, GTK_EVENT_SEQUENCE_CLAIMED);
                             self->touchDragSequence = nullptr;
                             if (self->touchDrawingHandler) {
                                 self->touchDrawingHandler->cancelActiveStroke(ev);
                             }
                             double cx = 0.0, cy = 0.0;
                             if (gtk_gesture_get_bounding_box_center(gesture, &cx, &cy)) {
                                 self->touchHandler->onZoomBegin({cx, cy});
                             }
                         }
                     })),
                     this);

    g_signal_connect(this->touchZoomGesture, "update",
                     G_CALLBACK((+[](GtkGesture* gesture, GdkEventSequence* seq, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         if (self->view) {
                             return;
                         }
                         // DeviceTestingArea testing mode
                         auto* ctrl = GTK_EVENT_CONTROLLER(gesture);
                         self->maybeLogCurrentEvent(ctrl);
                         double px = 0.0, py = 0.0;
                         gtk_gesture_get_point(gesture, seq, &px, &py);
                         if (GdkDevice* dev = gtk_event_controller_get_current_event_device(ctrl)) {
                             InputEvent ev = self->makeInputEvent(ctrl, MOTION_EVENT, px, py, dev, nullptr, 0, seq);
                             self->touchHandler->handle(ev);
                         }
                     })),
                     this);

    g_signal_connect(this->touchZoomGesture, "scale-changed",
                     G_CALLBACK((+[](GtkGestureZoom* zoom, gdouble scale, gpointer d) {
                         auto* self = static_cast<InputContext*>(d);
                         if (!self->view) {
                             return;
                         }
                         auto* ctrl = GTK_EVENT_CONTROLLER(zoom);
                         if (self->isBlocked(TOUCHSCREEN)) {
                             self->touchHandler->onZoomEnd();
                             return;
                         }
                         self->maybeLogCurrentEvent(ctrl);
                         double cx = 0.0, cy = 0.0;
                         if (gtk_gesture_get_bounding_box_center(GTK_GESTURE(zoom), &cx, &cy)) {
                             self->touchHandler->onZoomUpdate(scale, {cx, cy});
                         }
                     })),
                     this);

    g_signal_connect(
            this->touchZoomGesture, "end", G_CALLBACK((+[](GtkGesture* gesture, GdkEventSequence* seq, gpointer d) {
                auto* self = static_cast<InputContext*>(d);
                auto* ctrl = GTK_EVENT_CONTROLLER(gesture);
                if (!self->view) {
                    double px = 0.0, py = 0.0;
                    gtk_gesture_get_point(gesture, seq, &px, &py);
                    if (GdkDevice* dev = gtk_event_controller_get_current_event_device(ctrl)) {
                        InputEvent ev = self->makeInputEvent(ctrl, BUTTON_RELEASE_EVENT, px, py, dev, nullptr, 1, seq);
                        self->touchHandler->handle(ev);
                    }
                    return;
                }
                if (!gtk_gesture_is_active(gesture)) {
                    self->touchHandler->onZoomEnd();
                }
            })),
            this);

    g_signal_connect(
            this->touchZoomGesture, "cancel", G_CALLBACK((+[](GtkGesture* gesture, GdkEventSequence* seq, gpointer d) {
                auto* self = static_cast<InputContext*>(d);
                auto* ctrl = GTK_EVENT_CONTROLLER(gesture);
                if (!self->view) {
                    double px = 0.0, py = 0.0;
                    gtk_gesture_get_point(gesture, seq, &px, &py);
                    if (GdkDevice* dev = gtk_event_controller_get_current_event_device(ctrl)) {
                        InputEvent ev = self->makeInputEvent(ctrl, BUTTON_RELEASE_EVENT, px, py, dev, nullptr, 1, seq);
                        self->touchHandler->handle(ev);
                    }
                    return;
                }
                self->touchHandler->onZoomCancel();
            })),
            this);

    addController(GTK_EVENT_CONTROLLER(this->touchZoomGesture));
    addController(GTK_EVENT_CONTROLLER(this->touchDragGesture));
    gtk_gesture_group(this->touchZoomGesture, this->touchDragGesture);
}

void InputContext::setupScrollController() {
    GtkEventController* scrollCtrl = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);
    g_signal_connect(
            scrollCtrl, "scroll",
            G_CALLBACK((+[](GtkEventControllerScroll* scroll, gdouble /*dx*/, gdouble /*dy*/, gpointer d) -> gboolean {
                auto* self = static_cast<InputContext*>(d);
                auto* ctrl = GTK_EVENT_CONTROLLER(scroll);
                self->maybeLogCurrentEvent(ctrl);

                // Ctrl+scroll zoom is owned by ZoomControl (capture phase on the scrolled window, so it runs before
                // this controller). Hand wheel/touchpad scroll to GtkScrolledWindow
                return GDK_EVENT_PROPAGATE;
            })),
            this);
    addController(scrollCtrl);
}

auto InputContext::getXournal() const -> GtkXournal* { return GTK_XOURNAL(widget); }

auto InputContext::getView() const -> XournalView* { return view; }

auto InputContext::getSettings() const -> Settings* { return settings; }

auto InputContext::getToolHandler() const -> ToolHandler* { return view->getControl()->getToolHandler(); }

auto InputContext::getScrollHandling() const -> ScrollHandling* { return this->scrollHandling; }

auto InputContext::getHandRecognition() const -> HandRecognition* { return this->handRecognition.get(); }

auto InputContext::getLastPointerPosition() const -> xoj::util::Point<double> { return this->lastPointerPos; }

void InputContext::setGeometryToolInputHandler(std::unique_ptr<GeometryToolInputHandler> handler) {
    this->geometryToolInputHandler = std::move(handler);
}

auto InputContext::getGeometryToolInputHandler() const -> GeometryToolInputHandler* {
    return geometryToolInputHandler.get();
}

void InputContext::resetGeometryToolInputHandler() {
    this->geomMouseActive = false;
    this->geomStylusActive = false;
    this->geomTouchActive = false;
    this->geometryToolInputHandler.reset();
}

bool InputContext::hasActiveInput() const {
    return this->activeMouseDevice.get() != nullptr || this->stylusDown || this->touchDragSequence != nullptr ||
           this->geomMouseActive || this->geomStylusActive || this->geomTouchActive;
}

void InputContext::cancelActiveToolInput() {
    this->geomMouseActive = false;
    this->geomStylusActive = false;
    this->geomTouchActive = false;
    if (this->geometryToolInputHandler) {
        this->geometryToolInputHandler->cancelActiveInput();
    }
    if (this->mouseHandler) {
        this->mouseHandler->onBlock();
    }
    if (this->stylusHandler) {
        this->stylusHandler->onBlock();
    }
    if (this->touchDrawingHandler) {
        this->touchDrawingHandler->onBlock();
    }
}

/**
 * Focus the widget
 */
void InputContext::focusWidget() {
    if (!gtk_widget_has_focus(widget)) {
        gtk_widget_grab_focus(widget);
    }
}

void InputContext::blockDevice(InputContext::DeviceType deviceType) {
    if (geometryToolInputHandler) {
        geometryToolInputHandler->blockDevice(deviceType);
    }
    switch (deviceType) {
        case MOUSE:
            this->mouseHandler->block(true);
            break;
        case STYLUS:
            this->stylusHandler->block(true);
            break;
        case TOUCHSCREEN:
            this->cancelActiveTouchGestures();
            if (this->touchDrawingHandler) {
                this->touchDrawingHandler->block(true);
            }
            this->touchHandler->block(true);
            break;
    }
}

void InputContext::unblockDevice(InputContext::DeviceType deviceType) {
    if (geometryToolInputHandler) {
        geometryToolInputHandler->unblockDevice(deviceType);
    }
    switch (deviceType) {
        case MOUSE:
            this->mouseHandler->block(false);
            break;
        case STYLUS:
            this->stylusHandler->block(false);
            break;
        case TOUCHSCREEN:
            if (this->touchDrawingHandler) {
                this->touchDrawingHandler->block(false);
            }
            this->touchHandler->block(false);
            break;
    }
}

auto InputContext::isBlocked(InputContext::DeviceType deviceType) -> bool {
    switch (deviceType) {
        case MOUSE:
            return this->mouseHandler->isBlocked();
        case STYLUS:
            return this->stylusHandler->isBlocked();
        case TOUCHSCREEN:
            return this->touchHandler->isBlocked() ||
                   (this->touchDrawingHandler && this->touchDrawingHandler->isBlocked());
    }
    return false;
}

void InputContext::printDebug(GdkEvent* event) {
#ifdef DEBUG_INPUT
    if (!event) {
        return;
    }
    auto print = [&]() {
        GdkDevice* device = gdk_event_get_device(event);
        if (device) {
            static constexpr const char* inputClassToString[] = {"INPUT_DEVICE_MOUSE", "INPUT_DEVICE_PEN",
                                                                 "INPUT_DEVICE_ERASER", "INPUT_DEVICE_TOUCHSCREEN",
                                                                 "INPUT_DEVICE_IGNORE"};
            InputDeviceClass deviceClass =
                    InputEvents::translateDeviceType(device, gdk_event_get_device_tool(event), this->getSettings());
            std::cout << "Device Class:\t" << inputClassToString[deviceClass] << "\treceived:\n";
        } else {
            std::cout << "Device Class:\t: none (device is NULL)\n";
        }
        xoj::input::printGdkEvent(std::cout, event, 0);
    };

#ifndef DEBUG_INPUT_PRINT_ALL_MOTION_EVENTS
    static bool motionEventBlock = false;
    if (gdk_event_get_event_type(event) == GDK_MOTION_NOTIFY) {
        if (!motionEventBlock) {
            motionEventBlock = true;
            print();
        }
    } else {
        motionEventBlock = false;
        print();
    }
#else
    print();
#endif  // DEBUG_INPUT_PRINT_ALL_MOTION_EVENTS
#else
    (void)event;
#endif  // DEBUG_INPUT
}
