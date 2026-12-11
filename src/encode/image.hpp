#pragma once

#include <cstdint>
#include <vector>

// a tightly packed BGRA8888 image (stride == width * 4)
struct Image
{
    int width = 0, height = 0;
    std::vector<uint8_t> data;
    int64_t timestamp_ms = 0; // relative to the start of the recording

    bool empty() const { return width <= 0 || height <= 0; }
    size_t bytes() const { return data.size(); }
    void resize(int w, int h)
    {
        width = w;
        height = h;
        data.resize(size_t(w) * h * 4);
    }
};

// area-averaging downscale; returns a copy if the size already matches
Image downscale(const Image &src, int dst_w, int dst_h);

// draws an ARGB (non-premultiplied) cursor image onto a BGRA frame
void blend_argb(Image &dst, const uint32_t *argb, int w, int h, int x, int y);
