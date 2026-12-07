// Complete MainInterface.h for Linux - Pure Binary Data Support
#ifndef MAIN_INTERFACE_H
#define MAIN_INTERFACE_H

#include <string>
#include <vector>
#include <cstdint>
#pragma once
#include <atomic>

class ScreenCapture;


// Asks the program to stop, as SIGTERM does: sets g_running (main.h) to false.
void shutdownApplication();

#endif // MAIN_INTERFACE_H