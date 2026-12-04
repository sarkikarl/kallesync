#pragma once
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/extensions/Xfixes.h>
#include <iostream>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <sys/time.h>
#include <vector>
#include <string>
#include <cstdint>
#include "protocol.h"

class MouseTracker {
private:
    Display* display;
    Window root;
    bool valid;

public:
    MouseTracker() : display(nullptr), root(0), valid(false) {}

    bool init() {
        if (valid) return true;
        display = XOpenDisplay(nullptr);
        if (!display) {
            std::cerr << "MouseTracker: Cannot open display (DISPLAY not set?)" << std::endl;
            return false;
        }
        root = DefaultRootWindow(display);
        valid = true;
        return true;
    }
    
    ~MouseTracker() {
        if (display) {
            XCloseDisplay(display);
        }
    }
    
    bool isValid() const { return valid; }

    std::pair<int, int> getMousePosition() {
        if (!valid) return std::make_pair(-1, -1);
        Window root_return, child_return;
        int root_x, root_y, win_x, win_y;
        unsigned int mask_return;

        Bool result = XQueryPointer(display, root, &root_return, &child_return,
                                   &root_x, &root_y, &win_x, &win_y, &mask_return);

        if (result) {
            return std::make_pair(root_x, root_y);
        }
        return std::make_pair(-1, -1);
    }

    CursorInfo getCursorInfo() {
        CursorInfo info = {};
        if (!valid) return info;
        XFixesCursorImage* cursor = XFixesGetCursorImage(display);
        if (cursor) {
            info.serial = cursor->cursor_serial;
            info.width = cursor->width;
            info.height = cursor->height;
            info.xhot = cursor->xhot;
            info.yhot = cursor->yhot;
            memcpy(info.pixels, cursor->pixels, cursor->width * cursor->height);
            XFree(cursor);
        }
        return info;
    }
};

// Simple single device approach - like your original but fixed
class InputDevice {
private:
    int fd;

public:
    InputDevice() {
        fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
        if (fd < 0) {
            std::cerr << "Failed to open /dev/uinput" << std::endl;
            return;
        }

        // Enable events
        ioctl(fd, UI_SET_EVBIT, EV_KEY);
        ioctl(fd, UI_SET_EVBIT, EV_REL);
        ioctl(fd, UI_SET_EVBIT, EV_SYN);
        
        // Enable relative mouse movement
        ioctl(fd, UI_SET_RELBIT, REL_X);
        ioctl(fd, UI_SET_RELBIT, REL_Y);
        ioctl(fd, UI_SET_RELBIT, REL_WHEEL);
        
        // Enable mouse buttons
        ioctl(fd, UI_SET_KEYBIT, BTN_LEFT);
        ioctl(fd, UI_SET_KEYBIT, BTN_RIGHT);
        ioctl(fd, UI_SET_KEYBIT, BTN_MIDDLE);
        
        // Enable all keyboard keys
        for (int i = 0; i < KEY_MAX; i++) {
            ioctl(fd, UI_SET_KEYBIT, i);
        }

        // Set up device
        struct uinput_setup usetup;
        memset(&usetup, 0, sizeof(usetup));
        usetup.id.bustype = BUS_USB;
        usetup.id.vendor = 0x1234;
        usetup.id.product = 0x5678;
        strcpy(usetup.name, "Virtual Input Device Fixed");

        if (ioctl(fd, UI_DEV_SETUP, &usetup) < 0) {
            std::cerr << "Failed to setup device" << std::endl;
            close(fd);
            fd = -1;
            return;
        }
        
        if (ioctl(fd, UI_DEV_CREATE) < 0) {
            std::cerr << "Failed to create device" << std::endl;
            close(fd);
            fd = -1;
            return;
        }

        std::cout << "Virtual input device created successfully" << std::endl;
        sleep(1);
    }

    ~InputDevice() {
        if (fd >= 0) {
            ioctl(fd, UI_DEV_DESTROY);
            close(fd);
        }
    }

    void sendKey(int keyCode, bool isDown) {
        if (fd < 0) return;
        
        struct input_event ev;
        memset(&ev, 0, sizeof(ev));
        gettimeofday(&ev.time, NULL);
        ev.type = EV_KEY;
        ev.code = keyCode;
        ev.value = isDown ? 1 : 0;
        write(fd, &ev, sizeof(ev));
        
        // Sync
        memset(&ev, 0, sizeof(ev));
        gettimeofday(&ev.time, NULL);
        ev.type = EV_SYN;
        ev.code = SYN_REPORT;
        ev.value = 0;
        write(fd, &ev, sizeof(ev));
    }
    
    void sendMouseButton(int button, bool isDown) {
        if (fd < 0) return;
        
        struct input_event ev;
        memset(&ev, 0, sizeof(ev));
        gettimeofday(&ev.time, NULL);
        ev.type = EV_KEY;
        
        switch (button) {
            case 1: ev.code = BTN_LEFT; break;
            case 2: ev.code = BTN_MIDDLE; break;
            case 3: ev.code = BTN_RIGHT; break;
            default: return;
        }
        
        ev.value = isDown ? 1 : 0;
        write(fd, &ev, sizeof(ev));
        
        // Sync
        memset(&ev, 0, sizeof(ev));
        gettimeofday(&ev.time, NULL);
        ev.type = EV_SYN;
        ev.code = SYN_REPORT;
        ev.value = 0;
        write(fd, &ev, sizeof(ev));
    }
    
    void moveMouseRelative(int deltaX, int deltaY) {
        if (fd < 0) return;
        
        struct input_event ev;
        
        // X movement
        memset(&ev, 0, sizeof(ev));
        gettimeofday(&ev.time, NULL);
        ev.type = EV_REL;
        ev.code = REL_X;
        ev.value = deltaX;
        write(fd, &ev, sizeof(ev));
        
        // Y movement
        memset(&ev, 0, sizeof(ev));
        gettimeofday(&ev.time, NULL);
        ev.type = EV_REL;
        ev.code = REL_Y;
        ev.value = deltaY;
        write(fd, &ev, sizeof(ev));
        
        // Sync
        memset(&ev, 0, sizeof(ev));
        gettimeofday(&ev.time, NULL);
        ev.type = EV_SYN;
        ev.code = SYN_REPORT;
        ev.value = 0;
        write(fd, &ev, sizeof(ev));
    }
    
    // Achieve absolute positioning using relative movement
    void setMousePosition(int targetX, int targetY, MouseTracker& tracker) {
        auto currentPos = tracker.getMousePosition();
        if (currentPos.first == -1 || currentPos.second == -1) {
            std::cerr << "Could not get current mouse position" << std::endl;
            return;
        }
        
        int deltaX = targetX - currentPos.first;
        int deltaY = targetY - currentPos.second;
        
        moveMouseRelative(deltaX, deltaY);
    }
    
    // Scroll wheel function
    void scrollWheel(int16_t scrollAmount) {
        if (fd < 0) return;
        
        struct input_event ev;
        memset(&ev, 0, sizeof(ev));
        gettimeofday(&ev.time, NULL);
        ev.type = EV_REL;
        ev.code = REL_WHEEL;
        ev.value = scrollAmount;  // Positive values scroll up, negative scroll down
        write(fd, &ev, sizeof(ev));
        
        // Sync
        memset(&ev, 0, sizeof(ev));
        gettimeofday(&ev.time, NULL);
        ev.type = EV_SYN;
        ev.code = SYN_REPORT;
        ev.value = 0;
        write(fd, &ev, sizeof(ev));
    }
};

// Alternative approach - back to your original style but working
InputDevice* getInputDevice();
void sendMouseButtons(int button, bool isDown);
void moveMouse(int x, int y);  // This will use relative movement to achieve absolute positioning
void sendKeys(int keyCode, bool isDown);
void scrollWheel(int16_t scrollAmount);  // New function for scrolling
std::string getClipboardText();
CursorInfo getPointerInfo();