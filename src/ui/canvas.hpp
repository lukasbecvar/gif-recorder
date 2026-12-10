#pragma once

#include "geometry.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

class UiFont;

struct Color
{
    uint8_t r = 0, g = 0, b = 0, a = 255;

    static constexpr Color rgb(uint32_t hex, uint8_t alpha = 255) { return {(uint8_t)(hex >> 16), (uint8_t)(hex >> 8), (uint8_t)hex, alpha}; }
    constexpr Color alpha(double f) const { return {r, g, b, (uint8_t)(a * f)}; }
    static Color mix(Color a, Color b, double t);
};

enum class Align { Left, Center, Right };

// software renderer drawing into a premultiplied ARGB32 buffer;
// every public coordinate is in *logical* pixels; `scale` maps them to the
// physical buffer, so the UI stays crisp with HiDPI / fractional scaling
class Canvas
{
    public:
        Canvas(uint32_t *pixels, int width, int height, int stride_px, double scale);

        double scale() const { return scale_; }
        int width() const { return width_; }
        int height() const { return height_; }

        void set_clip(const Rect &logical);
        void reset_clip();

        void clear(const Rect &logical); // sets pixels fully transparent
        void fill_rect(const RectF &r, Color c);
        void fill_rounded(const RectF &r, double radius, Color c);
        void fill_rounded(const RectF &r, double tl, double tr, double br, double bl, Color c);
        void stroke_rounded(const RectF &r, double radius, double width, Color c);
        void fill_circle(double cx, double cy, double radius, Color c);
        void stroke_circle(double cx, double cy, double radius, double width, Color c);
        void line(double x0, double y0, double x1, double y1, double width, Color c);
        void fill_triangle(Point a, Point b, Point c, Color col);

        // draws text with its vertical centre at `cy`; returns the advance (logical)
        double text(UiFont &font, double size, double x, double cy, std::string_view s, Color c, Align align = Align::Left);
        static double measure(UiFont &font, double size, std::string_view s);

    private:
        template <class Sdf> void raster(double x0, double y0, double x1, double y1, Color c, Sdf &&sdf);
        void blend(uint32_t *dst, Color c, double coverage);

        uint32_t *px_;
        int width_, height_, stride_;
        double scale_;
        Rect clip_; // physical
};
