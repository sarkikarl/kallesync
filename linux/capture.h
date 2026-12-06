#pragma once
#include <iostream>
#include <atomic>
#include "kmscapture/kmscapture.h"

// The kmscap stream capture() runs: socket, monitor, flags. getScreenSize (getres.hpp) asks
// kmscap about this same monitor, so Windows scales the mouse to the picture it is shown.
kmscapture::Options captureOptions();

void capture();