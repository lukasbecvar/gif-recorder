#include "ui/canvas.hpp"
#include "ui/font.hpp"

#include <cmath>
#include <cstring>

Color Color::mix(Color a, Color b, double t)
{
    auto l = [t](uint8_t x, uint8_t y)
    {
        return (uint8_t)std::lround(x + (y - x) * t);
    };
    return {l(a.r, b.r), l(a.g, b.g), l(a.b, b.b), l(a.a, b.a)};
}

Canvas::Canvas(uint32_t *pixels, int width, int height, int stride_px, double scale): px_(pixels), width_(width), height_(height), stride_(stride_px), scale_(scale), clip_{0, 0, width, height} {}

void Canvas::set_clip(const Rect &r)
{
    Rect phys = RectF(r.x * scale_, r.y * scale_, r.w * scale_, r.h * scale_).to_rect();
    clip_ = phys.intersect({0, 0, width_, height_});
}

void Canvas::reset_clip()
{
    clip_ = {0, 0, width_, height_};
}

inline void Canvas::blend(uint32_t *dst, Color c, double coverage)
{
    uint32_t a = (uint32_t)std::lround(c.a * coverage);
    if (a == 0)
    {
        return;
    }
    // premultiply source
    uint32_t sr = (c.r * a + 127) / 255, sg = (c.g * a + 127) / 255, sb = (c.b * a + 127) / 255;
    if (a == 255)
    {
        *dst = 0xFF000000u | (sr << 16) | (sg << 8) | sb;
        return;
    }
    uint32_t d = *dst, inv = 255 - a;
    uint32_t da = d >> 24, dr = (d >> 16) & 0xFF, dg = (d >> 8) & 0xFF, db = d & 0xFF;
    da = a + (da * inv + 127) / 255;
    dr = sr + (dr * inv + 127) / 255;
    dg = sg + (dg * inv + 127) / 255;
    db = sb + (db * inv + 127) / 255;
    *dst = (da << 24) | (dr << 16) | (dg << 8) | db;
}

// rasterises a shape given by a signed distance function in physical pixels.
// (x0,y0)-(x1,y1) is the physical bounding box
template <class Sdf> void Canvas::raster(double x0, double y0, double x1, double y1, Color c, Sdf &&sdf)
{
    int ix0 = std::max(clip_.x, (int)std::floor(x0) - 1);
    int iy0 = std::max(clip_.y, (int)std::floor(y0) - 1);
    int ix1 = std::min(clip_.right(), (int)std::ceil(x1) + 1);
    int iy1 = std::min(clip_.bottom(), (int)std::ceil(y1) + 1);
    for (int y = iy0; y < iy1; y++)
    {
        uint32_t *row = px_ + (size_t)y * stride_;
        double py = y + 0.5;
        for (int x = ix0; x < ix1; x++)
        {
            double d = sdf(x + 0.5, py);
            double cov = 0.5 - d;
            if (cov <= 0)
            {
                continue;
            }
            if (cov > 1)
            {
                cov = 1;
            }
            blend(row + x, c, cov);
        }
    }
}

void Canvas::clear(const Rect &r)
{
    Rect phys = RectF(r.x * scale_, r.y * scale_, r.w * scale_, r.h * scale_).to_rect().intersect(clip_);
    if (phys.empty())
    {
        return;
    }
    for (int y = phys.y; y < phys.bottom(); y++)
        memset(px_ + (size_t)y * stride_ + phys.x, 0, (size_t)phys.w * 4);
}

void Canvas::fill_rect(const RectF &r, Color c)
{
    double x0 = r.x * scale_, y0 = r.y * scale_, x1 = (r.x + r.w) * scale_, y1 = (r.y + r.h) * scale_;
    raster(x0, y0, x1, y1, c, [=](double px, double py)
    {
        double dx = std::max(x0 - px, px - x1);
        double dy = std::max(y0 - py, py - y1);
        return std::max(dx, dy);
    });
}

static inline double rounded_box_sdf(double px, double py, double cx, double cy, double hw, double hh, double tl, double tr, double br, double bl)
{
    double rx = px - cx, ry = py - cy;
    double r = rx > 0 ? (ry > 0 ? br : tr) : (ry > 0 ? bl : tl);
    double qx = std::fabs(rx) - hw + r, qy = std::fabs(ry) - hh + r;
    double ox = std::max(qx, 0.0), oy = std::max(qy, 0.0);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0) - r;
}

void Canvas::fill_rounded(const RectF &r, double radius, Color c)
{
    fill_rounded(r, radius, radius, radius, radius, c);
}

void Canvas::fill_rounded(const RectF &r, double tl, double tr, double br, double bl, Color c)
{
    double s = scale_;
    double cx = r.cx() * s, cy = r.cy() * s, hw = r.w * s / 2, hh = r.h * s / 2;
    double lim = std::min(hw, hh);
    tl = std::min(tl * s, lim);
    tr = std::min(tr * s, lim);
    br = std::min(br * s, lim);
    bl = std::min(bl * s, lim);
    raster(cx - hw, cy - hh, cx + hw, cy + hh, c, [=](double px, double py) { return rounded_box_sdf(px, py, cx, cy, hw, hh, tl, tr, br, bl); });
}

void Canvas::stroke_rounded(const RectF &r, double radius, double width, Color c)
{
    double s = scale_;
    double w = width * s;
    // centre line of the stroke lies `width/2` inside the rectangle
    double cx = r.cx() * s, cy = r.cy() * s;
    double hw = r.w * s / 2 - w / 2, hh = r.h * s / 2 - w / 2;
    double rr = std::max(0.0, std::min(radius * s - w / 2, std::min(hw, hh)));
    raster(cx - hw - w, cy - hh - w, cx + hw + w, cy + hh + w, c, [=](double px, double py) { return std::fabs(rounded_box_sdf(px, py, cx, cy, hw, hh, rr, rr, rr, rr)) - w / 2; });
}

void Canvas::fill_circle(double cx, double cy, double radius, Color c)
{
    double s = scale_;
    cx *= s;
    cy *= s;
    double r = radius * s;
    raster(cx - r, cy - r, cx + r, cy + r, c, [=](double px, double py) { return std::hypot(px - cx, py - cy) - r; });
}

void Canvas::stroke_circle(double cx, double cy, double radius, double width, Color c)
{
    double s = scale_;
    cx *= s;
    cy *= s;
    double r = radius * s, w = width * s;
    raster(cx - r - w, cy - r - w, cx + r + w, cy + r + w, c, [=](double px, double py) { return std::fabs(std::hypot(px - cx, py - cy) - r) - w / 2; });
}

void Canvas::line(double x0, double y0, double x1, double y1, double width, Color c)
{
    double s = scale_;
    x0 *= s;
    y0 *= s;
    x1 *= s;
    y1 *= s;
    double hw = width * s / 2;
    double dx = x1 - x0, dy = y1 - y0;
    double len2 = dx * dx + dy * dy;
    raster(std::min(x0, x1) - hw, std::min(y0, y1) - hw, std::max(x0, x1) + hw, std::max(y0, y1) + hw, c, [=](double px, double py)
    {
        double t = len2 > 0 ? ((px - x0) * dx + (py - y0) * dy) / len2 : 0;
        t = std::clamp(t, 0.0, 1.0);
        return std::hypot(px - (x0 + t * dx), py - (y0 + t * dy)) - hw;
    });
}

void Canvas::fill_triangle(Point a, Point b, Point c, Color col)
{
    double s = scale_;
    a = {a.x * s, a.y * s};
    b = {b.x * s, b.y * s};
    c = {c.x * s, c.y * s};
    // signed distance approximated by the max of the three edge distances
    auto edge = [](Point p, Point q, double x, double y)
    {
        double ex = q.x - p.x, ey = q.y - p.y;
        double len = std::hypot(ex, ey);
        return ((x - p.x) * ey - (y - p.y) * ex) / (len > 0 ? len : 1);
    };
    double area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (area < 0)
    {
        std::swap(b, c);
    }
    raster(std::min({a.x, b.x, c.x}), std::min({a.y, b.y, c.y}), std::max({a.x, b.x, c.x}), std::max({a.y, b.y, c.y}), col, [=](double px, double py) { return std::max({edge(a, b, px, py), edge(b, c, px, py), edge(c, a, px, py)}); });
}

double Canvas::measure(UiFont &font, double size, std::string_view s)
{
    // measured at a fixed reference so logical widths don't depend on scale
    return font.measure(s, (float)size);
}

double Canvas::text(UiFont &font, double size, double x, double cy, std::string_view s, Color c, Align align)
{
    double s_ = scale_;
    float px = (float)(size * s_);
    double width_logical = measure(font, size, s);
    if (align == Align::Center)
    {
        x -= width_logical / 2;
    }
    else if (align == Align::Right)
    {
        x -= width_logical;
    }

    // vertical centre: centre of the box between ascent and descent
    double asc = font.ascent(px), desc = font.descent(px);
    double baseline = cy * s_ + (asc + desc) / 2;
    baseline = std::round(baseline);

    double pen = x * s_;
    uint32_t prev = 0;
    for (size_t i = 0; i < s.size();)
    {
        uint32_t cp = utf8_next(s, i);
        if (prev)
        {
            pen += font.kerning(prev, cp, px);
        }
        double fx = std::floor(pen);
        int sub = (int)std::floor((pen - fx) * 4) & 3;
        const UiFont::Glyph &g = font.glyph(cp, px, sub);
        int gx = (int)fx + g.xoff, gy = (int)baseline + g.yoff;
        for (int yy = 0; yy < g.h; yy++)
        {
            int dy = gy + yy;
            if (dy < clip_.y || dy >= clip_.bottom())
            {
                continue;
            }
            uint32_t *row = px_ + (size_t)dy * stride_;
            const uint8_t *src = g.bitmap.data() + (size_t)yy * g.w;
            for (int xx = 0; xx < g.w; xx++)
            {
                int dx = gx + xx;
                if (dx < clip_.x || dx >= clip_.right() || !src[xx])
                {
                    continue;
                }
                blend(row + dx, c, src[xx] / 255.0);
            }
        }
        pen += g.advance;
        prev = cp;
    }
    return width_logical;
}
