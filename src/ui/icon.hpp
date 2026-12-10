#pragma once

#include <cstdint>
#include <vector>

class Canvas;

// Draws the application icon into a `size` x `size` box at (x, y), logical px.
void paint_app_icon(Canvas& c, double x, double y, double size);

// Renders the icon into a premultiplied ARGB32 pixel buffer.
std::vector<uint32_t> render_app_icon(int size);
