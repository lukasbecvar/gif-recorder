// x11 backend: one override-redirect window over the root, XShape limits it to the ui areas (no compositor needed)

#include "capture/x11_capture.hpp"
#include "platform/platform.hpp"
#include "ui/canvas.hpp"
#include "ui/icon.hpp"
#include "util.hpp"
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/extensions/shape.h>
#include <cerrno>
#include <cstring>
#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

namespace
{
    class X11Platform final : public Platform
    {
        public:
            ~X11Platform() override;

            const char *name() const override { return "X11"; }

            bool init(std::string &error) override;
            void run(AppHandler &app) override;

            void wake() override
            {
                uint64_t one = 1;
                if (write(wake_fd_, &one, sizeof one) < 0)
                {
                }
            }

            void request_redraw() override { dirty_ = true; }

            OutputInfo output() const override { return {width_, height_, true, 0, 0}; }

            std::unique_ptr<Capture> make_capture() override { return make_x11_capture(); }

        private:
            void handle(XEvent &ev);
            void redraw();
            void set_shape(int kind, const std::vector<Rect> &rects);
            void apply_cursor();
            void create_taskbar_proxy();

            Display *dpy_ = nullptr;
            int screen_ = 0;
            Window root_ = 0, win_ = 0;
            Window proxy_ = 0; // invisible managed window: taskbar entry + icon
            Atom wm_delete_ = 0;
            Visual *visual_ = nullptr;
            int depth_ = 24;
            Colormap cmap_ = 0;
            GC gc_ = nullptr;
            XImage *image_ = nullptr;
            std::vector<uint32_t> pixels_;
            int width_ = 0, height_ = 0;
            int wake_fd_ = -1;
            bool dirty_ = true;
            std::vector<Rect> drawn_, last_bounding_, last_input_;
            bool shapes_set_ = false;
            Cursor cursors_[10] = {};
            CursorKind cursor_ = CursorKind::Default;
            bool cursor_valid_ = false;
            int64_t last_raise_ = 0;
            AppHandler *app_ = nullptr;
    };

    bool X11Platform::init(std::string &error)
    {
        dpy_ = XOpenDisplay(nullptr);
        if (!dpy_)
        {
            error = "Cannot open the X display";
            return false;
        }
        int ev, err;
        if (!XShapeQueryExtension(dpy_, &ev, &err))
        {
            error = "The X server lacks the SHAPE extension";
            return false;
        }
        screen_ = DefaultScreen(dpy_);
        root_ = RootWindow(dpy_, screen_);
        width_ = DisplayWidth(dpy_, screen_);
        height_ = DisplayHeight(dpy_, screen_);

        // 32-bit ARGB visual when a compositor runs (smooth rounded corners)
        char cm_name[32];
        snprintf(cm_name, sizeof cm_name, "_NET_WM_CM_S%d", screen_);
        bool composited = XGetSelectionOwner(dpy_, XInternAtom(dpy_, cm_name, False)) != None;
        XVisualInfo vi{};
        if (composited && XMatchVisualInfo(dpy_, screen_, 32, TrueColor, &vi))
        {
            visual_ = vi.visual;
            depth_ = 32;
        }
        else
        {
            visual_ = DefaultVisual(dpy_, screen_);
            depth_ = DefaultDepth(dpy_, screen_);
        }
        cmap_ = XCreateColormap(dpy_, root_, visual_, AllocNone);

        XSetWindowAttributes attrs{};
        attrs.override_redirect = True;
        attrs.colormap = cmap_;
        attrs.border_pixel = 0;
        attrs.background_pixel = 0;
        attrs.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | EnterWindowMask | LeaveWindowMask | KeyPressMask | KeyReleaseMask | VisibilityChangeMask | StructureNotifyMask;
        win_ = XCreateWindow(dpy_, root_, 0, 0, width_, height_, 0, depth_, InputOutput, visual_, CWOverrideRedirect | CWColormap | CWBorderPixel | CWBackPixel | CWEventMask, &attrs);

        XClassHint hint{const_cast<char *>("gif-recorder"), const_cast<char *>("gif-recorder")};
        XSetClassHint(dpy_, win_, &hint);
        XStoreName(dpy_, win_, "GIF Recorder");

        // start with an empty shape: nothing visible until the first paint
        XShapeCombineRectangles(dpy_, win_, ShapeBounding, 0, 0, nullptr, 0, ShapeSet, Unsorted);
        XShapeCombineRectangles(dpy_, win_, ShapeInput, 0, 0, nullptr, 0, ShapeSet, Unsorted);
        XMapRaised(dpy_, win_);

        pixels_.assign(size_t(width_) * height_, 0);
        image_ = XCreateImage(dpy_, visual_, depth_, ZPixmap, 0, reinterpret_cast<char *>(pixels_.data()), width_, height_, 32, width_ * 4);
        if (!image_)
        {
            error = "XCreateImage failed";
            return false;
        }
        gc_ = XCreateGC(dpy_, win_, 0, nullptr);

        const unsigned shapes[10] = {XC_left_ptr, XC_fleur, XC_top_side, XC_bottom_side, XC_right_side, XC_left_side, XC_top_right_corner, XC_top_left_corner, XC_bottom_right_corner, XC_bottom_left_corner};
        for (int i = 0; i < 10; ++i)
        {
            cursors_[i] = XCreateFontCursor(dpy_, shapes[i]);
        }

        create_taskbar_proxy();
        wake_fd_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
        XSync(dpy_, False);
        return true;
    }

    // override-redirect windows are invisible to the wm, a tiny managed window with an empty shape is the taskbar entry
    void X11Platform::create_taskbar_proxy()
    {
        XSetWindowAttributes attrs{};
        attrs.colormap = cmap_;
        attrs.border_pixel = 0;
        attrs.background_pixel = 0;
        proxy_ = XCreateWindow(dpy_, root_, 0, 0, 1, 1, 0, depth_, InputOutput, visual_, CWColormap | CWBorderPixel | CWBackPixel, &attrs);
        XShapeCombineRectangles(dpy_, proxy_, ShapeBounding, 0, 0, nullptr, 0, ShapeSet, Unsorted);
        XShapeCombineRectangles(dpy_, proxy_, ShapeInput, 0, 0, nullptr, 0, ShapeSet, Unsorted);

        XClassHint hint{const_cast<char *>("gif-recorder"), const_cast<char *>("gif-recorder")};
        XSetClassHint(dpy_, proxy_, &hint);
        XStoreName(dpy_, proxy_, "GIF Recorder");
        const char *title = "GIF Recorder";
        XChangeProperty(dpy_, proxy_, XInternAtom(dpy_, "_NET_WM_NAME", False), XInternAtom(dpy_, "UTF8_STRING", False), 8, PropModeReplace, reinterpret_cast<const unsigned char *>(title), int(strlen(title)));

        // no decorations
        constexpr long kMwmHintsDecorations = 2;
        long motif[5] = {kMwmHintsDecorations, 0, 0, 0, 0};
        Atom mwm = XInternAtom(dpy_, "_MOTIF_WM_HINTS", False);
        XChangeProperty(dpy_, proxy_, mwm, mwm, 32, PropModeReplace, reinterpret_cast<unsigned char *>(motif), 5);

        // icon: _NET_WM_ICON wants non-premultiplied ARGB, one `long` per value
        std::vector<long> icon;
        for (int size : {32, 48, 64, 128})
        {
            std::vector<uint32_t> px = render_app_icon(size);
            icon.push_back(size);
            icon.push_back(size);
            for (uint32_t p : px)
            {
                uint32_t a = p >> 24;
                if (a && a < 255)
                {
                    uint32_t r = ((p >> 16 & 0xFF) * 255 + a / 2) / a, g = ((p >> 8 & 0xFF) * 255 + a / 2) / a, b = ((p & 0xFF) * 255 + a / 2) / a;
                    p = a << 24 | std::min(r, 255u) << 16 | std::min(g, 255u) << 8 | std::min(b, 255u);
                }
                icon.push_back(long(p));
            }
        }
        XChangeProperty(dpy_, proxy_, XInternAtom(dpy_, "_NET_WM_ICON", False), XA_CARDINAL, 32, PropModeReplace, reinterpret_cast<unsigned char *>(icon.data()), int(icon.size()));

        wm_delete_ = XInternAtom(dpy_, "WM_DELETE_WINDOW", False);
        XSetWMProtocols(dpy_, proxy_, &wm_delete_, 1);
        XMapWindow(dpy_, proxy_);
    }

    X11Platform::~X11Platform()
    {
        if (!dpy_)
        {
            return;
        }
        if (image_)
        {
            image_->data = nullptr; // owned by pixels_
            XDestroyImage(image_);
        }
        for (Cursor c : cursors_)
        {
            if (c)
            {
                XFreeCursor(dpy_, c);
            }
        }
        if (gc_)
        {
            XFreeGC(dpy_, gc_);
        }
        if (proxy_)
        {
            XDestroyWindow(dpy_, proxy_);
        }
        if (win_)
        {
            XDestroyWindow(dpy_, win_);
        }
        if (cmap_)
        {
            XFreeColormap(dpy_, cmap_);
        }
        XCloseDisplay(dpy_);
        if (wake_fd_ >= 0)
        {
            close(wake_fd_);
        }
    }

    void X11Platform::set_shape(int kind, const std::vector<Rect> &rects)
    {
        std::vector<XRectangle> xr;
        for (const Rect &r : rects)
        {
            Rect c = r.intersect({0, 0, width_, height_});
            if (!c.empty())
            {
                xr.push_back({short(c.x), short(c.y), static_cast<unsigned short>(c.w), static_cast<unsigned short>(c.h)});
            }
        }
        XShapeCombineRectangles(dpy_, win_, kind, 0, 0, xr.data(), int(xr.size()), ShapeSet, Unsorted);
    }

    void X11Platform::redraw()
    {
        if (!app_)
        {
            return;
        }
        dirty_ = false;
        std::vector<Rect> paint, input;
        app_->regions(paint, input);

        Canvas canvas(pixels_.data(), width_, height_, width_, 1.0);
        for (const Rect &r : drawn_)
        {
            canvas.clear(r.inflated(2));
        }
        app_->paint(canvas);

        if (!shapes_set_ || paint != last_bounding_)
        {
            set_shape(ShapeBounding, paint);
        }
        if (!shapes_set_ || input != last_input_)
        {
            set_shape(ShapeInput, input);
        }
        shapes_set_ = true;
        last_bounding_ = paint;
        last_input_ = input;

        auto put = [&](const Rect &r)
        {
            Rect c = r.inflated(2).intersect({0, 0, width_, height_});
            if (!c.empty())
            {
                XPutImage(dpy_, win_, gc_, image_, c.x, c.y, c.x, c.y, c.w, c.h);
            }
        };
        for (const Rect &r : paint)
        {
            put(r);
        }
        drawn_ = paint;
    }

    void X11Platform::apply_cursor()
    {
        if (!app_)
        {
            return;
        }
        CursorKind s = app_->cursor();
        if (cursor_valid_ && s == cursor_)
        {
            return;
        }
        cursor_ = s;
        cursor_valid_ = true;
        XDefineCursor(dpy_, win_, cursors_[int(s)]);
    }

    void X11Platform::handle(XEvent &ev)
    {
        switch (ev.type)
        {
            case Expose:
                if (ev.xexpose.count == 0)
                {
                    dirty_ = true;
                }
                break;
            case EnterNotify: app_->on_pointer_motion(ev.xcrossing.x, ev.xcrossing.y); break;
            case LeaveNotify:
                if (ev.xcrossing.mode == NotifyNormal)
                {
                    app_->on_pointer_leave();
                }
                break;
            case MotionNotify:
            {
                // compress motion
                XEvent next;
                while (XCheckTypedWindowEvent(dpy_, win_, MotionNotify, &next))
                {
                    ev = next;
                }
                app_->on_pointer_motion(ev.xmotion.x, ev.xmotion.y);
            }
            break;
            case ButtonPress:
            case ButtonRelease:
            {
                bool pressed = ev.type == ButtonPress;
                unsigned b = ev.xbutton.button;
                app_->on_pointer_motion(ev.xbutton.x, ev.xbutton.y);
                if (b >= 1 && b <= 3)
                {
                    if (pressed)
                    {
                        XSetInputFocus(dpy_, win_, RevertToParent, CurrentTime);
                    }
                    app_->on_pointer_button(int(b), pressed);
                }
                else if (pressed && (b == 4 || b == 5))
                {
                    app_->on_scroll(b == 4 ? -10 : 10);
                }
            }
            break;
            case KeyPress:
            case KeyRelease: app_->on_key(int(ev.xkey.keycode) - 8, ev.type == KeyPress, (ev.xkey.state & ControlMask) ? keys::ModCtrl : 0); break;
            case ClientMessage:
                if (Atom(ev.xclient.data.l[0]) == wm_delete_)
                {
                    app_->on_close_requested();
                }
                break;
            case VisibilityNotify:
                if (ev.xvisibility.window != win_)
                {
                    break;
                }
                // stay above other windows, but never fight in a tight loop
                if (ev.xvisibility.state != VisibilityUnobscured && now_ms() - last_raise_ > 1000)
                {
                    last_raise_ = now_ms();
                    XRaiseWindow(dpy_, win_);
                }
                break;
            default: break;
        }
    }

    void X11Platform::run(AppHandler &app)
    {
        app_ = &app;
        app.on_configure(width_, height_);
        int xfd = ConnectionNumber(dpy_);
        while (!app.should_quit())
        {
            app.on_tick();
            if (app.should_quit())
            {
                break;
            }
            if (dirty_)
            {
                redraw();
            }
            apply_cursor();
            XFlush(dpy_);

            int timeout = -1;
            int64_t deadline = app.next_deadline_ms();
            if (deadline >= 0)
            {
                timeout = int(std::clamp<int64_t>(deadline - now_ms(), 0, 60000));
            }
            if (XPending(dpy_))
            {
                timeout = 0;
            }

            pollfd fds[2] = {{xfd, POLLIN, 0}, {wake_fd_, POLLIN, 0}};
            int n = poll(fds, 2, timeout);
            if (n < 0 && errno != EINTR)
            {
                break;
            }
            if (n > 0 && (fds[1].revents & POLLIN))
            {
                uint64_t v;
                if (read(wake_fd_, &v, sizeof v) < 0)
                {
                }
            }
            while (XPending(dpy_))
            {
                XEvent ev;
                XNextEvent(dpy_, &ev);
                handle(ev);
            }
        }
        XUnmapWindow(dpy_, win_);
        XFlush(dpy_);
        app_ = nullptr;
    }
}

std::unique_ptr<Platform> make_x11_platform()
{
    return std::make_unique<X11Platform>();
}
