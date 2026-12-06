#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include "capture.h"
#include "kmscapture/kmscapture.h"

// Size of the monitor KalleSync captures, asked from kmscap. It is the same monitor capture()
// streams (captureOptions()), so Windows scales the mouse to the picture it shows. kmscap
// prefers monitors on a real GPU (the RTX 3070 here) over BMC VGA outputs such as mgag200,
// which a plain "first active CRTC on /dev/dri/card*" scan would pick first.
// false if kmscap can't be reached or that monitor is off.
inline bool getScreenSize(uint16_t& width, uint16_t& height)
{
    int w = 0, h = 0;
    std::string name;
    if (kmscapture::monitor_size(captureOptions(), w, h, &name) != kmscapture::Status::Ok) {
        printf("Screen size: %s\n", kmscapture::last_error().c_str());
        return false;
    }
    printf("Screen size: %s is %dx%d\n", name.c_str(), w, h);
    width  = (uint16_t)w;
    height = (uint16_t)h;
    return true;
}
