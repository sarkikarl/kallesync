#pragma once
#include <iostream>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <string>
#include <cstdint>
#include "protocol.h"

// Coordinate space of the mouse positions Windows sends: windows/kbm.cpp scales the cursor
// position inside the viewport to the linWidth x linHeight this side sent in the handshake.
// The pointer device must use that same range (see initInputDevice). The compositor stretches
// the range over the real screen; the size only sets the precision.

// Keyboard and mouse input through /dev/uinput. No X11: works under Xorg and Wayland alike.
//
// Two virtual devices:
//  - a keyboard (key codes 1-255; Windows already sends Linux KEY_ codes)
//  - an absolute pointer, like a virtual machine's USB tablet: X/Y position, 5 buttons, wheel.
// They are separate because a single device with every key code plus absolute axes looks like a
// drawing tablet or touchscreen to udev/libinput (the key codes include BTN_TOOL_PEN and
// BTN_TOUCH), and its pointer would not move.
class InputDevice {
private:
    int kbd;  // keyboard device fd, -1 if unavailable
    int ptr;  // pointer device fd, -1 if unavailable
    int width, height;  // absolute pointer range, = the size Windows scales to

    static input_event event(uint16_t type, uint16_t code, int32_t value) {
        input_event ev;
        memset(&ev, 0, sizeof(ev));  // the kernel stamps the time itself
        ev.type  = type;
        ev.code  = code;
        ev.value = value;
        return ev;
    }

    // Writes the events plus SYN_REPORT in one go, so they arrive as one input frame.
    static void emit(int fd, const input_event* evs, size_t count) {
        if (fd < 0) return;
        input_event buf[4];
        memcpy(buf, evs, count * sizeof(input_event));
        buf[count] = event(EV_SYN, SYN_REPORT, 0);
        ssize_t written = write(fd, buf, (count + 1) * sizeof(input_event));
        (void)written;
    }

    // Registers the device described by the UI_SET_* calls already made on fd. Closes fd and
    // sets it to -1 on failure.
    static void create(int& fd, const char* name, uint16_t product) {
        if (fd < 0) return;
        struct uinput_setup usetup;
        memset(&usetup, 0, sizeof(usetup));
        usetup.id.bustype = BUS_USB;
        usetup.id.vendor  = 0x1234;
        usetup.id.product = product;
        strncpy(usetup.name, name, UINPUT_MAX_NAME_SIZE - 1);

        if (ioctl(fd, UI_DEV_SETUP, &usetup) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) {
            std::cerr << "Failed to create " << name << " (uinput)" << std::endl;
            close(fd);
            fd = -1;
        }
    }

public:
    InputDevice(int pointerWidth, int pointerHeight)
        : width(pointerWidth > 0 ? pointerWidth : 1920),
          height(pointerHeight > 0 ? pointerHeight : 1080) {
        kbd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
        ptr = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
        if (kbd < 0 || ptr < 0) {
            std::cerr << "Failed to open /dev/uinput" << std::endl;
        }

        // Keyboard: keyboard keys only (codes 256 and up are mouse/joystick/tablet buttons)
        if (kbd >= 0) {
            ioctl(kbd, UI_SET_EVBIT, EV_KEY);
            ioctl(kbd, UI_SET_EVBIT, EV_SYN);
            for (int code = KEY_ESC; code <= 255; code++) {
                ioctl(kbd, UI_SET_KEYBIT, code);
            }
            create(kbd, "KalleSync Keyboard", 0x5678);
        }

        // Pointer: absolute X/Y in Windows' coordinate space, 5 buttons, scroll wheel
        if (ptr >= 0) {
            ioctl(ptr, UI_SET_EVBIT, EV_KEY);
            ioctl(ptr, UI_SET_EVBIT, EV_REL);
            ioctl(ptr, UI_SET_EVBIT, EV_ABS);
            ioctl(ptr, UI_SET_EVBIT, EV_SYN);

            ioctl(ptr, UI_SET_KEYBIT, BTN_LEFT);
            ioctl(ptr, UI_SET_KEYBIT, BTN_RIGHT);
            ioctl(ptr, UI_SET_KEYBIT, BTN_MIDDLE);
            ioctl(ptr, UI_SET_KEYBIT, BTN_SIDE);   // back
            ioctl(ptr, UI_SET_KEYBIT, BTN_EXTRA);  // forward

            ioctl(ptr, UI_SET_RELBIT, REL_WHEEL);

            ioctl(ptr, UI_SET_ABSBIT, ABS_X);
            ioctl(ptr, UI_SET_ABSBIT, ABS_Y);
            struct uinput_abs_setup abs;
            memset(&abs, 0, sizeof(abs));
            abs.code = ABS_X;
            abs.absinfo.minimum = 0;
            abs.absinfo.maximum = width - 1;
            ioctl(ptr, UI_ABS_SETUP, &abs);
            abs.code = ABS_Y;
            abs.absinfo.maximum = height - 1;
            ioctl(ptr, UI_ABS_SETUP, &abs);

            create(ptr, "KalleSync Pointer", 0x5679);
        }

        if (kbd >= 0 && ptr >= 0) {
            std::cout << "Virtual keyboard and pointer created successfully" << std::endl;
        }
        sleep(1);  // give udev and the compositor time to pick the devices up
    }

    ~InputDevice() {
        for (int fd : {kbd, ptr}) {
            if (fd >= 0) {
                ioctl(fd, UI_DEV_DESTROY);
                close(fd);
            }
        }
    }

    // keyCode: a Linux KEY_ code (Windows maps its key codes before sending)
    void sendKey(int keyCode, bool isDown) {
        if (keyCode < KEY_ESC || keyCode > 255) return;  // 0 is KEY_RESERVED
        input_event ev = event(EV_KEY, (uint16_t)keyCode, isDown ? 1 : 0);
        emit(kbd, &ev, 1);
    }

    // button: 1 left, 2 middle, 3 right, 4 back (Windows XBUTTON1), 5 forward (XBUTTON2)
    void sendMouseButton(int button, bool isDown) {
        uint16_t code;
        switch (button) {
            case 1: code = BTN_LEFT;   break;
            case 2: code = BTN_MIDDLE; break;
            case 3: code = BTN_RIGHT;  break;
            case 4: code = BTN_SIDE;   break;
            case 5: code = BTN_EXTRA;  break;
            default: return;
        }
        input_event ev = event(EV_KEY, code, isDown ? 1 : 0);
        emit(ptr, &ev, 1);
    }

    // Moves the pointer to (x, y) in the width x height space
    void moveMouseAbsolute(int x, int y) {
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        if (x > width - 1)  x = width - 1;
        if (y > height - 1) y = height - 1;
        input_event evs[2] = { event(EV_ABS, ABS_X, x), event(EV_ABS, ABS_Y, y) };
        emit(ptr, evs, 2);
    }

    // Scroll wheel: positive scrolls up, negative scrolls down (in notches)
    void scrollWheel(int16_t scrollAmount) {
        if (scrollAmount == 0) return;
        input_event ev = event(EV_REL, REL_WHEEL, scrollAmount);
        emit(ptr, &ev, 1);
    }
};

// Creates the virtual devices with the pointer range sent to Windows in the handshake.
// Call once before the telemetry loop; takes ~1s (waits for udev/compositor).
void initInputDevice(int pointerWidth, int pointerHeight);
InputDevice* getInputDevice();
void sendMouseButtons(int button, bool isDown);
void moveMouse(int x, int y);  // absolute position, in the handshake's linWidth x linHeight space
void sendKeys(int keyCode, bool isDown);
void scrollWheel(int16_t scrollAmount);
