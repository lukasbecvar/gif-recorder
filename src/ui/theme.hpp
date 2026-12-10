#pragma once

#include "ui/canvas.hpp"

namespace theme
{
    inline constexpr Color none = Color{0, 0, 0, 0};
    inline constexpr Color window = Color::rgb(0x2b2b30);
    inline constexpr Color outline = Color::rgb(0x45454d);
    inline constexpr Color inner_edge = Color::rgb(0x18181b);
    inline constexpr Color text = Color::rgb(0xf1f1f4);
    inline constexpr Color text_dim = Color::rgb(0xa3a3ad);
    inline constexpr Color text_disabled = Color::rgb(0x6c6c75);
    inline constexpr Color button = Color::rgb(0x3b3b42);
    inline constexpr Color button_hover = Color::rgb(0x47474f);
    inline constexpr Color button_pressed = Color::rgb(0x54545d);
    inline constexpr Color flat_hover = Color::rgb(0xffffff, 0x1a);
    inline constexpr Color flat_pressed = Color::rgb(0xffffff, 0x2a);
    inline constexpr Color separator = Color::rgb(0x4a4a52);
    inline constexpr Color popup = Color::rgb(0x323238);
    inline constexpr Color popup_outline = Color::rgb(0x50505a);
    inline constexpr Color shadow = Color::rgb(0x000000, 0x50);
    inline constexpr Color red = Color::rgb(0xe5484d);
    inline constexpr Color red_hover = Color::rgb(0xee6166);
    inline constexpr Color red_pressed = Color::rgb(0xc93a3f);
    inline constexpr Color blue = Color::rgb(0x3d82f6);
    inline constexpr Color blue_hover = Color::rgb(0x5593f8);
    inline constexpr Color green = Color::rgb(0x2fb36b);
    inline constexpr Color track = Color::rgb(0x55555e);
    inline constexpr Color bubble = Color::rgb(0x18181b, 0xd8);

    inline constexpr double header_height = 46;
    inline constexpr double border = 4;
    inline constexpr double radius = 6;         // window corners on the header side
    inline constexpr double radius_far = 2;     // window corners on the other side
    inline constexpr double radius_control = 3; // buttons, inputs, switches
    inline constexpr double radius_panel = 5;   // menus, dialogs, notifications
    inline constexpr double font_ui = 13;
    inline constexpr double font_small = 11;
    inline constexpr double font_title = 15;
} // namespace theme
