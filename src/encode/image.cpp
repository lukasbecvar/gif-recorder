#include "encode/image.hpp"

#include <algorithm>
#include <cmath>

Image downscale(const Image &src, int dw, int dh)
{
    if (dw == src.width && dh == src.height)
    {
        return src;
    }
    Image dst;
    dst.resize(dw, dh);
    dst.timestamp_ms = src.timestamp_ms;

    const double fx = (double)src.width / dw, fy = (double)src.height / dh;
    std::vector<int> x0(dw), x1(dw);
    for (int x = 0; x < dw; x++)
    {
        x0[x] = std::min(src.width - 1, (int)std::floor(x * fx));
        x1[x] = std::max(x0[x] + 1, std::min(src.width, (int)std::ceil((x + 1) * fx)));
    }
    for (int y = 0; y < dh; y++)
    {
        int y0 = std::min(src.height - 1, (int)std::floor(y * fy));
        int y1 = std::max(y0 + 1, std::min(src.height, (int)std::ceil((y + 1) * fy)));
        uint8_t *out = dst.data.data() + (size_t)y * dw * 4;
        for (int x = 0; x < dw; x++)
        {
            uint32_t sb = 0, sg = 0, sr = 0, sa = 0, n = 0;
            for (int yy = y0; yy < y1; yy++)
            {
                const uint8_t *p = src.data.data() + ((size_t)yy * src.width + x0[x]) * 4;
                for (int xx = x0[x]; xx < x1[x]; xx++, p += 4)
                {
                    sb += p[0];
                    sg += p[1];
                    sr += p[2];
                    sa += p[3];
                    n++;
                }
            }
            out[x * 4 + 0] = (uint8_t)((sb + n / 2) / n);
            out[x * 4 + 1] = (uint8_t)((sg + n / 2) / n);
            out[x * 4 + 2] = (uint8_t)((sr + n / 2) / n);
            out[x * 4 + 3] = (uint8_t)((sa + n / 2) / n);
        }
    }
    return dst;
}

void blend_argb(Image &dst, const uint32_t *argb, int w, int h, int ox, int oy)
{
    for (int y = 0; y < h; y++)
    {
        int dy = oy + y;
        if (dy < 0 || dy >= dst.height)
        {
            continue;
        }
        for (int x = 0; x < w; x++)
        {
            int dx = ox + x;
            if (dx < 0 || dx >= dst.width)
            {
                continue;
            }
            uint32_t s = argb[(size_t)y * w + x];
            uint32_t a = s >> 24;
            if (!a)
            {
                continue;
            }
            uint8_t *d = dst.data.data() + ((size_t)dy * dst.width + dx) * 4;
            uint32_t r = (s >> 16) & 0xFF, g = (s >> 8) & 0xFF, b = s & 0xFF;
            // XFixes cursor images are premultiplied
            d[0] = (uint8_t)std::min<uint32_t>(255, b + d[0] * (255 - a) / 255);
            d[1] = (uint8_t)std::min<uint32_t>(255, g + d[1] * (255 - a) / 255);
            d[2] = (uint8_t)std::min<uint32_t>(255, r + d[2] * (255 - a) / 255);
            d[3] = 255;
        }
    }
}
