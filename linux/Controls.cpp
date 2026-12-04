#include "Controls.h"

// Global instance to avoid recreating it
InputDevice* getInputDevice() {
    static InputDevice* device = nullptr;
    if (!device) {
        device = new InputDevice();
    }
    return device;
}

// Send any keyboard key
void sendKeys(int keyCode, bool isDown) {
    getInputDevice()->sendKey(keyCode, isDown);
}

// Send a mouse button click
void sendMouseButtons(int button, bool isDown) {
    getInputDevice()->sendMouseButton(button, isDown);
}

// Move the mouse cursor to an ABSOLUTE position (Windows' 1920x1080 space, see Controls.h)
void moveMouse(int x, int y) {
    getInputDevice()->moveMouseAbsolute(x, y);
}

// Scroll the mouse wheel
void scrollWheel(int16_t scrollAmount) {
    getInputDevice()->scrollWheel(scrollAmount);
}
