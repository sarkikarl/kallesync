#include "frameComp.h"

// Compress raw frame to JPEG
CompressedFrame compress_frame(const unsigned char* raw_data, 
                               int width, 
                               int height, 
                               int pixel_format,  // TJPF_RGB, TJPF_BGR, TJPF_RGBA, TJPF_BGRA
                               int quality) {
    CompressedFrame result;
    result.width = width;
    result.height = height;
    result.pixel_format = pixel_format;
    
    tjhandle compressor = tjInitCompress();
    if (!compressor) {
        // Handle error
        return result;
    }
    
    unsigned char* jpeg_buf = nullptr;
    unsigned long jpeg_size = 0;
    
    int ret = tjCompress2(compressor,
                         raw_data,  // Use .data() to get pointer from vector
                         width,
                         0,  // pitch (0 = auto calculate)
                         height,
                         pixel_format,
                         &jpeg_buf,
                         &jpeg_size,
                         TJSAMP_420,  // Chroma subsampling for better compression
                         quality,
                         TJFLAG_FASTDCT);  // Fast DCT for speed
    
    if (ret == 0) {
        result.data.assign(jpeg_buf, jpeg_buf + jpeg_size);
    }
    
    tjFree(jpeg_buf);
    tjDestroy(compressor);
    
    return result;
}

// Decompress JPEG back to raw frame
std::vector<uint8_t> decompress_frame(const CompressedFrame& compressed) {
    std::vector<unsigned char> raw_data;
    
    tjhandle decompressor = tjInitDecompress();
    if (!decompressor) {
        return raw_data;
    }
    
    // Calculate output size
    int bytes_per_pixel = tjPixelSize[compressed.pixel_format];
    int raw_size = compressed.width * compressed.height * bytes_per_pixel;
    raw_data.resize(raw_size);
    
    int ret = tjDecompress2(decompressor,
                           compressed.data.data(),
                           compressed.data.size(),
                           raw_data.data(),
                           compressed.width,
                           0,  // pitch
                           compressed.height,
                           compressed.pixel_format,
                           TJFLAG_FASTDCT);
    
    tjDestroy(decompressor);
    
    if (ret != 0) {
        raw_data.clear();  // Clear on error
    }
    
    return raw_data;
}