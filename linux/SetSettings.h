#include <tuple>
#include "protocol.h"

std::tuple<uint16_t,uint16_t> getScreenResolution();

AudioInfo getAudioDeviceInfo(const std::string& device);

uint32_t getLocalIP();

