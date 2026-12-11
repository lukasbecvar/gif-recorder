#pragma once

#include "capture/capture.hpp"
#include "geometry.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class Canvas;

enum class CursorKind
{
    Default,
    Move,
    ResizeN,
    ResizeS,
    ResizeE,
    ResizeW,
    ResizeNE,
    ResizeNW,
    ResizeSE,
    ResizeSW,
};

// linux evdev key codes
namespace keys
{
    inline constexpr int Esc = 1, Q = 16, R = 19, Enter = 28, Space = 57;
    inline constexpr unsigned ModCtrl = 1u << 0;
}

// implemented by the application; the platform drives it
class AppHandler
{
    public:
        AppHandler() = default;
        virtual ~AppHandler() = default;
        AppHandler(const AppHandler &) = delete;
        AppHandler &operator=(const AppHandler &) = delete;
        virtual void on_configure(int width, int height) = 0; // overlay size, logical px
        virtual void on_pointer_motion(double x, double y) = 0;
        virtual void on_pointer_button(int button, bool pressed) = 0; // 1 left, 2 middle, 3 right
        virtual void on_pointer_leave() = 0;
        virtual void on_scroll(double dy) = 0;
        virtual void on_key(int evdev_code, bool pressed, unsigned mods) = 0;
        virtual void on_close_requested() = 0; // e.g. "Close" on the taskbar entry

        // paint: areas the UI draws into; input: areas that receive pointer input
        virtual void regions(std::vector<Rect> &paint, std::vector<Rect> &input) = 0;
        virtual void paint(Canvas &canvas) = 0;
        virtual CursorKind cursor() const = 0;

        virtual int64_t next_deadline_ms() = 0; // absolute (now_ms clock) or -1
        virtual void on_tick() = 0; // after every loop iteration
        virtual bool should_quit() const = 0;
};

struct OutputInfo
{
    int width = 0, height = 0; // logical size of the overlay
    bool has_position = false; // global logical position (if known)
    int x = 0, y = 0;
};

// a full-screen transparent overlay window plus the matching capture backend
class Platform
{
    public:
        Platform() = default;
        virtual ~Platform() = default;
        Platform(const Platform &) = delete;
        Platform &operator=(const Platform &) = delete;
        virtual const char *name() const = 0;
        virtual bool init(std::string &error) = 0;
        virtual void run(AppHandler &app) = 0;
        virtual void wake() = 0; // thread safe
        virtual void request_redraw() = 0;
        virtual OutputInfo output() const = 0;
        virtual std::unique_ptr<Capture> make_capture() = 0;
};

#ifdef ENABLE_WAYLAND
std::unique_ptr<Platform> make_wayland_platform();
#endif
#ifdef ENABLE_X11
std::unique_ptr<Platform> make_x11_platform();
#endif
