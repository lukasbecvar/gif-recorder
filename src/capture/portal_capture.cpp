// Wayland screen capture through xdg-desktop-portal (ScreenCast) + PipeWire;
// works on KDE Plasma, GNOME and wlroots compositors (xdg-desktop-portal-wlr)

#include "capture/portal_capture.hpp"
#include "dbus/dbus.hpp"
#include "util.hpp"
#include <dbus/dbus.h>
#include <fcntl.h>
#include <unistd.h>

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include <pipewire/pipewire.h>
#include <spa/param/video/format-utils.h>
#include <spa/param/video/type-info.h>
#include <spa/debug/types.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <atomic>
#include <cstring>
#include <mutex>
#include <thread>

namespace
{
    constexpr uint32_t kSourceMonitor = 1;
    constexpr uint32_t kCursorHidden = 1, kCursorEmbedded = 2;

    class PortalCapture final : public Capture
    {
        public:
            ~PortalCapture() override { stop(); }

            void start(const CaptureTarget &target, ReadyFn ready) override
            {
                target_ = target;
                ready_ = std::move(ready);
                cancel_ = false;
                thread_ = std::thread([this] { negotiate(); });
            }

            bool grab(Image &out) override
            {
                std::lock_guard<std::mutex> lock(frame_mutex_);
                if (!has_frame_)
                {
                    return false;
                }
                out.width = frame_.width;
                out.height = frame_.height;
                out.data = frame_.data; // copy
                return true;
            }

            void stop() override
            {
                cancel_ = true;
                if (thread_.joinable())
                {
                    thread_.join();
                }
                if (loop_)
                {
                    pw_thread_loop_stop(loop_);
                }
                if (stream_)
                {
                    pw_stream_destroy(stream_);
                    stream_ = nullptr;
                }
                if (core_)
                {
                    pw_core_disconnect(core_);
                    core_ = nullptr;
                }
                if (context_)
                {
                    pw_context_destroy(context_);
                    context_ = nullptr;
                }
                if (loop_)
                {
                    pw_thread_loop_destroy(loop_);
                    loop_ = nullptr;
                }
                if (bus_ && !session_.empty())
                {
                    std::string err;
                    DBus::unref(bus_->call("org.freedesktop.portal.Desktop", session_.c_str(), "org.freedesktop.portal.Session", "Close", nullptr, err, 2000));
                }
                session_.clear();
                bus_.reset();
            }

            std::string restore_token() const override { return new_token_; }

        private:
            void fail(const std::string &msg)
            {
                if (!signalled_.exchange(true))
                {
                    logx::error("screencast: %s", msg.c_str());
                    if (ready_)
                    {
                        ready_(false, msg);
                    }
                }
            }

            void succeed()
            {
                if (!signalled_.exchange(true) && ready_)
                {
                    ready_(true, {});
                }
            }

            // ---- portal negotiation (worker thread) ---------------------------------
            void negotiate()
            {
                std::string error;
                bus_ = std::make_unique<DBus>();
                if (!bus_->connect_session(error))
                {
                    return fail(error);
                }

                const char *iface = "org.freedesktop.portal.ScreenCast";
                DValue v;
                uint32_t version = 1, cursor_modes = 0;
                if (!bus_->get_property("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop", iface, "version", v, error))
                {
                    return fail("The ScreenCast portal is not available. Install xdg-desktop-portal and a backend " "for your desktop (-kde, -gnome or -wlr).");
                }
                version = (uint32_t)v.as_int();
                if (bus_->get_property("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop", iface, "AvailableCursorModes", v, error))
                {
                    cursor_modes = (uint32_t)v.as_int();
                }
                logx::debug("ScreenCast portal v%u, cursor modes 0x%x", version, cursor_modes);

                // 1. CreateSession
                DBus::Response resp;
                if (!bus_->portal_request(iface, "CreateSession", nullptr, {{"session_handle_token", bus_->new_token()}}, resp, error, &cancel_))
                {
                    return fail(error);
                }
                if (const DValue *h = resp.results.get("session_handle"))
                {
                    session_ = h->str;
                }
                if (session_.empty())
                {
                    return fail("Portal did not return a session");
                }

                // 2. SelectSources
                DOptions opts = {{"types", kSourceMonitor}, {"multiple", false}};
                uint32_t want = target_.cursor ? kCursorEmbedded : kCursorHidden;
                if (cursor_modes & want)
                {
                    opts.emplace_back("cursor_mode", want);
                }
                else if (cursor_modes & kCursorEmbedded)
                {
                    opts.emplace_back("cursor_mode", kCursorEmbedded);
                }
                if (version >= 4)
                {
                    opts.emplace_back("persist_mode", (uint32_t)2);
                    if (!target_.restore_token.empty())
                    {
                        opts.emplace_back("restore_token", target_.restore_token);
                    }
                }
                auto session_arg = [this](DBusMessageIter *it)
                {
                    DBus::append_object_path(it, session_);
                };
                if (!bus_->portal_request(iface, "SelectSources", session_arg, opts, resp, error, &cancel_))
                {
                    return fail(error);
                }

                // 3. Start (this is where the user picks a screen)
                if (!bus_->portal_request(iface, "Start", [this](DBusMessageIter *it)
                {
                    DBus::append_object_path(it, session_);
                    DBus::append_string(it, "");
                }, {}, resp, error, &cancel_))
                {
                    return fail(error);
                }
                if (const DValue *t = resp.results.get("restore_token"))
                {
                    new_token_ = t->str;
                }
                const DValue *streams = resp.results.get("streams");
                if (!streams || streams->items.empty())
                {
                    return fail("No screen was shared");
                }
                const DValue &stream = streams->items[0];
                if (stream.items.size() < 2)
                {
                    return fail("Malformed stream description");
                }
                node_id_ = (uint32_t)stream.items[0].as_int();
                const DValue &props = stream.items[1];
                if (const DValue *p = props.get("position"); p && p->items.size() == 2)
                {
                    stream_has_pos_ = true;
                    stream_x_ = (int)p->items[0].as_int();
                    stream_y_ = (int)p->items[1].as_int();
                }
                if (const DValue *s = props.get("size"); s && s->items.size() == 2)
                {
                    stream_lw_ = (int)s->items[0].as_int();
                    stream_lh_ = (int)s->items[1].as_int();
                }
                logx::debug("stream node %u, position %s %d,%d, logical size %dx%d", node_id_, stream_has_pos_ ? "yes" : "no", stream_x_, stream_y_, stream_lw_, stream_lh_);

                // 4. OpenPipeWireRemote
                DBusMessage *reply = bus_->call("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop", iface, "OpenPipeWireRemote", [this](DBusMessageIter *it)
                {
                    DBus::append_object_path(it, session_);
                    DBus::append_options(it, {});
                }, error);
                if (!reply)
                {
                    return fail(error);
                }
                std::vector<DValue> args;
                DBus::parse_message(reply, args);
                DBus::unref(reply);
                int fd = args.empty() ? -1 : (int)args[0].i;
                if (fd < 0)
                {
                    return fail("Portal did not hand out a PipeWire connection");
                }

                if (cancel_)
                {
                    close(fd);
                    return;
                }
                if (!connect_pipewire(fd, error))
                {
                    return fail(error);
                }
            }

            // ---- PipeWire -------------------------------------------------------------
            bool connect_pipewire(int fd, std::string &error)
            {
                static std::once_flag once;
                std::call_once(once, [] { pw_init(nullptr, nullptr); });

                loop_ = pw_thread_loop_new("gifrec-pw", nullptr);
                context_ = pw_context_new(pw_thread_loop_get_loop(loop_), nullptr, 0);
                if (!loop_ || !context_ || pw_thread_loop_start(loop_) < 0)
                {
                    close(fd);
                    error = "Could not start the PipeWire loop";
                    return false;
                }
                pw_thread_loop_lock(loop_);
                core_ = pw_context_connect_fd(context_, fd, nullptr, 0);
                if (!core_)
                {
                    pw_thread_loop_unlock(loop_);
                    error = "Could not connect to PipeWire";
                    return false;
                }
                stream_ = pw_stream_new(core_, "gif-recorder", pw_properties_new(PW_KEY_MEDIA_TYPE, "Video", PW_KEY_MEDIA_CATEGORY, "Capture", PW_KEY_MEDIA_ROLE, "Screen", nullptr));
                static const pw_stream_events events = []
                {
                    pw_stream_events e{};
                    e.version = PW_VERSION_STREAM_EVENTS;
                    e.state_changed = [](void *d, pw_stream_state, pw_stream_state state, const char *err)
                    {
                        static_cast<PortalCapture *>(d)->on_state(state, err);
                    };
                    e.param_changed = [](void *d, uint32_t id, const spa_pod *param)
                    {
                        static_cast<PortalCapture *>(d)->on_param(id, param);
                    };
                    e.process = [](void *d)
                    {
                        static_cast<PortalCapture *>(d)->on_process();
                    };
                    return e;
                }();
                pw_stream_add_listener(stream_, &listener_, &events, this);

                uint8_t buf[1024];
                spa_pod_builder b = SPA_POD_BUILDER_INIT(buf, sizeof buf);
                spa_rectangle def_size{1920, 1080}, min_size{1, 1}, max_size{16384, 16384};
                spa_fraction def_rate{0, 1}, min_rate{0, 1}, max_rate{1000, 1};
                const spa_pod *params[1];
                params[0] = (const spa_pod *)spa_pod_builder_add_object(&b, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat, SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video), SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw), SPA_FORMAT_VIDEO_format, SPA_POD_CHOICE_ENUM_Id(5, SPA_VIDEO_FORMAT_BGRx, SPA_VIDEO_FORMAT_BGRx, SPA_VIDEO_FORMAT_BGRA, SPA_VIDEO_FORMAT_RGBx, SPA_VIDEO_FORMAT_RGBA), SPA_FORMAT_VIDEO_size, SPA_POD_CHOICE_RANGE_Rectangle(&def_size, &min_size, &max_size), SPA_FORMAT_VIDEO_framerate, SPA_POD_CHOICE_RANGE_Fraction(&def_rate, &min_rate, &max_rate));

                int res = pw_stream_connect(stream_, PW_DIRECTION_INPUT, node_id_, (pw_stream_flags)(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS), params, 1);
                pw_thread_loop_unlock(loop_);
                if (res < 0)
                {
                    error = strprintf("Could not connect to the screen stream: %s", strerror(-res));
                    return false;
                }
                return true;
            }

            void on_state(pw_stream_state state, const char *err)
            {
                logx::debug("pipewire stream state: %s", pw_stream_state_as_string(state));
                if (state == PW_STREAM_STATE_ERROR)
                {
                    fail(strprintf("PipeWire stream error: %s", err ? err : "?"));
                }
                if (state == PW_STREAM_STATE_UNCONNECTED && !signalled_)
                {
                    fail("The screen stream was closed");
                }
            }

            void on_param(uint32_t id, const spa_pod *param)
            {
                if (!param || id != SPA_PARAM_Format)
                {
                    return;
                }
                spa_video_info_raw info{};
                if (spa_format_video_raw_parse(param, &info) < 0)
                {
                    return;
                }
                format_ = info.format;
                stream_w_ = (int)info.size.width;
                stream_h_ = (int)info.size.height;
                logx::debug("pipewire format %s %dx%d", spa_debug_type_find_short_name(spa_type_video_format, format_), stream_w_, stream_h_);
                if (!compute_crop())
                {
                    return;
                }

                uint8_t buf[512];
                spa_pod_builder b = SPA_POD_BUILDER_INIT(buf, sizeof buf);
                const spa_pod *params[2];
                params[0] = (const spa_pod *)spa_pod_builder_add_object(&b, SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers, SPA_PARAM_BUFFERS_dataType, SPA_POD_CHOICE_FLAGS_Int((1 << SPA_DATA_MemPtr) | (1 << SPA_DATA_MemFd)));
                params[1] = (const spa_pod *)spa_pod_builder_add_object(&b, SPA_TYPE_OBJECT_ParamMeta, SPA_PARAM_Meta, SPA_PARAM_META_type, SPA_POD_Id(SPA_META_Header), SPA_PARAM_META_size, SPA_POD_Int(sizeof(spa_meta_header)));
                pw_stream_update_params(stream_, params, 2);
            }

            // maps the recording region (overlay logical coords) to stream pixels
            bool compute_crop()
            {
                const Rect &r = target_.region;
                int lw = stream_lw_ > 0 ? stream_lw_ : target_.overlay_width;
                int lh = stream_lh_ > 0 ? stream_lh_ : target_.overlay_height;
                if (lw <= 0 || lh <= 0)
                {
                    lw = stream_w_;
                    lh = stream_h_;
                }
                double sx = (double)stream_w_ / lw, sy = (double)stream_h_ / lh;

                double gx = r.x, gy = r.y; // region relative to the stream's top-left (logical)
                if (stream_has_pos_ && target_.has_output_position)
                {
                    gx += target_.output_x - stream_x_;
                    gy += target_.output_y - stream_y_;
                }
                else if (stream_lw_ > 0 && (stream_lw_ != target_.overlay_width || stream_lh_ != target_.overlay_height))
                {
                    fail("Please share the screen that shows the recording frame.");
                    return false;
                }
                if (gx < -1 || gy < -1 || gx + r.w > lw + 1 || gy + r.h > lh + 1)
                {
                    fail("The shared screen does not contain the recording area. Please share the screen that shows "
                         "the recording frame.");
                    return false;
                }
                Rect crop{(int)std::lround(gx * sx), (int)std::lround(gy * sy), (int)std::lround(r.w * sx), (int)std::lround(r.h * sy)};
                crop = crop.intersect({0, 0, stream_w_, stream_h_});
                if (crop.empty())
                {
                    fail("Empty recording area");
                    return false;
                }
                crop_ = crop;
                logx::debug("crop %d,%d %dx%d (scale %.3f)", crop.x, crop.y, crop.w, crop.h, sx);
                return true;
            }

            void on_process()
            {
                pw_buffer *b = nullptr;
                // only the newest buffer is interesting
                while (pw_buffer *next = pw_stream_dequeue_buffer(stream_))
                {
                    if (b)
                    {
                        pw_stream_queue_buffer(stream_, b);
                    }
                    b = next;
                }
                if (!b)
                {
                    return;
                }
                spa_buffer *buf = b->buffer;
                spa_data &d = buf->datas[0];
                auto *header = (spa_meta_header *)spa_buffer_find_meta_data(buf, SPA_META_Header, sizeof(spa_meta_header));
                bool corrupted = (header && (header->flags & SPA_META_HEADER_FLAG_CORRUPTED)) || (d.chunk->flags & SPA_CHUNK_FLAG_CORRUPTED);
                if (d.data && d.chunk->size > 0 && !corrupted && !crop_.empty())
                {
                    int stride = d.chunk->stride > 0 ? d.chunk->stride : stream_w_ * 4;
                    const uint8_t *src = (const uint8_t *)d.data + d.chunk->offset;
                    bool swap = format_ == SPA_VIDEO_FORMAT_RGBx || format_ == SPA_VIDEO_FORMAT_RGBA;
                    Rect c = crop_.intersect({0, 0, stream_w_, stream_h_});
                    {
                        std::lock_guard<std::mutex> lock(frame_mutex_);
                        frame_.resize(crop_.w, crop_.h);
                        if (c.w != crop_.w || c.h != crop_.h)
                        {
                            std::fill(frame_.data.begin(), frame_.data.end(), 0);
                        }
                        for (int y = 0; y < c.h; y++)
                        {
                            const uint8_t *s = src + (size_t)(c.y + y) * stride + (size_t)c.x * 4;
                            uint8_t *o = frame_.data.data() + (size_t)y * crop_.w * 4;
                            if (!swap)
                            {
                                memcpy(o, s, (size_t)c.w * 4);
                                for (int x = 0; x < c.w; x++)
                                    o[x * 4 + 3] = 255;
                            }
                            else
                            {
                                for (int x = 0; x < c.w; x++)
                                {
                                    o[x * 4 + 0] = s[x * 4 + 2];
                                    o[x * 4 + 1] = s[x * 4 + 1];
                                    o[x * 4 + 2] = s[x * 4 + 0];
                                    o[x * 4 + 3] = 255;
                                }
                            }
                        }
                        has_frame_ = true;
                    }
                    succeed();
                }
                else if (!d.data && d.type == SPA_DATA_DmaBuf && !warned_dmabuf_)
                {
                    warned_dmabuf_ = true;
                    fail("The compositor only offers DMA-BUF frames, which are not supported yet.");
                }
                pw_stream_queue_buffer(stream_, b);
            }

            CaptureTarget target_;
            ReadyFn ready_;
            std::thread thread_;
            std::atomic<bool> cancel_{false}, signalled_{false};
            std::unique_ptr<DBus> bus_;
            std::string session_, new_token_;
            uint32_t node_id_ = 0;
            bool stream_has_pos_ = false;
            int stream_x_ = 0, stream_y_ = 0, stream_lw_ = 0, stream_lh_ = 0;

            pw_thread_loop *loop_ = nullptr;
            pw_context *context_ = nullptr;
            pw_core *core_ = nullptr;
            pw_stream *stream_ = nullptr;
            spa_hook listener_{};
            uint32_t format_ = 0;
            int stream_w_ = 0, stream_h_ = 0;
            Rect crop_{};
            bool warned_dmabuf_ = false;

            std::mutex frame_mutex_;
            Image frame_;
            bool has_frame_ = false;
    };
} // namespace

std::unique_ptr<Capture> make_portal_capture()
{
    return std::make_unique<PortalCapture>();
}
