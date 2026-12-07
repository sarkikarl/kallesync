#pragma once

// The userside audio bridge (userside/audio.cpp, same path there) connects here.
inline constexpr const char* AUDIO_SOCK = "/var/lib/kallesync/audio.sock";

void audioCapture();
