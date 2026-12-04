#ifndef FRAMECOMP_H
#define FRAMECOMP_H
#include <turbojpeg.h>
#include <vector>
#include <cstdint>


struct CompressedFrame {
    std::vector<unsigned char> data;
    int width;
    int height;
    int pixel_format;  // Store original format for decompression
};

std::vector<uint8_t> decompress_frame(const CompressedFrame& compressed);

CompressedFrame compress_frame(const unsigned char* raw_data, 
                               int width, 
                               int height, 
                               int pixel_format,  // TJPF_RGB, TJPF_BGR, TJPF_RGBA, TJPF_BGRA
                               int quality = 90);


#endif // FRAMECOMP_H