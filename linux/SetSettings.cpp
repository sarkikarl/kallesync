#include <string>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <cstring>
#include <X11/Xlib.h>
#include <utility>
#include <alsa/asoundlib.h>
#include <iostream>
#include <tuple>
#include "protocol.h"

std::tuple<uint16_t,uint16_t> getScreenResolution(){
    Display* display = XOpenDisplay(nullptr);
    
    if (display == nullptr) {
        return {0,0};  // Failed to open display
    }
    
    // Get the default screen
    int screen = DefaultScreen(display);
    
    // Get width and height
    uint16_t x = DisplayWidth(display, screen);
    uint16_t y = DisplayHeight(display, screen);
    
    // Close the display
    XCloseDisplay(display);
    
    return {x, y};
}

AudioInfo getAudioDeviceInfo(const std::string& device) {
    AudioInfo info = {0, 0, 0};
    snd_pcm_t *pcm_handle;
    snd_pcm_hw_params_t *params;
    
    // Open the PCM device in playback mode
    if (snd_pcm_open(&pcm_handle, device.c_str(), SND_PCM_STREAM_PLAYBACK, 0) < 0) {
        std::cerr << "Error opening PCM device: " << device << std::endl;
        return info;
    }
    
    // Allocate hardware parameters object
    snd_pcm_hw_params_alloca(&params);
    
    // Fill it with default values
    snd_pcm_hw_params_any(pcm_handle, params);
    
    // Get the current hardware parameters
    if (snd_pcm_hw_params_current(pcm_handle, params) < 0) {
        std::cerr << "Can't get current hardware parameters" << std::endl;
        snd_pcm_close(pcm_handle);
        return info;
    }
    
    // Get channels
    unsigned int channels;
    if (snd_pcm_hw_params_get_channels(params, &channels) == 0) {
        info.channels = channels;
    }
    
    // Get sample rate
    unsigned int rate;
    if (snd_pcm_hw_params_get_rate(params, &rate, 0) == 0) {
        info.sample_rate = rate;
    }
    
    // Get format (to determine bits per sample)
    snd_pcm_format_t format;
    if (snd_pcm_hw_params_get_format(params, &format) == 0) {
        // Convert format to bits per sample
        info.bits_per_sample = snd_pcm_format_width(format);
    }
    
    // Close the PCM device
    snd_pcm_close(pcm_handle);
    
    return info;
}

uint32_t getLocalIP() {
    struct ifaddrs *ifAddrStruct = nullptr;
    struct ifaddrs *ifa = nullptr;
    void *tmpAddrPtr = nullptr;
    char* localIP = "127.0.0.1";

    // Get the list of interface addresses
    if (getifaddrs(&ifAddrStruct) == -1) {
        return 0;  // Error getting interfaces
    }
    
    // Iterate through the list
    for (ifa = ifAddrStruct; ifa != nullptr; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr) {
            continue;
        }
        
        // Check for IPv4 addresses
        if (ifa->ifa_addr->sa_family == AF_INET) {
            // Get the address as a binary structure
            tmpAddrPtr = &((struct sockaddr_in *)ifa->ifa_addr)->sin_addr;
            char addressBuffer[INET_ADDRSTRLEN];
            
            // Convert the binary address to a string
            inet_ntop(AF_INET, tmpAddrPtr, addressBuffer, INET_ADDRSTRLEN);
            
            // Skip localhost (127.0.0.1)
            if (strcmp(addressBuffer, "127.0.0.1") != 0) {
                localIP = addressBuffer;
                break;  // Use the first non-localhost IPv4 address
            }
        }
    }
    
    // Free the linked list
    if (ifAddrStruct != nullptr) {
        freeifaddrs(ifAddrStruct);
    }
    

    return ipToInt(localIP);
}