#pragma once
#include <cstdint>

void StartKbmHook();
void StopKbmHook();

// Wheel delta accumulated since the last call (WHEEL_DELTA units), reset to 0. Telemetry only.
int16_t TakeWheelDelta();
