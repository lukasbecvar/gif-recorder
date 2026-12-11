// screen capture with XShmGetImage of the root window (XGetImage without MIT-SHM), cursor from XFixes

#include "capture/x11_capture.hpp"
#include "util.hpp"
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XShm.h>
#include <X11/extensions/Xfixes.h>
#include <cstring>
#include <sys/ipc.h>
#include <sys/shm.h>

namespace
{
    class X11Capture final : public Capture
    {
        public:
            ~X11Capture() override { stop(); }

            void start(const CaptureTarget &target, ReadyFn ready) override
            {
                target_ = target;
                dpy_ = XOpenDisplay(nullptr);
                if (!dpy_)
                {
                    return ready(false, "Cannot open the X display for capturing");
                }
                root_ = DefaultRootWindow(dpy_);
                int screen = DefaultScreen(dpy_);
                int sw = DisplayWidth(dpy_, screen), sh = DisplayHeight(dpy_, screen);
                rect_ = target.region.intersect({0, 0, sw, sh});
                if (rect_.empty())
                {
                    return ready(false, "The recording area is outside of the screen");
                }

                int ev, err;
                has_fixes_ = target.cursor && XFixesQueryExtension(dpy_, &ev, &err);
                if (XShmQueryExtension(dpy_))
                {
                    Visual *vis = DefaultVisual(dpy_, screen);
                    int depth = DefaultDepth(dpy_, screen);
                    image_ = XShmCreateImage(dpy_, vis, depth, ZPixmap, nullptr, &shm_, rect_.w, rect_.h);
                    if (image_)
                    {
                        shm_.shmid = shmget(IPC_PRIVATE, size_t(image_->bytes_per_line) * image_->height, IPC_CREAT | 0600);
                        shm_.shmaddr = image_->data = static_cast<char *>(shmat(shm_.shmid, nullptr, 0));
                        shm_.readOnly = False;
                        if (shm_.shmaddr == reinterpret_cast<char *>(-1) || !XShmAttach(dpy_, &shm_))
                        {
                            XDestroyImage(image_);
                            image_ = nullptr;
                        }
                        else
                        {
                            XSync(dpy_, False);
                            shmctl(shm_.shmid, IPC_RMID, nullptr); // freed once both sides detach
                            use_shm_ = true;
                        }
                    }
                }
                logx::debug("X11 capture %dx%d at %d,%d (%s)", rect_.w, rect_.h, rect_.x, rect_.y, use_shm_ ? "MIT-SHM" : "XGetImage");
                ready(true, {});
            }

            bool grab(Image &out) override
            {
                if (!dpy_)
                {
                    return false;
                }
                XImage *img = nullptr;
                if (use_shm_)
                {
                    if (!XShmGetImage(dpy_, root_, image_, rect_.x, rect_.y, AllPlanes))
                    {
                        return false;
                    }
                    img = image_;
                }
                else
                {
                    img = XGetImage(dpy_, root_, rect_.x, rect_.y, rect_.w, rect_.h, AllPlanes, ZPixmap);
                    if (!img)
                    {
                        return false;
                    }
                }
                out.resize(rect_.w, rect_.h);
                convert(img, out);
                if (!use_shm_)
                {
                    XDestroyImage(img);
                }
                if (has_fixes_)
                {
                    draw_cursor(out);
                }
                return true;
            }

            void stop() override
            {
                if (!dpy_)
                {
                    return;
                }
                if (use_shm_)
                {
                    XShmDetach(dpy_, &shm_);
                    XDestroyImage(image_);
                    shmdt(shm_.shmaddr);
                    use_shm_ = false;
                    image_ = nullptr;
                }
                XCloseDisplay(dpy_);
                dpy_ = nullptr;
            }

        private:
            void convert(XImage *img, Image &out)
            {
                const bool fast = img->bits_per_pixel == 32 && img->red_mask == 0xFF0000 && img->green_mask == 0xFF00 && img->blue_mask == 0xFF && img->byte_order == LSBFirst;
                for (int y = 0; y < rect_.h; ++y)
                {
                    uint8_t *o = out.data.data() + size_t(y) * rect_.w * 4;
                    if (fast)
                    {
                        memcpy(o, img->data + size_t(y) * img->bytes_per_line, size_t(rect_.w) * 4);
                        for (int x = 0; x < rect_.w; ++x)
                        {
                            o[x * 4 + 3] = 255;
                        }
                        continue;
                    }
                    for (int x = 0; x < rect_.w; ++x)
                    {
                        unsigned long p = XGetPixel(img, x, y);
                        auto channel = [p](unsigned long mask) -> uint8_t
                        {
                            if (!mask)
                            {
                                return 0;
                            }
                            int shift = __builtin_ctzl(mask);
                            unsigned long v = (p & mask) >> shift, max = mask >> shift;
                            return uint8_t(v * 255 / max);
                        };
                        o[x * 4 + 0] = channel(img->blue_mask);
                        o[x * 4 + 1] = channel(img->green_mask);
                        o[x * 4 + 2] = channel(img->red_mask);
                        o[x * 4 + 3] = 255;
                    }
                }
            }

            void draw_cursor(Image &out)
            {
                XFixesCursorImage *ci = XFixesGetCursorImage(dpy_);
                if (!ci)
                {
                    return;
                }
                std::vector<uint32_t> argb(size_t(ci->width) * ci->height);
                for (size_t i = 0; i < argb.size(); ++i)
                {
                    argb[i] = uint32_t(ci->pixels[i]); // unsigned long -> 32 bit
                }
                blend_argb(out, argb.data(), ci->width, ci->height, ci->x - ci->xhot - rect_.x, ci->y - ci->yhot - rect_.y);
                XFree(ci);
            }

            CaptureTarget target_;
            Display *dpy_ = nullptr;
            Window root_ = 0;
            Rect rect_{};
            bool has_fixes_ = false;
            bool use_shm_ = false;
            XImage *image_ = nullptr;
            XShmSegmentInfo shm_{};
    };
}

std::unique_ptr<Capture> make_x11_capture()
{
    return std::make_unique<X11Capture>();
}
