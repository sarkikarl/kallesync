#include "Controls.h"

static InputDevice* s_device = nullptr;

void initInputDevice(int pointerWidth, int pointerHeight) {
    if (!s_device) {
        s_device = new InputDevice(pointerWidth, pointerHeight);
    }
}

// Falls back to 1920x1080 if initInputDevice was never called
InputDevice* getInputDevice() {
    if (!s_device) {
        s_device = new InputDevice(1920, 1080);
    }
    return s_device;
}

// Send any keyboard key
void sendKeys(int keyCode, bool isDown) {
    getInputDevice()->sendKey(keyCode, isDown);
}

// Send a mouse button click
void sendMouseButtons(int button, bool isDown) {
    getInputDevice()->sendMouseButton(button, isDown);
}

// Move the mouse cursor to an ABSOLUTE position (the handshake's screen size, see Controls.h)
void moveMouse(int x, int y) {
    getInputDevice()->moveMouseAbsolute(x, y);
}

// Scroll the mouse wheel
void scrollWheel(int16_t scrollAmount) {
    getInputDevice()->scrollWheel(scrollAmount);
}
