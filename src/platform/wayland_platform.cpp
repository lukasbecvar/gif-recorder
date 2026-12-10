// Wayland backend.
//
// The UI is one transparent full-output surface; on compositors with
// wlr-layer-shell (KDE Plasma, Sway, Hyprland, ...) it lives on the overlay
// layer, so we know exactly where the recording frame is on screen - something
// a regular xdg_toplevel can never find out; pointer input only reaches the
// frame's border, header and popups thanks to the input region; clicks inside
// the recording area go to the windows underneath.
//
// Without layer-shell (GNOME) we fall back to a fullscreen xdg_toplevel

#include "capture/portal_capture.hpp"
#include "platform/platform.hpp"
#include "ui/canvas.hpp"
#include "util.hpp"

#include <wayland-client.h>
#include <wayland-cursor.h>

#include "protocols/cursor-shape-v1-client.h"
#include "protocols/fractional-scale-v1-client.h"
#include "protocols/viewporter-client.h"
#include "protocols/wlr-layer-shell-unstable-v1-client.h"
#include "protocols/xdg-output-unstable-v1-client.h"
#include "protocols/xdg-shell-client.h"
#include "protocols/xdg-toplevel-icon-v1-client.h"
#include "ui/icon.hpp"

#include <linux/input-event-codes.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cerrno>
#include <cmath>
#include <cstring>

namespace
{
    struct Output
    {
        wl_output *wl = nullptr;
        zxdg_output_v1 *xdg = nullptr;
        uint32_t name = 0;
        int scale = 1;
        bool has_logical = false;
        int x = 0, y = 0, w = 0, h = 0;
    };

    struct Buffer
    {
        wl_buffer *wl = nullptr;
        void *data = nullptr;
        size_t size = 0;
        int width = 0, height = 0;
        bool busy = false;
        std::vector<Rect> drawn; // logical rects painted into this buffer
    };

    class WaylandPlatform final : public Platform
    {
        public:
            ~WaylandPlatform() override;

            const char *name() const override { return layer_shell_ ? "Wayland" : "Wayland (no layer-shell)"; }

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

            OutputInfo output() const override;

            std::unique_ptr<Capture> make_capture() override { return make_portal_capture(); }

        private:
            // registry
            static void on_global(void *data, wl_registry *reg, uint32_t name, const char *iface, uint32_t version);
            static void on_global_remove(void *data, wl_registry *reg, uint32_t name);

            void setup_seat();
            void create_surface();
            void create_taskbar_proxy();
            void set_icon(xdg_toplevel *toplevel);
            bool alloc_buffer(Buffer &b, int w, int h);
            void configure(int w, int h);
            void update_scale();
            void redraw();
            Buffer *get_buffer(int w, int h);
            void destroy_buffer(Buffer &b);
            void apply_cursor();
            void set_input_region(const std::vector<Rect> &rects);

            wl_display *display_ = nullptr;
            wl_registry *registry_ = nullptr;
            wl_compositor *compositor_ = nullptr;
            uint32_t compositor_version_ = 0;
            wl_shm *shm_ = nullptr;
            wl_seat *seat_ = nullptr;
            wl_pointer *pointer_ = nullptr;
            wl_keyboard *keyboard_ = nullptr;
            zwlr_layer_shell_v1 *layer_shell_ = nullptr;
            uint32_t layer_shell_version_ = 0;
            xdg_wm_base *wm_base_ = nullptr;
            wp_viewporter *viewporter_ = nullptr;
            wp_fractional_scale_manager_v1 *fractional_mgr_ = nullptr;
            wp_cursor_shape_manager_v1 *cursor_shape_mgr_ = nullptr;
            zxdg_output_manager_v1 *xdg_output_mgr_ = nullptr;
            xdg_toplevel_icon_manager_v1 *icon_mgr_ = nullptr;
            xdg_toplevel_icon_v1 *icon_ = nullptr;
            std::vector<Buffer> icon_buffers_;

            // layer surfaces never show up in the taskbar, so a tiny invisible
            // xdg_toplevel represents the app there (title, icon, "Close")
            wl_surface *proxy_surface_ = nullptr;
            xdg_surface *proxy_xdg_ = nullptr;
            xdg_toplevel *proxy_toplevel_ = nullptr;
            Buffer proxy_buffer_;
            bool close_requested_ = false;
            std::vector<std::unique_ptr<Output>> outputs_;

            wl_surface *surface_ = nullptr;
            zwlr_layer_surface_v1 *layer_surface_ = nullptr;
            xdg_surface *xdg_surface_ = nullptr;
            xdg_toplevel *xdg_toplevel_ = nullptr;
            wp_viewport *viewport_ = nullptr;
            wp_fractional_scale_v1 *fractional_ = nullptr;
            wl_callback *frame_cb_ = nullptr;
            Output *current_output_ = nullptr;

            int width_ = 0, height_ = 0;  // logical
            double fractional_scale_ = 0; // 0 = unknown
            int preferred_int_scale_ = 0; // from wl_surface.preferred_buffer_scale
            double scale_ = 1;
            bool configured_ = false;
            bool dirty_ = true;
            bool closed_ = false;
            Buffer buffers_[2];
            std::vector<Rect> last_painted_;
            std::vector<Rect> last_input_;
            bool input_set_ = false;

            // pointer
            uint32_t enter_serial_ = 0;
            bool pointer_inside_ = false;
            wp_cursor_shape_device_v1 *cursor_device_ = nullptr;
            wl_cursor_theme *cursor_theme_ = nullptr;
            int cursor_theme_scale_ = 0;
            wl_surface *cursor_surface_ = nullptr;
            CursorKind cursor_ = CursorKind::Default;
            bool cursor_valid_ = false;
            unsigned mods_ = 0;

            int wake_fd_ = -1;
            AppHandler *app_ = nullptr;
    };

    // ---------------------------------------------------------------------------
    // listeners
    // ---------------------------------------------------------------------------
    const wl_buffer_listener buffer_listener = {
        .release = [](void *data, wl_buffer *) { static_cast<Buffer *>(data)->busy = false; },
    };

    const wl_output_listener output_listener = {
        .geometry = [](void *, wl_output *, int32_t, int32_t, int32_t, int32_t, int32_t, const char *, const char *, int32_t) {},
        .mode = [](void *, wl_output *, uint32_t, int32_t, int32_t, int32_t) {},
        .done = [](void *, wl_output *) {},
        .scale = [](void *data, wl_output *, int32_t factor) { static_cast<Output *>(data)->scale = factor; },
#ifdef WL_OUTPUT_NAME_SINCE_VERSION
        .name = [](void *, wl_output *, const char *) {},
        .description = [](void *, wl_output *, const char *) {},
#endif
    };

    const zxdg_output_v1_listener xdg_output_listener = {
        .logical_position =
            [](void *data, zxdg_output_v1 *, int32_t x, int32_t y)
    {
        auto *o = static_cast<Output *>(data);
        o->x = x;
        o->y = y;
        o->has_logical = true;
    },
        .logical_size =
            [](void *data, zxdg_output_v1 *, int32_t w, int32_t h)
    {
        auto *o = static_cast<Output *>(data);
        o->w = w;
        o->h = h;
    },
        .done = [](void *, zxdg_output_v1 *) {},
        .name = [](void *, zxdg_output_v1 *, const char *) {},
        .description = [](void *, zxdg_output_v1 *, const char *) {},
    };

    const xdg_wm_base_listener wm_base_listener = {
        .ping = [](void *, xdg_wm_base *base, uint32_t serial) { xdg_wm_base_pong(base, serial); },
    };
} // namespace

// ---------------------------------------------------------------------------
// init / teardown
// ---------------------------------------------------------------------------
void WaylandPlatform::on_global(void *data, wl_registry *reg, uint32_t name, const char *iface, uint32_t version)
{
    auto *p = static_cast<WaylandPlatform *>(data);
    std::string_view i = iface;
    if (i == wl_compositor_interface.name)
    {
        p->compositor_version_ = std::min<uint32_t>(version, 6);
        p->compositor_ = (wl_compositor *)wl_registry_bind(reg, name, &wl_compositor_interface, p->compositor_version_);
    }
    else if (i == wl_shm_interface.name)
    {
        p->shm_ = (wl_shm *)wl_registry_bind(reg, name, &wl_shm_interface, 1);
    }
    else if (i == wl_seat_interface.name && !p->seat_)
    {
        p->seat_ = (wl_seat *)wl_registry_bind(reg, name, &wl_seat_interface, std::min<uint32_t>(version, 5));
        p->setup_seat();
    }
    else if (i == zwlr_layer_shell_v1_interface.name)
    {
        p->layer_shell_version_ = std::min<uint32_t>(version, 4);
        p->layer_shell_ = (zwlr_layer_shell_v1 *)wl_registry_bind(reg, name, &zwlr_layer_shell_v1_interface, p->layer_shell_version_);
    }
    else if (i == xdg_wm_base_interface.name)
    {
        p->wm_base_ = (xdg_wm_base *)wl_registry_bind(reg, name, &xdg_wm_base_interface, 1);
        xdg_wm_base_add_listener(p->wm_base_, &wm_base_listener, p);
    }
    else if (i == wp_viewporter_interface.name)
    {
        p->viewporter_ = (wp_viewporter *)wl_registry_bind(reg, name, &wp_viewporter_interface, 1);
    }
    else if (i == wp_fractional_scale_manager_v1_interface.name)
    {
        p->fractional_mgr_ = (wp_fractional_scale_manager_v1 *)wl_registry_bind(reg, name, &wp_fractional_scale_manager_v1_interface, 1);
    }
    else if (i == wp_cursor_shape_manager_v1_interface.name)
    {
        p->cursor_shape_mgr_ = (wp_cursor_shape_manager_v1 *)wl_registry_bind(reg, name, &wp_cursor_shape_manager_v1_interface, 1);
    }
    else if (i == xdg_toplevel_icon_manager_v1_interface.name)
    {
        p->icon_mgr_ = (xdg_toplevel_icon_manager_v1 *)wl_registry_bind(reg, name, &xdg_toplevel_icon_manager_v1_interface, 1);
        static const xdg_toplevel_icon_manager_v1_listener icon_mgr_listener = {
            .icon_size = [](void *, xdg_toplevel_icon_manager_v1 *, int32_t) {},
            .done = [](void *, xdg_toplevel_icon_manager_v1 *) {},
        };
        xdg_toplevel_icon_manager_v1_add_listener(p->icon_mgr_, &icon_mgr_listener, p);
    }
    else if (i == zxdg_output_manager_v1_interface.name)
    {
        p->xdg_output_mgr_ = (zxdg_output_manager_v1 *)wl_registry_bind(reg, name, &zxdg_output_manager_v1_interface, std::min<uint32_t>(version, 2));
        for (auto &o : p->outputs_)
            if (!o->xdg)
            {
                o->xdg = zxdg_output_manager_v1_get_xdg_output(p->xdg_output_mgr_, o->wl);
                zxdg_output_v1_add_listener(o->xdg, &xdg_output_listener, o.get());
            }
    }
    else if (i == wl_output_interface.name)
    {
        auto o = std::make_unique<Output>();
        o->name = name;
        o->wl = (wl_output *)wl_registry_bind(reg, name, &wl_output_interface, std::min<uint32_t>(version, 2));
        wl_output_add_listener(o->wl, &output_listener, o.get());
        if (p->xdg_output_mgr_)
        {
            o->xdg = zxdg_output_manager_v1_get_xdg_output(p->xdg_output_mgr_, o->wl);
            zxdg_output_v1_add_listener(o->xdg, &xdg_output_listener, o.get());
        }
        p->outputs_.push_back(std::move(o));
    }
}

void WaylandPlatform::on_global_remove(void *data, wl_registry *, uint32_t name)
{
    auto *p = static_cast<WaylandPlatform *>(data);
    for (auto it = p->outputs_.begin(); it != p->outputs_.end(); ++it)
    {
        if ((*it)->name != name)
        {
            continue;
        }
        if (p->current_output_ == it->get())
        {
            p->current_output_ = nullptr;
        }
        if ((*it)->xdg)
        {
            zxdg_output_v1_destroy((*it)->xdg);
        }
        wl_output_destroy((*it)->wl);
        p->outputs_.erase(it);
        break;
    }
}

// must run right after binding wl_seat: its "capabilities" event arrives with
// the next roundtrip and would be dropped without a listener
void WaylandPlatform::setup_seat()
{
    static const wl_seat_listener seat_listener = {
        .capabilities =
            [](void *data, wl_seat *seat, uint32_t caps)
    {
        auto *p = static_cast<WaylandPlatform *>(data);
        logx::debug("seat capabilities: pointer=%d keyboard=%d", !!(caps & WL_SEAT_CAPABILITY_POINTER), !!(caps & WL_SEAT_CAPABILITY_KEYBOARD));
        if ((caps & WL_SEAT_CAPABILITY_POINTER) && !p->pointer_)
        {
            p->pointer_ = wl_seat_get_pointer(seat);
            static const wl_pointer_listener pointer_listener = {
                .enter =
                    [](void *data, wl_pointer *, uint32_t serial, wl_surface *, wl_fixed_t x, wl_fixed_t y)
            {
                auto *p = static_cast<WaylandPlatform *>(data);
                p->enter_serial_ = serial;
                logx::debug("pointer enter %.0f,%.0f", wl_fixed_to_double(x), wl_fixed_to_double(y));
                p->pointer_inside_ = true;
                p->cursor_valid_ = false;
                if (p->app_)
                {
                    p->app_->on_pointer_motion(wl_fixed_to_double(x), wl_fixed_to_double(y));
                }
                p->apply_cursor();
            },
                .leave =
                    [](void *data, wl_pointer *, uint32_t, wl_surface *)
            {
                auto *p = static_cast<WaylandPlatform *>(data);
                p->pointer_inside_ = false;
                if (p->app_)
                {
                    p->app_->on_pointer_leave();
                }
            },
                .motion =
                    [](void *data, wl_pointer *, uint32_t, wl_fixed_t x, wl_fixed_t y)
            {
                auto *p = static_cast<WaylandPlatform *>(data);
                if (p->app_)
                {
                    p->app_->on_pointer_motion(wl_fixed_to_double(x), wl_fixed_to_double(y));
                }
                p->apply_cursor();
            },
                .button =
                    [](void *data, wl_pointer *, uint32_t, uint32_t, uint32_t button, uint32_t state)
            {
                auto *p = static_cast<WaylandPlatform *>(data);
                int b = button == BTN_LEFT ? 1 : button == BTN_MIDDLE ? 2 : button == BTN_RIGHT ? 3 : 0;
                logx::debug("pointer button %u %s", button, state ? "down" : "up");
                if (p->app_ && b)
                {
                    p->app_->on_pointer_button(b, state == WL_POINTER_BUTTON_STATE_PRESSED);
                }
                p->apply_cursor();
            },
                .axis =
                    [](void *data, wl_pointer *, uint32_t, uint32_t axis, wl_fixed_t value)
            {
                auto *p = static_cast<WaylandPlatform *>(data);
                if (p->app_ && axis == WL_POINTER_AXIS_VERTICAL_SCROLL)
                {
                    p->app_->on_scroll(wl_fixed_to_double(value));
                }
            },
                .frame = [](void *, wl_pointer *) {},
                .axis_source = [](void *, wl_pointer *, uint32_t) {},
                .axis_stop = [](void *, wl_pointer *, uint32_t, uint32_t) {},
                .axis_discrete = [](void *, wl_pointer *, uint32_t, int32_t) {},
            };
            wl_pointer_add_listener(p->pointer_, &pointer_listener, p);
            if (p->cursor_shape_mgr_)
            {
                p->cursor_device_ = wp_cursor_shape_manager_v1_get_pointer(p->cursor_shape_mgr_, p->pointer_);
            }
        }
        if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !p->keyboard_)
        {
            p->keyboard_ = wl_seat_get_keyboard(seat);
            static const wl_keyboard_listener keyboard_listener = {
                .keymap = [](void *, wl_keyboard *, uint32_t, int32_t fd, uint32_t) { close(fd); },
                .enter = [](void *, wl_keyboard *, uint32_t, wl_surface *, wl_array *) {},
                .leave = [](void *, wl_keyboard *, uint32_t, wl_surface *) {},
                .key =
                    [](void *data, wl_keyboard *, uint32_t, uint32_t, uint32_t key, uint32_t state)
            {
                auto *p = static_cast<WaylandPlatform *>(data);
                if (p->app_)
                {
                    p->app_->on_key((int)key, state == WL_KEYBOARD_KEY_STATE_PRESSED, p->mods_);
                }
            },
                .modifiers =
                    [](void *data, wl_keyboard *, uint32_t, uint32_t depressed, uint32_t, uint32_t, uint32_t)
            {
                // bit 2 is Control in practically every XKB keymap
                static_cast<WaylandPlatform *>(data)->mods_ = (depressed & 0x4) ? keys::ModCtrl : 0;
            },
                .repeat_info = [](void *, wl_keyboard *, int32_t, int32_t) {},
            };
            wl_keyboard_add_listener(p->keyboard_, &keyboard_listener, p);
        }
    },
        .name = [](void *, wl_seat *, const char *) {},
    };
    wl_seat_add_listener(seat_, &seat_listener, this);
}

bool WaylandPlatform::init(std::string &error)
{
    display_ = wl_display_connect(nullptr);
    if (!display_)
    {
        error = "Cannot connect to the Wayland display";
        return false;
    }
    static const wl_registry_listener registry_listener = {
        .global = &WaylandPlatform::on_global,
        .global_remove = &WaylandPlatform::on_global_remove,
    };
    registry_ = wl_display_get_registry(display_);
    wl_registry_add_listener(registry_, &registry_listener, this);
    wl_display_roundtrip(display_);
    wl_display_roundtrip(display_); // outputs' initial events

    if (!compositor_ || !shm_)
    {
        error = "The compositor lacks wl_compositor or wl_shm";
        return false;
    }
    if (!layer_shell_ && !wm_base_)
    {
        error = "The compositor supports neither wlr-layer-shell nor xdg-shell";
        return false;
    }
    if (!layer_shell_)
    {
        logx::warn("No wlr-layer-shell support (e.g. GNOME): using a fullscreen window as fallback. The frame "
                   "position may not match the screen exactly.");
    }

    wake_fd_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);

    create_surface();
    while (!configured_ && !closed_)
        if (wl_display_dispatch(display_) < 0)
        {
            error = "Wayland connection lost during setup";
            return false;
        }
    if (closed_)
    {
        error = "The compositor closed the overlay surface";
        return false;
    }
    return true;
}

WaylandPlatform::~WaylandPlatform()
{
    for (auto &b : buffers_)
        destroy_buffer(b);
    if (frame_cb_)
    {
        wl_callback_destroy(frame_cb_);
    }
    if (cursor_device_)
    {
        wp_cursor_shape_device_v1_destroy(cursor_device_);
    }
    if (cursor_surface_)
    {
        wl_surface_destroy(cursor_surface_);
    }
    if (cursor_theme_)
    {
        wl_cursor_theme_destroy(cursor_theme_);
    }
    if (viewport_)
    {
        wp_viewport_destroy(viewport_);
    }
    if (fractional_)
    {
        wp_fractional_scale_v1_destroy(fractional_);
    }
    if (proxy_toplevel_)
    {
        xdg_toplevel_destroy(proxy_toplevel_);
    }
    if (proxy_xdg_)
    {
        xdg_surface_destroy(proxy_xdg_);
    }
    if (proxy_surface_)
    {
        wl_surface_destroy(proxy_surface_);
    }
    destroy_buffer(proxy_buffer_);
    if (icon_)
    {
        xdg_toplevel_icon_v1_destroy(icon_);
    }
    for (auto &b : icon_buffers_)
        destroy_buffer(b);
    if (icon_mgr_)
    {
        xdg_toplevel_icon_manager_v1_destroy(icon_mgr_);
    }
    if (layer_surface_)
    {
        zwlr_layer_surface_v1_destroy(layer_surface_);
    }
    if (xdg_toplevel_)
    {
        xdg_toplevel_destroy(xdg_toplevel_);
    }
    if (xdg_surface_)
    {
        xdg_surface_destroy(xdg_surface_);
    }
    if (surface_)
    {
        wl_surface_destroy(surface_);
    }
    for (auto &o : outputs_)
    {
        if (o->xdg)
        {
            zxdg_output_v1_destroy(o->xdg);
        }
        wl_output_destroy(o->wl);
    }
    if (display_)
    {
        wl_display_flush(display_);
        wl_display_disconnect(display_);
    }
    if (wake_fd_ >= 0)
    {
        close(wake_fd_);
    }
}

// ---------------------------------------------------------------------------
// surface
// ---------------------------------------------------------------------------
void WaylandPlatform::create_surface()
{
    surface_ = wl_compositor_create_surface(compositor_);

    static const wl_surface_listener surface_listener = {
        .enter =
            [](void *data, wl_surface *, wl_output *output)
    {
        auto *p = static_cast<WaylandPlatform *>(data);
        for (auto &o : p->outputs_)
            if (o->wl == output)
            {
                p->current_output_ = o.get();
            }
        p->update_scale();
    },
        .leave = [](void *, wl_surface *, wl_output *) {},
#ifdef WL_SURFACE_PREFERRED_BUFFER_SCALE_SINCE_VERSION
        .preferred_buffer_scale =
            [](void *data, wl_surface *, int32_t factor)
    {
        auto *p = static_cast<WaylandPlatform *>(data);
        p->preferred_int_scale_ = factor;
        p->update_scale();
    },
        .preferred_buffer_transform = [](void *, wl_surface *, uint32_t) {},
#endif
    };
    wl_surface_add_listener(surface_, &surface_listener, this);

    if (fractional_mgr_ && viewporter_)
    {
        fractional_ = wp_fractional_scale_manager_v1_get_fractional_scale(fractional_mgr_, surface_);
        static const wp_fractional_scale_v1_listener fractional_listener = {
            .preferred_scale =
                [](void *data, wp_fractional_scale_v1 *, uint32_t scale)
        {
            auto *p = static_cast<WaylandPlatform *>(data);
            p->fractional_scale_ = scale / 120.0;
            p->update_scale();
        },
        };
        wp_fractional_scale_v1_add_listener(fractional_, &fractional_listener, this);
    }
    if (viewporter_)
    {
        viewport_ = wp_viewporter_get_viewport(viewporter_, surface_);
    }

    if (layer_shell_)
    {
        layer_surface_ = zwlr_layer_shell_v1_get_layer_surface(layer_shell_, surface_, nullptr, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "gif-recorder");
        zwlr_layer_surface_v1_set_anchor(layer_surface_, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
        zwlr_layer_surface_v1_set_size(layer_surface_, 0, 0);
        zwlr_layer_surface_v1_set_exclusive_zone(layer_surface_, -1);
        zwlr_layer_surface_v1_set_keyboard_interactivity(layer_surface_, layer_shell_version_ >= 4 ? 2 /* on_demand */ : 0);
        static const zwlr_layer_surface_v1_listener layer_listener = {
            .configure =
                [](void *data, zwlr_layer_surface_v1 *ls, uint32_t serial, uint32_t w, uint32_t h)
        {
            zwlr_layer_surface_v1_ack_configure(ls, serial);
            static_cast<WaylandPlatform *>(data)->configure((int)w, (int)h);
        },
            .closed = [](void *data, zwlr_layer_surface_v1 *) { static_cast<WaylandPlatform *>(data)->closed_ = true; },
        };
        zwlr_layer_surface_v1_add_listener(layer_surface_, &layer_listener, this);
    }
    else
    {
        xdg_surface_ = xdg_wm_base_get_xdg_surface(wm_base_, surface_);
        static const xdg_surface_listener xdg_surface_listener = {
            .configure = [](void *, xdg_surface *s, uint32_t serial) { xdg_surface_ack_configure(s, serial); },
        };
        xdg_surface_add_listener(xdg_surface_, &xdg_surface_listener, this);
        xdg_toplevel_ = xdg_surface_get_toplevel(xdg_surface_);
        static const xdg_toplevel_listener toplevel_listener = {
            .configure =
                [](void *data, xdg_toplevel *, int32_t w, int32_t h, wl_array *)
        {
            auto *p = static_cast<WaylandPlatform *>(data);
            if (w > 0 && h > 0)
            {
                p->configure(w, h);
            }
            else if (!p->configured_)
            {
                p->configure(1280, 720);
            }
        },
            .close = [](void *data, xdg_toplevel *) { static_cast<WaylandPlatform *>(data)->close_requested_ = true; },
#ifdef XDG_TOPLEVEL_CONFIGURE_BOUNDS_SINCE_VERSION
            .configure_bounds = [](void *, xdg_toplevel *, int32_t, int32_t) {},
#endif
#ifdef XDG_TOPLEVEL_WM_CAPABILITIES_SINCE_VERSION
            .wm_capabilities = [](void *, xdg_toplevel *, wl_array *) {},
#endif
        };
        xdg_toplevel_add_listener(xdg_toplevel_, &toplevel_listener, this);
        xdg_toplevel_set_title(xdg_toplevel_, "GIF Recorder");
        xdg_toplevel_set_app_id(xdg_toplevel_, "gif-recorder");
        xdg_toplevel_set_fullscreen(xdg_toplevel_, nullptr);
        set_icon(xdg_toplevel_);
    }
    wl_surface_commit(surface_);
    create_taskbar_proxy();
}

void WaylandPlatform::set_icon(xdg_toplevel *toplevel)
{
    if (!icon_mgr_ || !toplevel)
    {
        return;
    }
    if (!icon_)
    {
        icon_ = xdg_toplevel_icon_manager_v1_create_icon(icon_mgr_);
        for (int size : {32, 48, 64, 128, 256})
        {
            Buffer b;
            if (!alloc_buffer(b, size, size))
            {
                continue;
            }
            std::vector<uint32_t> px = render_app_icon(size);
            memcpy(b.data, px.data(), px.size() * 4);
            xdg_toplevel_icon_v1_add_buffer(icon_, b.wl, 1);
            icon_buffers_.push_back(b);
        }
    }
    xdg_toplevel_icon_manager_v1_set_icon(icon_mgr_, toplevel, icon_);
}

void WaylandPlatform::create_taskbar_proxy()
{
    if (!layer_shell_ || !wm_base_)
    {
        return;
    }
    proxy_surface_ = wl_compositor_create_surface(compositor_);
    wl_region *empty = wl_compositor_create_region(compositor_);
    wl_surface_set_input_region(proxy_surface_, empty);
    wl_region_destroy(empty);

    proxy_xdg_ = xdg_wm_base_get_xdg_surface(wm_base_, proxy_surface_);
    static const xdg_surface_listener proxy_surface_listener = {
        .configure =
            [](void *data, xdg_surface *s, uint32_t serial)
    {
        auto *p = static_cast<WaylandPlatform *>(data);
        xdg_surface_ack_configure(s, serial);
        if (!p->proxy_buffer_.wl && p->alloc_buffer(p->proxy_buffer_, 1, 1))
        {
            wl_surface_attach(p->proxy_surface_, p->proxy_buffer_.wl, 0, 0);
            wl_surface_damage(p->proxy_surface_, 0, 0, 1, 1);
        }
        wl_surface_commit(p->proxy_surface_);
    },
    };
    xdg_surface_add_listener(proxy_xdg_, &proxy_surface_listener, this);

    proxy_toplevel_ = xdg_surface_get_toplevel(proxy_xdg_);
    static const xdg_toplevel_listener proxy_listener = {
        .configure = [](void *, xdg_toplevel *, int32_t, int32_t, wl_array *) {},
        .close = [](void *data, xdg_toplevel *) { static_cast<WaylandPlatform *>(data)->close_requested_ = true; },
#ifdef XDG_TOPLEVEL_CONFIGURE_BOUNDS_SINCE_VERSION
        .configure_bounds = [](void *, xdg_toplevel *, int32_t, int32_t) {},
#endif
#ifdef XDG_TOPLEVEL_WM_CAPABILITIES_SINCE_VERSION
        .wm_capabilities = [](void *, xdg_toplevel *, wl_array *) {},
#endif
    };
    xdg_toplevel_add_listener(proxy_toplevel_, &proxy_listener, this);
    xdg_toplevel_set_title(proxy_toplevel_, "GIF Recorder");
    xdg_toplevel_set_app_id(proxy_toplevel_, "gif-recorder");
    set_icon(proxy_toplevel_);
    wl_surface_commit(proxy_surface_);
}

void WaylandPlatform::configure(int w, int h)
{
    if (w <= 0 || h <= 0)
    {
        return;
    }
    bool changed = w != width_ || h != height_;
    width_ = w;
    height_ = h;
    configured_ = true;
    update_scale();
    if (changed && app_)
    {
        app_->on_configure(w, h);
    }
    dirty_ = true;
}

void WaylandPlatform::update_scale()
{
    double s;
    if (fractional_scale_ > 0 && viewport_)
    {
        s = fractional_scale_;
    }
    else if (preferred_int_scale_ > 0)
    {
        s = preferred_int_scale_;
    }
    else
    {
        s = current_output_ ? current_output_->scale : 1;
    }
    if (s <= 0)
    {
        s = 1;
    }
    if (s != scale_)
    {
        scale_ = s;
        for (auto &b : buffers_)
            destroy_buffer(b);
        last_painted_.clear();
        dirty_ = true;
        cursor_valid_ = false;
        logx::debug("surface scale %.3f", s);
    }
}

OutputInfo WaylandPlatform::output() const
{
    OutputInfo info;
    info.width = width_;
    info.height = height_;
    const Output *o = current_output_;
    if (!o && outputs_.size() == 1)
    {
        o = outputs_[0].get();
    }
    if (o && o->has_logical && layer_shell_)
    {
        info.has_position = true;
        info.x = o->x;
        info.y = o->y;
    }
    return info;
}

// ---------------------------------------------------------------------------
// buffers + painting
// ---------------------------------------------------------------------------
void WaylandPlatform::destroy_buffer(Buffer &b)
{
    if (b.wl)
    {
        wl_buffer_destroy(b.wl);
    }
    if (b.data)
    {
        munmap(b.data, b.size);
    }
    b = Buffer{};
}

bool WaylandPlatform::alloc_buffer(Buffer &b, int w, int h)
{
    size_t stride = (size_t)w * 4, size = stride * h;
    int fd = memfd_create("gif-recorder-shm", MFD_CLOEXEC);
    if (fd < 0)
    {
        return false;
    }
    if (ftruncate(fd, (off_t)size) != 0)
    {
        close(fd);
        return false;
    }
    void *data = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (data == MAP_FAILED)
    {
        close(fd);
        return false;
    }
    wl_shm_pool *pool = wl_shm_create_pool(shm_, fd, (int32_t)size);
    b.wl = wl_shm_pool_create_buffer(pool, 0, w, h, (int32_t)stride, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    b.data = data;
    b.size = size;
    b.width = w;
    b.height = h;
    b.busy = false;
    b.drawn.clear();
    return true;
}

Buffer *WaylandPlatform::get_buffer(int w, int h)
{
    for (auto &b : buffers_)
        if (!b.busy && b.wl && (b.width != w || b.height != h))
        {
            destroy_buffer(b);
        }
    for (auto &b : buffers_)
        if (!b.busy && b.wl)
        {
            return &b;
        }
    for (auto &b : buffers_)
    {
        if (b.busy || b.wl)
        {
            continue;
        }
        if (!alloc_buffer(b, w, h))
        {
            return nullptr;
        }
        wl_buffer_add_listener(b.wl, &buffer_listener, &b);
        return &b;
    }
    return nullptr; // both busy
}

void WaylandPlatform::set_input_region(const std::vector<Rect> &rects)
{
    if (input_set_ && rects == last_input_)
    {
        return;
    }
    wl_region *region = wl_compositor_create_region(compositor_);
    for (const Rect &r : rects)
        wl_region_add(region, r.x, r.y, r.w, r.h);
    wl_surface_set_input_region(surface_, region);
    wl_region_destroy(region);
    last_input_ = rects;
    input_set_ = true;
}

void WaylandPlatform::redraw()
{
    if (!configured_ || frame_cb_ || !app_)
    {
        return;
    }
    int bw, bh;
    bool use_viewport = fractional_scale_ > 0 && viewport_;
    if (use_viewport)
    {
        bw = (int)std::lround(width_ * scale_);
        bh = (int)std::lround(height_ * scale_);
    }
    else
    {
        bw = width_ * (int)scale_;
        bh = height_ * (int)scale_;
    }
    Buffer *b = get_buffer(bw, bh);
    if (!b)
    {
        return; // retry when a buffer is released
    }
    dirty_ = false;

    std::vector<Rect> paint, input;
    app_->regions(paint, input);

    Canvas canvas((uint32_t *)b->data, bw, bh, bw, scale_);
    for (const Rect &r : b->drawn)
        canvas.clear(r.inflated(2));
    app_->paint(canvas);
    b->drawn = paint;

    auto damage = [&](const Rect &r)
    {
        Rect d = RectF(r.x * scale_, r.y * scale_, r.w * scale_, r.h * scale_).to_rect().inflated(3);
        if (compositor_version_ >= 4)
        {
            wl_surface_damage_buffer(surface_, d.x, d.y, d.w, d.h);
        }
        else
        {
            wl_surface_damage(surface_, r.x - 3, r.y - 3, r.w + 6, r.h + 6);
        }
    };
    for (const Rect &r : last_painted_)
        damage(r);
    for (const Rect &r : paint)
        damage(r);
    last_painted_ = paint;

    set_input_region(input);
    if (use_viewport)
    {
        wp_viewport_set_destination(viewport_, width_, height_);
    }
    else
    {
        wl_surface_set_buffer_scale(surface_, (int)scale_);
    }
    wl_surface_attach(surface_, b->wl, 0, 0);
    b->busy = true;

    static const wl_callback_listener frame_listener = {
        .done =
            [](void *data, wl_callback *cb, uint32_t)
    {
        auto *p = static_cast<WaylandPlatform *>(data);
        wl_callback_destroy(cb);
        p->frame_cb_ = nullptr;
    },
    };
    frame_cb_ = wl_surface_frame(surface_);
    wl_callback_add_listener(frame_cb_, &frame_listener, this);
    wl_surface_commit(surface_);
}

// ---------------------------------------------------------------------------
// cursor
// ---------------------------------------------------------------------------
void WaylandPlatform::apply_cursor()
{
    if (!pointer_ || !pointer_inside_ || !app_)
    {
        return;
    }
    CursorKind shape = app_->cursor();
    if (cursor_valid_ && shape == cursor_)
    {
        return;
    }
    cursor_ = shape;
    cursor_valid_ = true;

    if (cursor_device_)
    {
        uint32_t s = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
        switch (shape)
        {
        case CursorKind::Default: s = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT; break;
        case CursorKind::Move: s = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_MOVE; break;
        case CursorKind::ResizeN: s = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_N_RESIZE; break;
        case CursorKind::ResizeS: s = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_S_RESIZE; break;
        case CursorKind::ResizeE: s = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_E_RESIZE; break;
        case CursorKind::ResizeW: s = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_W_RESIZE; break;
        case CursorKind::ResizeNE: s = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NE_RESIZE; break;
        case CursorKind::ResizeNW: s = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NW_RESIZE; break;
        case CursorKind::ResizeSE: s = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_SE_RESIZE; break;
        case CursorKind::ResizeSW: s = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_SW_RESIZE; break;
        }
        wp_cursor_shape_device_v1_set_shape(cursor_device_, enter_serial_, s);
        return;
    }

    // fallback: cursor theme via libwayland-cursor
    int iscale = std::max(1, (int)std::ceil(scale_));
    if (!cursor_theme_ || cursor_theme_scale_ != iscale)
    {
        if (cursor_theme_)
        {
            wl_cursor_theme_destroy(cursor_theme_);
        }
        const char *size_env = getenv("XCURSOR_SIZE");
        int size = size_env ? atoi(size_env) : 24;
        if (size <= 0)
        {
            size = 24;
        }
        cursor_theme_ = wl_cursor_theme_load(getenv("XCURSOR_THEME"), size * iscale, shm_);
        cursor_theme_scale_ = iscale;
    }
    if (!cursor_theme_)
    {
        return;
    }
    const char *names[][2] = {
        {"default", "left_ptr"},
        {"move", "fleur"},
        {"n-resize", "top_side"},
        {"s-resize", "bottom_side"},
        {"e-resize", "right_side"},
        {"w-resize", "left_side"},
        {"ne-resize", "top_right_corner"},
        {"nw-resize", "top_left_corner"},
        {"se-resize", "bottom_right_corner"},
        {"sw-resize", "bottom_left_corner"},
    };
    auto idx = (size_t)shape;
    wl_cursor *cursor = wl_cursor_theme_get_cursor(cursor_theme_, names[idx][0]);
    if (!cursor)
    {
        cursor = wl_cursor_theme_get_cursor(cursor_theme_, names[idx][1]);
    }
    if (!cursor)
    {
        cursor = wl_cursor_theme_get_cursor(cursor_theme_, "left_ptr");
    }
    if (!cursor || cursor->image_count == 0)
    {
        return;
    }
    wl_cursor_image *img = cursor->images[0];
    if (!cursor_surface_)
    {
        cursor_surface_ = wl_compositor_create_surface(compositor_);
    }
    wl_surface_set_buffer_scale(cursor_surface_, iscale);
    wl_surface_attach(cursor_surface_, wl_cursor_image_get_buffer(img), 0, 0);
    wl_surface_damage(cursor_surface_, 0, 0, (int)img->width, (int)img->height);
    wl_surface_commit(cursor_surface_);
    wl_pointer_set_cursor(pointer_, enter_serial_, cursor_surface_, (int)img->hotspot_x / iscale, (int)img->hotspot_y / iscale);
}

// ---------------------------------------------------------------------------
// main loop
// ---------------------------------------------------------------------------
void WaylandPlatform::run(AppHandler &app)
{
    app_ = &app;
    app.on_configure(width_, height_);
    dirty_ = true;

    int fd = wl_display_get_fd(display_);
    while (!closed_ && !app.should_quit())
    {
        if (close_requested_)
        {
            close_requested_ = false;
            app.on_close_requested();
        }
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

        while (wl_display_prepare_read(display_) != 0)
            wl_display_dispatch_pending(display_);
        if (wl_display_flush(display_) < 0 && errno != EAGAIN)
        {
            wl_display_cancel_read(display_);
            logx::error("Wayland connection lost");
            break;
        }

        int timeout = -1;
        int64_t deadline = app.next_deadline_ms();
        if (deadline >= 0)
        {
            timeout = (int)std::clamp<int64_t>(deadline - now_ms(), 0, 60000);
        }
        if (dirty_ && !frame_cb_)
        {
            timeout = 0;
        }

        pollfd fds[2] = {{fd, POLLIN, 0}, {wake_fd_, POLLIN, 0}};
        int n = poll(fds, 2, timeout);
        if (n < 0 && errno != EINTR)
        {
            wl_display_cancel_read(display_);
            break;
        }
        if (n > 0 && (fds[0].revents & POLLIN))
        {
            if (wl_display_read_events(display_) < 0)
            {
                logx::error("Wayland connection lost");
                break;
            }
        }
        else
        {
            wl_display_cancel_read(display_);
        }
        if (n > 0 && (fds[0].revents & (POLLERR | POLLHUP)))
        {
            logx::error("Wayland connection closed");
            break;
        }
        if (n > 0 && (fds[1].revents & POLLIN))
        {
            uint64_t v;
            if (read(wake_fd_, &v, sizeof v) < 0)
            {
            }
        }
        if (wl_display_dispatch_pending(display_) < 0)
        {
            break;
        }
    }
    app_ = nullptr;
}

std::unique_ptr<Platform> make_wayland_platform()
{
    return std::make_unique<WaylandPlatform>();
}
