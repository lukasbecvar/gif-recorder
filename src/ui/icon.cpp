#include "ui/icon.hpp"
#include "ui/canvas.hpp"
#include "ui/font.hpp"
#include "ui/theme.hpp"

void paint_app_icon(Canvas& c, double x, double y, double s) {
    // window body
    c.fill_rounded(RectF(x + s * 0.04, y + s * 0.10, s * 0.92, s * 0.80), s * 0.07, theme::outline);
    c.fill_rounded(RectF(x + s * 0.05, y + s * 0.11, s * 0.90, s * 0.78), s * 0.06, theme::window);
    // header dot
    c.fill_circle(x + s * 0.17, y + s * 0.21, s * 0.045, theme::red);
    // recording area
    c.fill_rounded(RectF(x + s * 0.12, y + s * 0.30, s * 0.76, s * 0.52), s * 0.02, Color::rgb(0x3c3c44));
    c.text(UiFont::bold(), s * 0.24, x + s * 0.5, y + s * 0.56, "GIF", theme::text, Align::Center);
}

std::vector<uint32_t> render_app_icon(int size) {
    std::vector<uint32_t> px((size_t)size * size, 0);
    Canvas c(px.data(), size, size, size, 1.0);
    paint_app_icon(c, 0, 0, size);
    return px;
}
