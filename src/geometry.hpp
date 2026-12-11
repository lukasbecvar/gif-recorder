#pragma once

#include <algorithm>
#include <cmath>

struct Point
{
    double x = 0, y = 0;
};

struct Rect
{
    int x = 0, y = 0, w = 0, h = 0;

    int right() const { return x + w; }
    int bottom() const { return y + h; }
    bool empty() const { return w <= 0 || h <= 0; }

    bool contains(double px, double py) const { return px >= x && py >= y && px < x + w && py < y + h; }
    Rect inflated(int d) const { return {x - d, y - d, w + 2 * d, h + 2 * d}; }

    Rect intersect(const Rect &o) const
    {
        int nx = std::max(x, o.x), ny = std::max(y, o.y);
        int nr = std::min(right(), o.right()), nb = std::min(bottom(), o.bottom());
        if (nr <= nx || nb <= ny)
        {
            return {};
        }
        return {nx, ny, nr - nx, nb - ny};
    }
    Rect united(const Rect &o) const
    {
        if (empty())
        {
            return o;
        }
        if (o.empty())
        {
            return *this;
        }
        int nx = std::min(x, o.x), ny = std::min(y, o.y);
        return {nx, ny, std::max(right(), o.right()) - nx, std::max(bottom(), o.bottom()) - ny};
    }
    bool operator==(const Rect &) const = default;
};

struct RectF
{
    double x = 0, y = 0, w = 0, h = 0;
    RectF() = default;
    RectF(double x_, double y_, double w_, double h_): x(x_), y(y_), w(w_), h(h_) {}
    RectF(const Rect &r): x(r.x), y(r.y), w(r.w), h(r.h) {}
    bool contains(double px, double py) const { return px >= x && py >= y && px < x + w && py < y + h; }
    double cx() const { return x + w / 2; }
    double cy() const { return y + h / 2; }
    Rect to_rect() const
    {
        int x0 = int(std::floor(x)), y0 = int(std::floor(y));
        return {x0, y0, int(std::ceil(x + w)) - x0, int(std::ceil(y + h)) - y0};
    }
};
