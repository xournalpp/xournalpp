//
// Created by ulrich on 08.04.19.
//

#include "MouseInputHandler.h"

#include <cmath>  // for abs

#include "control/ToolHandler.h"               // for ToolHandler
#include "control/settings/SettingsEnums.h"    // for Button, BUTTON_MOUSE_M...
#include "gui/XournalView.h"                   // for XournalView
#include "gui/XournalppCursor.h"               // for XournalppCursor
#include "gui/inputdevices/InputEvents.h"      // for InputEvent, BUTTON_PRE...
#include "gui/inputdevices/PenInputHandler.h"  // for PenInputHandler
#include "gui/widgets/XournalWidget.h"         // for GtkXournal

#include "InputContext.h"  // for InputContext
#include "InputUtils.h"    // for InputUtils

class Settings;
class XojPageView;

MouseInputHandler::MouseInputHandler(InputContext* inputContext): PenInputHandler(inputContext) {}

MouseInputHandler::~MouseInputHandler() = default;

auto MouseInputHandler::handleImpl(InputEvent const& event) -> bool {
    // Only handle events when there is no active gesture
    GtkXournal* xournal = inputContext->getXournal();

    // Determine the pressed states of devices and associate them to the current event
    setPressedState(event);

    /*
     * Trigger start action
     */
    // Trigger start of action when pen/mouse is pressed
    if (event.type == BUTTON_PRESS_EVENT) {
        if (pressedButton == BUTTON_NONE || !inputRunning) {
            pressedButton = event.button;
            this->actionStart(event);
        } else if (event.button == pressedButton) {
            g_warning("MouseInputHandler: Double BUTTON_PRESS_EVENT on button %u", event.button);
        }
        return true;
    }

    if (event.type == BUTTON_2_PRESS_EVENT || event.type == BUTTON_3_PRESS_EVENT) {
        this->actionPerform(event);
        return true;
    }

    /*
     * Trigger motion actions
     */
    // Trigger motion action when pen/mouse is pressed and moved
    if (event.type == MOTION_EVENT)  // mouse or pen moved
    {
        XournalppCursor* cursor = xournal->view->getCursor();
        if (!event.isBacklog) {
            const bool moved =
                    std::abs(event.absolute.x - lastMotionX) > 0.5 || std::abs(event.absolute.y - lastMotionY) > 0.5;
            lastMotionX = event.absolute.x;
            lastMotionY = event.absolute.y;
            if (!moved && cursor->isInvisible() && pressedButton == BUTTON_NONE) {
                // GTK synthesizes a motion event at the same position after each redraw (e.g. every keystroke while
                // typing). It is not a real mouse move, so it must not bring back the pointer hidden by typing.
                return true;
            }
        } else {
            lastMotionX = event.absolute.x;
            lastMotionY = event.absolute.y;
        }
        this->actionMotion(event);
        if (!event.isBacklog) {
            cursor->setInvisible(false);
            cursor->updateCursor();
        }
    }

    // Notify if mouse enters/leaves widget
    if (event.type == ENTER_EVENT) {
        this->actionEnterWindow(event);
    }
    if (event.type == LEAVE_EVENT) {
        // this->inputContext->unblockDevice(InputContext::TOUCHSCREEN);
        // this->inputContext->getHandRecognition()->unblock();
        this->actionLeaveWindow(event);
    }

    // Trigger end of action if mouse button is released
    if (event.type == BUTTON_RELEASE_EVENT) {
        if (event.button == pressedButton) {
            pressedButton = BUTTON_NONE;
            this->actionEnd(event);
        }
        return true;
    }

    // A cancelled grab has no matching release to clear the button modifiers.
    if (event.type == GRAB_BROKEN_EVENT && this->deviceClassPressed) {
        InputEvent release = event;
        release.type = BUTTON_RELEASE_EVENT;
        release.button = pressedButton;
        setPressedState(release);
        pressedButton = BUTTON_NONE;
        this->actionEnd(event);
        return true;
    }

    return false;
}

void MouseInputHandler::setPressedState(InputEvent const& event) {
    if (!event.isBacklog) {
        XojPageView* currentPage = getPageAtCurrentPosition(event);
        this->inputContext->getXournal()->view->getCursor()->setInsidePage(currentPage != nullptr);
    }

    if (event.type == BUTTON_PRESS_EVENT)  // mouse button pressed or pen touching surface
    {
        this->deviceClassPressed = true;

        // GDK backend button numbering differs by platform for side buttons:
        // Linux backends commonly report 8/9, while Win32/macOS report 4/5.
        // See GTK backend sources in gdk/wayland, gdk/win32, and gdk/macos.
        switch (event.button) {
            case 2:
                this->modifier2 = true;
                break;
            case 3:
                this->modifier3 = true;
                break;
#if defined(_WIN32) || defined(__APPLE__)
            case 4:
                this->modifier4 = true;
                break;
            case 5:
                this->modifier5 = true;
                break;
#else
            case 8:
                this->modifier4 = true;
                break;
            case 9:
                this->modifier5 = true;
                break;
#endif
            default:
                break;
        }
    }
    if (event.type == BUTTON_RELEASE_EVENT)  // mouse button released or pen not touching surface anymore
    {
        this->deviceClassPressed = false;

        switch (event.button) {
            case 2:
                this->modifier2 = false;
                break;
            case 3:
                this->modifier3 = false;
                break;
#if defined(_WIN32) || defined(__APPLE__)
            case 4:
                this->modifier4 = false;
                break;
            case 5:
                this->modifier5 = false;
                break;
#else
            case 8:
                this->modifier4 = false;
                break;
            case 9:
                this->modifier5 = false;
                break;
#endif
            default:
                break;
        }
    }
}

auto MouseInputHandler::changeTool(InputEvent const& event) -> bool {
    Settings* settings = this->inputContext->getSettings();
    ToolHandler* toolHandler = this->inputContext->getToolHandler();
    bool isClickOnSelection = this->inputContext->getXournal()->selection;
    bool toolChanged = false;

    if (!isClickOnSelection) {
        if (modifier2) {
            toolChanged = InputUtils::applyButton(toolHandler, settings, Button::BUTTON_MOUSE_MIDDLE);
        } else if (modifier3) {
            toolChanged = InputUtils::applyButton(toolHandler, settings, Button::BUTTON_MOUSE_RIGHT);
        } else if (modifier4) {
            toolChanged = InputUtils::applyButton(toolHandler, settings, Button::BUTTON_MOUSE_4);
        } else if (modifier5) {
            toolChanged = InputUtils::applyButton(toolHandler, settings, Button::BUTTON_MOUSE_5);
        } else {
            toolChanged = InputUtils::applyButton(toolHandler, settings, Button::BUTTON_MOUSE_LEFT);
        }
    } else {
        toolChanged = toolHandler->pointActiveToolToToolbarTool();
    }

    if (toolChanged) {
        ToolType toolType = toolHandler->getToolType();
        if (toolType == TOOL_TEXT) {
            toolHandler->selectTool(toolType);
        }
        toolHandler->fireToolChanged();
    }

    return true;
}

void MouseInputHandler::onBlock() {
    this->pressedButton = BUTTON_NONE;
    this->cancelActiveInput();
}
