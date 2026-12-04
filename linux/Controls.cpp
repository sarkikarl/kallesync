#include "Controls.h"

// Lazy-initialized tracker — only created when first needed (after DISPLAY is set)
static MouseTracker* g_tracker = nullptr;

static MouseTracker& getTracker() {
    if (!g_tracker) {
        g_tracker = new MouseTracker();
        if (!g_tracker->init()) {
            std::cerr << "Controls: Failed to initialize MouseTracker" << std::endl;
        }
    }
    return *g_tracker;
}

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

// Move the mouse cursor to ABSOLUTE position using relative movement
void moveMouse(int x, int y) {
    auto pos = getTracker().getMousePosition();
    std::cout << "Current pos: " << pos.first << ", " << pos.second << std::endl;
    std::cout << "Target pos: " << x << ", " << y << std::endl;
    getInputDevice()->setMousePosition(x, y, getTracker());
}


// Scroll the mouse wheel
void scrollWheel(int16_t scrollAmount) {
    getInputDevice()->scrollWheel(scrollAmount);
}

std::string getClipboardText()
{
    Display *display = XOpenDisplay(nullptr);
    if (!display) throw std::runtime_error("Failed to open X display");

    Window window = XCreateSimpleWindow(display, DefaultRootWindow(display), 0, 0, 1, 1, 0, 0, 0);
    Atom clipboard = XInternAtom(display, "CLIPBOARD", False);
    Atom targets = XInternAtom(display, "TARGETS", False);
    Atom utf8 = XInternAtom(display, "UTF8_STRING", False);
    Atom type;
    int format;
    unsigned long len, bytesLeft;
    unsigned char *data = nullptr;

    XConvertSelection(display, clipboard, utf8, clipboard, window, CurrentTime);
    XEvent event;
    XFlush(display);
    XNextEvent(display, &event);

    if (event.type == SelectionNotify && event.xselection.selection == clipboard) {
        XGetWindowProperty(display, window, clipboard, 0, 1000000, False, AnyPropertyType,
                           &type, &format, &len, &bytesLeft, &data);
        std::string result(reinterpret_cast<char*>(data), len);
        XFree(data);
        XCloseDisplay(display);
        return result;
    }

    XCloseDisplay(display);
    return "";
}

CursorInfo getPointerInfo(){
    return getTracker().getCursorInfo();
}