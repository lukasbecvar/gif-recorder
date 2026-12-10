#include "app.hpp"
#include "dbus/portal.hpp"
#include "ui/canvas.hpp"
#include "ui/font.hpp"
#include "ui/icon.hpp"
#include "ui/theme.hpp"

#include <sys/stat.h>

#include <cmath>
#include <iterator>

namespace
{
    constexpr int kHeader = (int)theme::header_height;
    constexpr int kBorder = (int)theme::border;
    constexpr int kGrab = 8;    // invisible resize band outside the frame
    constexpr int kEdge = 6;    // resize band inside the frame
    constexpr int kCorner = 18; // corner handles are larger
    constexpr int kMinW = 200, kMinH = 40;
    constexpr int64_t kStartGuardMs = 200; // let the compositor drop the countdown first

    constexpr int EdgeL = 1, EdgeR = 2, EdgeT = 4, EdgeB = 8;

    UiFont &regular()
    {
        return UiFont::regular();
    }

    UiFont &bold()
    {
        return UiFont::bold();
    }

    std::string human_size(long long bytes)
    {
        if (bytes >= 1024LL * 1024)
        {
            return strprintf("%.1f MB", bytes / (1024.0 * 1024.0));
        }
        if (bytes >= 1024)
        {
            return strprintf("%lld KB", bytes / 1024);
        }
        return strprintf("%lld B", bytes);
    }

    // shortens text from the left ("…/Videos/gifs") until it fits
    std::string elide_left(UiFont &f, double size, const std::string &s, double max_w)
    {
        if (Canvas::measure(f, size, s) <= max_w)
        {
            return s;
        }
        std::string t = s;
        while (!t.empty())
        {
            size_t i = 0;
            utf8_next(t, i);
            t.erase(0, i);
            std::string cand = "…" + t;
            if (Canvas::measure(f, size, cand) <= max_w)
            {
                return cand;
            }
        }
        return "…";
    }

    std::vector<std::string> wrap(UiFont &f, double size, const std::string &text, double max_w, size_t max_lines)
    {
        std::vector<std::string> lines;
        std::string line, word;
        auto flush_word = [&]
        {
            if (word.empty())
            {
                return;
            }
            std::string cand = line.empty() ? word : line + " " + word;
            if (Canvas::measure(f, size, cand) <= max_w || line.empty())
            {
                line = cand;
            }
            else
            {
                lines.push_back(line);
                line = word;
            }
            word.clear();
        };
        for (char ch : text)
        {
            if (ch == ' ' || ch == '\n')
            {
                flush_word();
                if (ch == '\n')
                {
                    lines.push_back(line);
                    line.clear();
                }
            }
            else
            {
                word += ch;
            }
        }
        flush_word();
        if (!line.empty())
        {
            lines.push_back(line);
        }
        if (lines.size() > max_lines)
        {
            lines.resize(max_lines);
            lines.back() += "…";
        }
        for (auto &l : lines)
            while (Canvas::measure(f, size, l) > max_w && l.size() > 1)
            {
                l.pop_back();
                while (!l.empty() && ((unsigned char)l.back() & 0xC0) == 0x80)
                    l.pop_back();
            }
        return lines;
    }

    int index_of(const int *values, int n, int v)
    {
        int best = 0;
        for (int i = 0; i < n; i++)
            if (std::abs(values[i] - v) < std::abs(values[best] - v))
            {
                best = i;
            }
        return best;
    }
} // namespace

// ===========================================================================
// Construction / commands
// ===========================================================================
App::App(Platform &platform, Config &config, MainQueue &queue): platform_(platform), config_(config), queue_(queue), recorder_(queue)
{
    has_ffmpeg_ = !find_program("ffmpeg").empty();
    region_ = config_.region;
    if (!has_ffmpeg_ && format_needs_ffmpeg(config_.format))
    {
        config_.format = OutputFormat::Gif;
    }
}

App::~App()
{
    recorder_.cancel();
}

void App::command(const std::string &cmd)
{
    if (!configured_)
    {
        pending_command_ = cmd;
        return;
    }
    logx::debug("command: %s", cmd.c_str());
    if (cmd == "start")
    {
        if (state_ == State::Idle)
        {
            start_recording();
        }
    }
    else if (cmd == "stop")
    {
        if (state_ != State::Idle && state_ != State::Encoding)
        {
            stop_recording();
        }
    }
    else if (cmd == "toggle")
    {
        toggle_recording();
    }
    else if (cmd == "quit")
    {
        request_quit();
    }
}

void App::save_config()
{
    config_.region = region_;
    if (!config_.save())
    {
        logx::warn("Could not save the configuration");
    }
}

void App::redraw()
{
    platform_.request_redraw();
}

// ===========================================================================
// Recording flow
// ===========================================================================
void App::toggle_recording()
{
    if (state_ == State::Idle)
    {
        start_recording();
    }
    else if (state_ != State::Encoding)
    {
        stop_recording();
    }
}

void App::start_recording()
{
    if (state_ != State::Idle)
    {
        return;
    }
    set_popup(Popup::None);
    toast_.visible = false;
    save_config();

    OutputInfo out = platform_.output();
    CaptureTarget t;
    t.region = region_;
    t.overlay_width = out.width;
    t.overlay_height = out.height;
    t.has_output_position = out.has_position;
    t.output_x = out.x;
    t.output_y = out.y;
    t.cursor = config_.capture_cursor;
    t.restore_token = config_.restore_token;

    state_ = State::Preparing;
    spinner_start_ = now_ms();
    recorder_.prepare(platform_.make_capture(), t, [this](bool ok, const std::string &error) { on_capture_ready(ok, error); });
    redraw();
}

void App::on_capture_ready(bool ok, const std::string &error)
{
    if (state_ != State::Preparing)
    {
        return;
    }
    if (!ok)
    {
        recorder_.cancel();
        state_ = State::Idle;
        if (error.find("Cancelled") == std::string::npos)
        {
            show_toast(error, true);
        }
        // a remembered screen choice may be the cause (e.g. the wrong monitor
        // was shared): forget it so the portal asks again next time
        if (!config_.restore_token.empty())
        {
            config_.restore_token.clear();
            save_config();
        }
        if (quit_after_save_)
        {
            quit_now_ = true;
        }
        redraw();
        return;
    }
    std::string token = recorder_.restore_token();
    if (!token.empty() && token != config_.restore_token)
    {
        config_.restore_token = token;
        save_config();
    }
    state_ = State::Countdown;
    countdown_end_ = now_ms() + (int64_t)config_.delay * 1000;
    countdown_shown_ = -1;
    redraw();
}

void App::stop_recording()
{
    if (state_ == State::Preparing || state_ == State::Countdown)
    {
        cancel_recording();
        return;
    }
    if (state_ != State::Recording)
    {
        return;
    }
    state_ = State::Encoding;
    spinner_start_ = now_ms();
    last_progress_ = -1;
    recorder_.finish([this](const EncodeWorker::Result &r) { on_saved(r); });
    redraw();
}

void App::cancel_recording()
{
    recorder_.cancel();
    state_ = State::Idle;
    if (quit_after_save_)
    {
        quit_now_ = true;
    }
    redraw();
}

void App::on_saved(const EncodeWorker::Result &r)
{
    state_ = State::Idle;
    if (r.ok)
    {
        struct stat st{};
        long long size = stat(r.path.c_str(), &st) == 0 ? (long long)st.st_size : 0;
        logx::info("Saved %s (%s)", r.path.c_str(), human_size(size).c_str());
        show_toast(strprintf("Saved %s (%s)", file_name(r.path).c_str(), human_size(size).c_str()), false, r.path);
        if (config_.open_folder)
        {
            portal::show_in_file_manager(r.path);
        }
    }
    else if (!r.cancelled)
    {
        show_toast("Saving failed: " + r.error, true);
    }
    if (quit_after_save_)
    {
        quit_now_ = true;
    }
    redraw();
}

void App::request_quit()
{
    switch (state_)
    {
    case State::Idle:
        save_config();
        quit_now_ = true;
        break;
    case State::Preparing:
    case State::Countdown:
        quit_after_save_ = true;
        cancel_recording();
        save_config();
        break;
    case State::Recording:
        quit_after_save_ = true;
        stop_recording();
        break;
    case State::Encoding: quit_after_save_ = true; break;
    }
}

void App::show_toast(const std::string &text, bool error, const std::string &file)
{
    toast_.visible = true;
    toast_.error = error;
    toast_.text = text;
    toast_.file = file;
    toast_.expires = now_ms() + (error ? 15000 : 8000);
    if (error)
    {
        logx::error("%s", text.c_str());
    }
    redraw();
}

void App::set_popup(Popup p)
{
    if (popup_ == p)
    {
        return;
    }
    popup_ = p;
    redraw();
}

void App::activate(W id, int index)
{
    switch (id)
    {
    case W::Record:
        if (state_ == State::Idle)
        {
            start_recording();
        }
        else
        {
            stop_recording();
        }
        break;
    case W::FormatArrow: set_popup(popup_ == Popup::FormatMenu ? Popup::None : Popup::FormatMenu); break;
    case W::Menu: set_popup(popup_ == Popup::MainMenu ? Popup::None : Popup::MainMenu); break;
    case W::Close: request_quit(); break;
    case W::FormatItem:
    case W::PrefFormat:
        config_.format = (OutputFormat)index;
        save_config();
        if (id == W::FormatItem)
        {
            set_popup(Popup::None);
        }
        break;
    case W::MenuPreferences: set_popup(Popup::Preferences); break;
    case W::MenuOpenFolder:
        set_popup(Popup::None);
        make_dirs(config_.effective_save_dir());
        portal::open_folder(config_.effective_save_dir());
        break;
    case W::MenuAbout: set_popup(Popup::About); break;
    case W::MenuQuit:
        set_popup(Popup::None);
        request_quit();
        break;
    case W::PrefClose:
    case W::AboutClose: set_popup(Popup::None); break;
    case W::PrefFpsDec:
    case W::PrefFpsInc:
    {
        constexpr int n = std::size(options::kFramerates);
        int i = index_of(options::kFramerates, n, config_.framerate) + (id == W::PrefFpsInc ? 1 : -1);
        config_.framerate = options::kFramerates[std::clamp(i, 0, n - 1)];
        save_config();
        break;
    }
    case W::PrefDelayDec:
    case W::PrefDelayInc:
        config_.delay = std::clamp(config_.delay + (id == W::PrefDelayInc ? 1 : -1), 0, options::kMaxDelay);
        save_config();
        break;
    case W::PrefScaleDec:
    case W::PrefScaleInc:
    {
        constexpr int n = std::size(options::kScales);
        int i = index_of(options::kScales, n, config_.scale_percent) + (id == W::PrefScaleInc ? 1 : -1);
        config_.scale_percent = options::kScales[std::clamp(i, 0, n - 1)];
        save_config();
        break;
    }
    case W::PrefCursor:
        config_.capture_cursor = !config_.capture_cursor;
        save_config();
        break;
    case W::PrefOpenFolder:
        config_.open_folder = !config_.open_folder;
        save_config();
        break;
    case W::PrefChangeDir:
    {
        MainQueue *q = &queue_;
        portal::choose_folder_async(config_.effective_save_dir(), [this, q](std::string path)
        {
            q->post([this, path]
            {
                if (path.empty())
                {
                    return;
                }
                config_.save_dir = path;
                save_config();
                redraw();
            });
        });
        break;
    }
    case W::ToastShow:
        if (!toast_.file.empty())
        {
            portal::show_in_file_manager(toast_.file);
        }
        toast_.visible = false;
        break;
    case W::ToastClose: toast_.visible = false; break;
    case W::None:
    case W::Panel: break;
    }
    redraw();
}

// ===========================================================================
// Platform callbacks
// ===========================================================================
void App::on_configure(int width, int height)
{
    bool first = !configured_;
    screen_w_ = width;
    screen_h_ = height;
    if (region_.empty())
    {
        int w = std::min(640, width - 80), h = std::min(400, height - 160);
        region_ = {(width - w) / 2, (height - h) / 2, w, h};
    }
    clamp_region();
    configured_ = true;
    redraw();
    if (first && !pending_command_.empty())
    {
        std::string cmd;
        cmd.swap(pending_command_);
        command(cmd);
    }
}

void App::on_pointer_motion(double x, double y)
{
    px_ = x;
    py_ = y;
    if (drag_ == Drag::Move)
    {
        region_.x = drag_start_.x + (int)std::lround(x - drag_x_);
        region_.y = drag_start_.y + (int)std::lround(y - drag_y_);
        clamp_region();
        redraw();
    }
    else if (drag_ == Drag::Resize)
    {
        Rect r = drag_start_;
        int dx = (int)std::lround(x - drag_x_), dy = (int)std::lround(y - drag_y_);
        if (drag_edges_ & EdgeL)
        {
            int nx = std::clamp(r.x + dx, 0, r.right() - kMinW);
            r.w = r.right() - nx;
            r.x = nx;
        }
        if (drag_edges_ & EdgeR)
        {
            r.w = std::clamp(r.w + dx, kMinW, screen_w_ - r.x);
        }
        if (drag_edges_ & EdgeT)
        {
            int ny = std::clamp(r.y + dy, 0, r.bottom() - kMinH);
            r.h = r.bottom() - ny;
            r.y = ny;
        }
        if (drag_edges_ & EdgeB)
        {
            r.h = std::clamp(r.h + dy, kMinH, screen_h_ - r.y);
        }
        region_ = r;
        clamp_region();
        redraw();
    }
    else
    {
        build(nullptr);
        const Hit *h = hit_at(x, y);
        W id = h && h->enabled ? h->id : W::None;
        int idx = h ? h->index : 0;
        if (id == W::Panel)
        {
            id = W::None;
        }
        if (id != hover_ || idx != hover_index_)
        {
            hover_ = id;
            hover_index_ = idx;
            redraw();
        }
    }
    update_cursor();
}

void App::on_pointer_leave()
{
    px_ = py_ = -1;
    if (hover_ != W::None)
    {
        hover_ = W::None;
        redraw();
    }
    update_cursor();
}

void App::on_pointer_button(int button, bool is_pressed)
{
    build(nullptr);
    if (button != 1)
    {
        if (is_pressed && button == 3 && state_ == State::Idle && header_.contains(px_, py_) && !hit_at(px_, py_))
        {
            set_popup(Popup::MainMenu);
        }
        return;
    }
    if (is_pressed)
    {
        const Hit *h = hit_at(px_, py_);
        bool in_popup = h && popup_rect_.contains(px_, py_);
        if ((popup_ == Popup::FormatMenu || popup_ == Popup::MainMenu) && !in_popup)
        {
            bool toggler = h && (h->id == W::FormatArrow || h->id == W::Menu);
            set_popup(Popup::None);
            if (!toggler)
            {
                return;
            }
        }
        if (h && h->id == W::Panel)
        {
            return;
        }
        if (h)
        {
            if (h->enabled)
            {
                pressed_ = h->id;
                pressed_index_ = h->index;
                hover_ = h->id;
                hover_index_ = h->index;
                redraw();
            }
            return;
        }
        if (state_ != State::Idle)
        {
            return;
        }
        int edges = edge_at(px_, py_);
        if (edges)
        {
            drag_ = Drag::Resize;
            drag_edges_ = edges;
        }
        else if (header_.contains(px_, py_))
        {
            drag_ = Drag::Move;
        }
        else
        {
            return;
        }
        drag_x_ = px_;
        drag_y_ = py_;
        drag_start_ = region_;
        set_popup(popup_ == Popup::Preferences || popup_ == Popup::About ? popup_ : Popup::None);
        update_cursor();
        return;
    }

    // release
    if (pressed_ != W::None)
    {
        W id = pressed_;
        int idx = pressed_index_;
        pressed_ = W::None;
        const Hit *h = hit_at(px_, py_);
        if (h && h->id == id && h->index == idx && h->enabled)
        {
            activate(id, idx);
        }
        redraw();
    }
    if (drag_ != Drag::None)
    {
        drag_ = Drag::None;
        save_config();
        redraw();
    }
    update_cursor();
}

void App::on_scroll(double) {}

void App::on_close_requested()
{
    request_quit();
}

void App::on_key(int code, bool is_pressed, unsigned mods)
{
    if (!is_pressed)
    {
        return;
    }
    if (code == keys::Esc)
    {
        if (popup_ != Popup::None)
        {
            set_popup(Popup::None);
        }
        else if (toast_.visible)
        {
            toast_.visible = false;
        }
        else if (state_ != State::Idle && state_ != State::Encoding)
        {
            stop_recording();
        }
        redraw();
    }
    else if (code == keys::R)
    {
        toggle_recording();
    }
    else if (code == keys::Enter && state_ == State::Idle && popup_ == Popup::None)
    {
        start_recording();
    }
    else if (code == keys::Q && (mods & keys::ModCtrl))
    {
        request_quit();
    }
}

int64_t App::next_deadline_ms()
{
    int64_t now = now_ms();
    int64_t d = -1;
    auto take = [&d](int64_t t)
    {
        if (t >= 0 && (d < 0 || t < d))
        {
            d = t;
        }
    };
    switch (state_)
    {
    case State::Countdown:
    {
        int64_t left = countdown_end_ - now;
        take(left <= 0 ? now : countdown_end_ - (left - 1) / 1000 * 1000);
        break;
    }
    case State::Recording:
    {
        take(recorder_.next_deadline());
        int64_t el = recorder_.elapsed_ms();
        take(now + (1000 - el % 1000));
        break;
    }
    case State::Preparing:
    case State::Encoding: take(now + 80); break;
    case State::Idle: break;
    }
    if (toast_.visible)
    {
        take(toast_.expires);
    }
    return d;
}

void App::on_tick()
{
    queue_.drain();
    int64_t now = now_ms();

    if (state_ == State::Countdown)
    {
        if (now >= countdown_end_)
        {
            std::string error;
            if (!recorder_.begin(config_, now + kStartGuardMs, error))
            {
                recorder_.cancel();
                state_ = State::Idle;
                show_toast(error, true);
            }
            else
            {
                state_ = State::Recording;
                last_label_second_ = -1;
            }
            redraw();
        }
        else
        {
            int left = (int)((countdown_end_ - now + 999) / 1000);
            if (left != countdown_shown_)
            {
                redraw();
            }
        }
    }
    if (state_ == State::Recording)
    {
        recorder_.tick();
        int64_t sec = recorder_.elapsed_ms() / 1000;
        if (sec != last_label_second_)
        {
            last_label_second_ = sec;
            redraw();
        }
    }
    if (state_ == State::Preparing || state_ == State::Encoding)
    {
        redraw(); // spinner (throttled by deadline)
    }
    if (toast_.visible && now >= toast_.expires)
    {
        toast_.visible = false;
        redraw();
    }
}

// ===========================================================================
// Geometry
// ===========================================================================
void App::clamp_region()
{
    if (screen_w_ <= 0 || screen_h_ <= 0)
    {
        return;
    }
    int max_w = std::max(kMinW, screen_w_);
    int max_h = std::max(kMinH, screen_h_ - kHeader);
    region_.w = std::clamp(region_.w, kMinW, max_w);
    region_.h = std::clamp(region_.h, kMinH, max_h);
    region_.x = std::clamp(region_.x, 0, std::max(0, screen_w_ - region_.w));
    region_.y = std::clamp(region_.y, 0, std::max(0, screen_h_ - region_.h));
    if (region_.y < kHeader) // header goes below the area: keep it on screen
    {
        region_.y = std::min(region_.y, std::max(0, screen_h_ - kHeader - region_.h));
    }
}

void App::compute_frame()
{
    const Rect &r = region_;
    header_on_top_ = r.y >= kHeader;
    if (header_on_top_)
    {
        outer_ = {r.x - kBorder, r.y - kHeader, r.w + 2 * kBorder, r.h + kHeader + kBorder};
        header_ = {outer_.x, outer_.y, outer_.w, kHeader};
    }
    else
    {
        outer_ = {r.x - kBorder, r.y - kBorder, r.w + 2 * kBorder, r.h + kHeader + kBorder};
        header_ = {outer_.x, r.bottom(), outer_.w, kHeader};
    }
}

Rect App::dialog_rect(int w, int h) const
{
    int x = region_.x + (region_.w - w) / 2;
    int y = region_.y + (region_.h - h) / 2;
    x = std::clamp(x, 8, std::max(8, screen_w_ - w - 8));
    y = std::clamp(y, 8, std::max(8, screen_h_ - h - 8));
    return {x, y, w, h};
}

Rect App::popup_rect(const Rect &anchor, int w, int h, bool align_right) const
{
    int x = align_right ? anchor.right() - w : anchor.x;
    int y = header_on_top_ ? header_.bottom() + 4 : header_.y - 4 - h;
    x = std::clamp(x, 4, std::max(4, screen_w_ - w - 4));
    y = std::clamp(y, 4, std::max(4, screen_h_ - h - 4));
    return {x, y, w, h};
}

int App::edge_at(double x, double y) const
{
    const Rect &o = outer_;
    if (!o.inflated(kGrab).contains(x, y))
    {
        return 0;
    }
    bool l = x < o.x + kEdge, r = x >= o.right() - kEdge;
    bool t = y < o.y + kEdge, b = y >= o.bottom() - kEdge;
    int e = 0;
    if (l || r)
    {
        e |= l ? EdgeL : EdgeR;
        if (y < o.y + kCorner)
        {
            e |= EdgeT;
        }
        if (y >= o.bottom() - kCorner)
        {
            e |= EdgeB;
        }
    }
    if (t || b)
    {
        e |= t ? EdgeT : EdgeB;
        if (x < o.x + kCorner)
        {
            e |= EdgeL;
        }
        if (x >= o.right() - kCorner)
        {
            e |= EdgeR;
        }
    }
    return e;
}

const App::Hit *App::hit_at(double x, double y) const
{
    for (auto it = hits_.rbegin(); it != hits_.rend(); ++it)
        if (it->rect.contains(x, y))
        {
            return &*it;
        }
    return nullptr;
}

void App::update_cursor()
{
    CursorKind c = CursorKind::Default;
    int edges = 0;
    if (drag_ == Drag::Move)
    {
        c = CursorKind::Move;
    }
    else if (drag_ == Drag::Resize)
    {
        edges = drag_edges_;
    }
    else if (state_ == State::Idle && px_ >= 0 && !hit_at(px_, py_))
    {
        edges = edge_at(px_, py_);
    }
    if (edges)
    {
        bool l = edges & EdgeL, r = edges & EdgeR, t = edges & EdgeT, b = edges & EdgeB;
        c = t && l ? CursorKind::ResizeNW : t && r ? CursorKind::ResizeNE : b && l ? CursorKind::ResizeSW : b && r ? CursorKind::ResizeSE : t ? CursorKind::ResizeN : b ? CursorKind::ResizeS : l ? CursorKind::ResizeW : CursorKind::ResizeE;
    }
    cursor_ = c;
}

void App::regions(std::vector<Rect> &paint, std::vector<Rect> &input)
{
    build(nullptr);
    auto ring = [this](std::vector<Rect> &out, int m)
    {
        const Rect &o = outer_;
        const Rect &r = region_;
        if (header_on_top_)
        {
            out.push_back({o.x - m, o.y - m, o.w + 2 * m, kHeader + m});
            out.push_back({o.x - m, r.bottom(), o.w + 2 * m, kBorder + m});
        }
        else
        {
            out.push_back({o.x - m, r.bottom(), o.w + 2 * m, kHeader + m});
            out.push_back({o.x - m, o.y - m, o.w + 2 * m, kBorder + m});
        }
        out.push_back({o.x - m, r.y, kBorder + m, r.h});
        out.push_back({r.right(), r.y, kBorder + m, r.h});
    };
    ring(paint, 2);
    ring(input, state_ == State::Idle ? kGrab : 0);
    auto extra = [&](const Rect &r)
    {
        if (r.empty())
        {
            return;
        }
        paint.push_back(r.inflated(3));
        input.push_back(r);
    };
    if (popup_ != Popup::None)
    {
        extra(popup_rect_);
    }
    if (toast_.visible)
    {
        extra(toast_rect_);
    }
    if (state_ == State::Countdown && !bubble_rect_.empty())
    {
        paint.push_back(bubble_rect_.inflated(2));
    }
}

// ===========================================================================
// Painting
// ===========================================================================
void App::paint(Canvas &c)
{
    build(&c);
}

void App::build(Canvas *c)
{
    hits_.clear();
    compute_frame();
    popup_rect_ = toast_rect_ = bubble_rect_ = {};
    build_frame(c);
    build_header(c);
    if (state_ == State::Countdown)
    {
        build_countdown(c);
    }
    if (toast_.visible)
    {
        build_toast(c);
    }
    switch (popup_)
    {
    case Popup::FormatMenu: build_format_menu(c); break;
    case Popup::MainMenu: build_main_menu(c); break;
    case Popup::Preferences: build_preferences(c); break;
    case Popup::About: build_about(c); break;
    case Popup::None: break;
    }
}

void App::add_hit(W id, int index, const Rect &r, bool enabled)
{
    hits_.push_back({id, index, r, enabled});
}

bool App::hovered(W id, int index) const
{
    return hover_ == id && hover_index_ == index;
}

bool App::pressed(W id, int index) const
{
    return pressed_ == id && pressed_index_ == index && hovered(id, index);
}

void App::paint_button(Canvas *c, W id, int index, const Rect &r, Color bg, Color bg_hover, Color bg_pressed, double radius)
{
    if (!c)
    {
        return;
    }
    Color col = pressed(id, index) ? bg_pressed : hovered(id, index) ? bg_hover : bg;
    if (col.a)
    {
        c->fill_rounded(r, radius, col);
    }
}

void App::build_frame(Canvas *c)
{
    if (!c)
    {
        return;
    }
    const Rect &o = outer_;
    const Rect &r = region_;
    double big = theme::radius, small = theme::radius_far;
    double tl = header_on_top_ ? big : small, bl = header_on_top_ ? small : big;

    std::vector<Rect> ring;
    if (header_on_top_)
    {
        ring.push_back({o.x - 2, o.y - 2, o.w + 4, kHeader + 2});
        ring.push_back({o.x - 2, r.bottom(), o.w + 4, kBorder + 2});
    }
    else
    {
        ring.push_back({o.x - 2, r.bottom(), o.w + 4, kHeader + 2});
        ring.push_back({o.x - 2, o.y - 2, o.w + 4, kBorder + 2});
    }
    ring.push_back({o.x - 2, r.y, kBorder + 2, r.h});
    ring.push_back({r.right(), r.y, kBorder + 2, r.h});

    for (const Rect &clip : ring)
    {
        c->set_clip(clip);
        c->fill_rounded(RectF(o.x - 1, o.y - 1, o.w + 2, o.h + 2), tl + 1, tl + 1, bl + 1, bl + 1, theme::outline);
        c->fill_rounded(o, tl, tl, bl, bl, theme::window);
    }
    c->reset_clip();

    // crisp edge around the recording area
    Color edge = state_ == State::Recording ? theme::red : theme::inner_edge;
    int w = state_ == State::Recording ? 2 : 1;
    c->fill_rect(RectF(r.x - w, r.y - w, r.w + 2 * w, w), edge);
    c->fill_rect(RectF(r.x - w, r.bottom(), r.w + 2 * w, w), edge);
    c->fill_rect(RectF(r.x - w, r.y, w, r.h), edge);
    c->fill_rect(RectF(r.right(), r.y, w, r.h), edge);
}

std::string App::record_label() const
{
    switch (state_)
    {
    case State::Idle: return std::string("Record as ") + format_name(config_.format);
    case State::Preparing:
    case State::Countdown: return "Cancel";
    case State::Recording: return "Stop";
    case State::Encoding: return "Saving…";
    }
    return {};
}

std::string App::title_text() const
{
    switch (state_)
    {
    case State::Idle: return "GIF Recorder";
    case State::Preparing: return "Waiting for screen…";
    case State::Countdown:
    {
        int left = (int)std::max<int64_t>(1, (countdown_end_ - now_ms() + 999) / 1000);
        return strprintf("Starting in %d…", left);
    }
    case State::Recording: return format_duration(recorder_.elapsed_ms());
    case State::Encoding: return strprintf("Saving… %d %%", (int)std::lround(recorder_.progress() * 100));
    }
    return {};
}

std::string App::subtitle_text() const
{
    switch (state_)
    {
    case State::Idle: return strprintf("%d × %d", region_.w, region_.h);
    case State::Preparing: return "Pick the screen to share";
    case State::Countdown: return "Esc to cancel";
    case State::Recording: return strprintf("%s · %d fps · %d frames", format_name(config_.format), config_.framerate, recorder_.frames());
    case State::Encoding: return pretty_path(parent_dir(recorder_.output_path()));
    }
    return {};
}

void App::spinner(Canvas *c, double cx, double cy, double r, Color color)
{
    if (!c)
    {
        return;
    }
    int phase = (int)((now_ms() - spinner_start_) / 80) % 8;
    for (int i = 0; i < 8; i++)
    {
        double a = i * M_PI / 4 - M_PI / 2;
        double alpha = 0.25 + 0.75 * (((i - phase + 8) % 8) / 7.0);
        c->fill_circle(cx + std::cos(a) * r, cy + std::sin(a) * r, r * 0.28, color.alpha(alpha));
    }
}

void App::build_header(Canvas *c)
{
    const Rect &h = header_;
    const int pad = 7, bh = 32;
    const int by = h.y + (kHeader - bh) / 2;

    // right side buttons
    close_btn_ = {h.right() - pad - bh, by, bh, bh};
    menu_btn_ = {close_btn_.x - 4 - bh, by, bh, bh};

    // record (split) button
    std::string label = record_label();
    double text_w = Canvas::measure(bold(), theme::font_ui, label);
    int arrow_w = state_ == State::Idle ? 26 : 0;
    int full_w = (int)std::ceil(12 + 12 + 8 + text_w + 14);
    int avail = menu_btn_.x - 8 - (h.x + pad) - arrow_w;
    bool compact = full_w > avail;
    int rec_w = compact ? 40 : full_w;
    record_btn_ = {h.x + pad, by, rec_w, bh};
    arrow_btn_ = arrow_w ? Rect{record_btn_.right(), by, arrow_w, bh} : Rect{};

    bool rec_enabled = state_ != State::Encoding;
    add_hit(W::Record, 0, record_btn_, rec_enabled);
    if (arrow_w)
    {
        add_hit(W::FormatArrow, 0, arrow_btn_);
    }
    add_hit(W::Menu, 0, menu_btn_, state_ == State::Idle);
    add_hit(W::Close, 0, close_btn_);

    if (!c)
    {
        return;
    }

    // --- record button
    Color bg = theme::button, bg_h = theme::button_hover, bg_p = theme::button_pressed;
    if (state_ == State::Recording)
    {
        bg = theme::red;
        bg_h = theme::red_hover;
        bg_p = theme::red_pressed;
    }
    Color fg = rec_enabled ? theme::text : theme::text_dim;
    if (arrow_w)
    {
        Color cl = pressed(W::Record) ? bg_p : hovered(W::Record) ? bg_h : bg;
        Color ca = pressed(W::FormatArrow) ? bg_p : hovered(W::FormatArrow) || popup_ == Popup::FormatMenu ? bg_h : bg;
        c->fill_rounded(record_btn_, theme::radius_control, 0, 0, theme::radius_control, cl);
        c->fill_rounded(arrow_btn_, 0, theme::radius_control, theme::radius_control, 0, ca);
        c->fill_rect(RectF(arrow_btn_.x, arrow_btn_.y + 6, 1, arrow_btn_.h - 12), theme::window.alpha(0.9));
        double ax = arrow_btn_.x + arrow_btn_.w / 2.0, ay = arrow_btn_.y + arrow_btn_.h / 2.0 + 1;
        c->line(ax - 4, ay - 2, ax, ay + 2, 1.6, theme::text);
        c->line(ax, ay + 2, ax + 4, ay - 2, 1.6, theme::text);
    }
    else
    {
        paint_button(c, W::Record, 0, record_btn_, bg, bg_h, bg_p, theme::radius_control);
        if (state_ == State::Encoding)
        {
            c->fill_rounded(record_btn_, theme::radius_control, theme::button.alpha(0.6));
        }
    }
    double icx = compact ? record_btn_.x + record_btn_.w / 2.0 : record_btn_.x + 12 + 6;
    double icy = record_btn_.y + record_btn_.h / 2.0;
    switch (state_)
    {
    case State::Idle: c->fill_circle(icx, icy, 6, theme::red); break;
    case State::Encoding: spinner(c, icx, icy, 6, theme::text); break;
    default: c->fill_rounded(RectF(icx - 5, icy - 5, 10, 10), 1, theme::text); break;
    }
    if (!compact)
    {
        c->text(bold(), theme::font_ui, icx + 6 + 8, icy, label, fg);
    }

    // --- menu + close (flat)
    paint_button(c, W::Menu, 0, menu_btn_, theme::none, theme::flat_hover, theme::flat_pressed, theme::radius_control);
    if (popup_ == Popup::MainMenu)
    {
        c->fill_rounded(menu_btn_, theme::radius_control, theme::flat_hover);
    }
    Color mc = state_ == State::Idle ? theme::text : theme::text_disabled;
    double mx = menu_btn_.x + menu_btn_.w / 2.0, my = menu_btn_.y + menu_btn_.h / 2.0;
    for (int i = -1; i <= 1; i++)
        c->line(mx - 7, my + i * 5, mx + 7, my + i * 5, 1.8, mc);

    paint_button(c, W::Close, 0, close_btn_, theme::none, theme::red.alpha(0.85), theme::red_pressed, theme::radius_control);
    double cx = close_btn_.x + close_btn_.w / 2.0, cy = close_btn_.y + close_btn_.h / 2.0;
    c->line(cx - 5, cy - 5, cx + 5, cy + 5, 1.8, theme::text);
    c->line(cx - 5, cy + 5, cx + 5, cy - 5, 1.8, theme::text);

    // --- title / subtitle (centred between the button groups)
    double left = (arrow_w ? arrow_btn_.right() : record_btn_.right()) + 10;
    double right = menu_btn_.x - 10;
    double center = h.x + h.w / 2.0;
    std::string title = title_text(), sub = subtitle_text();
    double tw = Canvas::measure(bold(), theme::font_ui, title) + (state_ == State::Recording ? 16 : 0);
    double sw = Canvas::measure(regular(), theme::font_small, sub);
    double half = std::max(tw, sw) / 2;
    if (center - half < left)
    {
        center = left + half;
    }
    if (center + half > right)
    {
        center = right - half;
    }
    if (center - half >= left - 0.5)
    {
        double ty = h.y + kHeader / 2.0 - 7, sy = h.y + kHeader / 2.0 + 9;
        bool show_sub = sw <= right - left;
        if (!show_sub)
        {
            ty = h.y + kHeader / 2.0;
        }
        if (state_ == State::Recording)
        {
            bool blink = (recorder_.elapsed_ms() / 500) % 2 == 0;
            double x0 = center - tw / 2;
            c->fill_circle(x0 + 5, ty, 5, blink ? theme::red : theme::red.alpha(0.35));
            c->text(bold(), theme::font_ui, x0 + 16, ty, title, theme::text);
        }
        else
        {
            if (state_ == State::Preparing)
            {
                spinner(c, center - tw / 2 - 14, ty, 5, theme::text_dim);
            }
            c->text(bold(), theme::font_ui, center, ty, title, theme::text, Align::Center);
        }
        if (show_sub)
        {
            c->text(regular(), theme::font_small, center, sy, sub, theme::text_dim, Align::Center);
        }
    }

    // --- progress bar while saving
    if (state_ == State::Encoding)
    {
        double p = recorder_.progress();
        RectF track(h.x + 10, header_on_top_ ? h.bottom() - 4 : h.y + 1, h.w - 20, 3);
        c->fill_rect(track, theme::track);
        c->fill_rect(RectF(track.x, track.y, std::max(3.0, track.w * p), track.h), theme::blue);
    }
}

void App::build_countdown(Canvas *c)
{
    int left = (int)((countdown_end_ - now_ms() + 999) / 1000);
    countdown_shown_ = left;
    if (left <= 0 || region_.w < 110 || region_.h < 110)
    {
        return;
    }
    double cx = region_.x + region_.w / 2.0, cy = region_.y + region_.h / 2.0;
    bubble_rect_ = RectF(cx - 46, cy - 46, 92, 92).to_rect();
    if (!c)
    {
        return;
    }
    RectF box(cx - 42, cy - 42, 84, 84);
    c->fill_rounded(box, theme::radius_panel, theme::bubble);
    c->stroke_rounded(box, theme::radius_panel, 2, theme::red.alpha(0.9));
    c->text(bold(), 40, cx, cy, std::to_string(left), theme::text, Align::Center);
}

void App::menu_item(Canvas *c, W id, int index, const Rect &r, const std::string &label, const std::string &detail, bool checked, bool enabled)
{
    add_hit(id, index, r, enabled);
    if (!c)
    {
        return;
    }
    if (enabled)
    {
        paint_button(c, id, index, r, theme::none, theme::flat_hover, theme::flat_pressed, theme::radius_control);
    }
    double cy = r.y + r.h / 2.0;
    Color fg = enabled ? theme::text : theme::text_disabled;
    c->text(regular(), theme::font_ui, r.x + 30, cy, label, fg);
    if (!detail.empty())
    {
        c->text(regular(), theme::font_small, r.right() - 10, cy, detail, enabled ? theme::text_dim : theme::text_disabled, Align::Right);
    }
    if (checked)
    {
        double x = r.x + 10, y = cy;
        c->line(x + 1, y, x + 5, y + 4, 1.8, theme::blue_hover);
        c->line(x + 5, y + 4, x + 12, y - 4, 1.8, theme::blue_hover);
    }
}

static void paint_panel(Canvas *c, const Rect &r, double radius)
{
    if (!c)
    {
        return;
    }
    c->fill_rounded(RectF(r.x - 1, r.y - 1, r.w + 2, r.h + 2), radius + 1, theme::popup_outline);
    c->fill_rounded(r, radius, theme::popup);
}

void App::build_format_menu(Canvas *c)
{
    const int item_h = 34, n = 4, w = 230;
    Rect anchor = record_btn_.united(arrow_btn_);
    popup_rect_ = popup_rect(anchor, w, n * item_h + 12, false);
    add_hit(W::Panel, 0, popup_rect_);
    paint_panel(c, popup_rect_, theme::radius_panel);
    for (int i = 0; i < n; i++)
    {
        OutputFormat f = (OutputFormat)i;
        bool needs = format_needs_ffmpeg(f);
        bool enabled = !needs || has_ffmpeg_;
        std::string detail = !needs ? "built-in" : has_ffmpeg_ ? "via ffmpeg" : "needs ffmpeg";
        Rect r{popup_rect_.x + 6, popup_rect_.y + 6 + i * item_h, w - 12, item_h};
        menu_item(c, W::FormatItem, i, r, format_name(f), detail, config_.format == f, enabled);
    }
}

void App::build_main_menu(Canvas *c)
{
    const int item_h = 34, w = 230;
    const int h = 4 * item_h + 9 + 12;
    popup_rect_ = popup_rect(menu_btn_, w, h, true);
    add_hit(W::Panel, 0, popup_rect_);
    paint_panel(c, popup_rect_, theme::radius_panel);
    int x = popup_rect_.x + 6, y = popup_rect_.y + 6, iw = w - 12;
    menu_item(c, W::MenuPreferences, 0, {x, y, iw, item_h}, "Preferences", "", false, true);
    y += item_h;
    menu_item(c, W::MenuOpenFolder, 0, {x, y, iw, item_h}, "Open output folder", "", false, true);
    y += item_h;
    menu_item(c, W::MenuAbout, 0, {x, y, iw, item_h}, "About", "", false, true);
    y += item_h;
    if (c)
    {
        c->fill_rect(RectF(x + 8, y + 4, iw - 16, 1), theme::separator);
    }
    y += 9;
    menu_item(c, W::MenuQuit, 0, {x, y, iw, item_h}, "Quit", "Ctrl+Q", false, true);
}

void App::stepper(Canvas *c, double right, double cy, W dec, W inc, const std::string &value, bool can_dec, bool can_inc)
{
    const int bw = 28, vw = 72;
    Rect rd = RectF(right - bw * 2 - vw, cy - 14, bw, 28).to_rect();
    Rect ri = RectF(right - bw, cy - 14, bw, 28).to_rect();
    add_hit(dec, 0, rd, can_dec);
    add_hit(inc, 0, ri, can_inc);
    if (!c)
    {
        return;
    }
    c->fill_rounded(RectF(rd.x, rd.y, bw * 2 + vw, 28), theme::radius_control, theme::button);
    if (can_dec)
    {
        paint_button(c, dec, 0, rd, theme::none, theme::flat_hover, theme::flat_pressed, theme::radius_control);
    }
    if (can_inc)
    {
        paint_button(c, inc, 0, ri, theme::none, theme::flat_hover, theme::flat_pressed, theme::radius_control);
    }
    double dcx = rd.x + bw / 2.0, icx = ri.x + bw / 2.0;
    c->line(dcx - 5, cy, dcx + 5, cy, 1.8, can_dec ? theme::text : theme::text_disabled);
    c->line(icx - 5, cy, icx + 5, cy, 1.8, can_inc ? theme::text : theme::text_disabled);
    c->line(icx, cy - 5, icx, cy + 5, 1.8, can_inc ? theme::text : theme::text_disabled);
    c->text(regular(), theme::font_ui, rd.right() + vw / 2.0, cy, value, theme::text, Align::Center);
}

void App::toggle(Canvas *c, W id, double right, double cy, bool on)
{
    Rect r = RectF(right - 42, cy - 12, 42, 24).to_rect();
    add_hit(id, 0, r);
    if (!c)
    {
        return;
    }
    Color track = on ? (hovered(id) ? theme::blue_hover : theme::blue) : (hovered(id) ? theme::button_hover : theme::track);
    c->fill_rounded(r, theme::radius_control, track);
    double kx = on ? r.right() - 12 : r.x + 12;
    c->fill_rounded(RectF(kx - 9, cy - 9, 18, 18), 2, theme::text);
}

void App::build_preferences(Canvas *c)
{
    const int w = 460, row = 42, pad = 20;
    const int h = 56 + 26 + row * 5 + 14 + 26 + row * 2 + 34;
    Rect d = dialog_rect(w, h);
    popup_rect_ = d;
    add_hit(W::Panel, 0, d);
    paint_panel(c, d, theme::radius_panel);

    Rect close{d.right() - 12 - 28, d.y + 12, 28, 28};
    add_hit(W::PrefClose, 0, close);
    if (c)
    {
        c->text(bold(), theme::font_title, d.x + pad, d.y + 27, "Preferences", theme::text);
        paint_button(c, W::PrefClose, 0, close, theme::none, theme::flat_hover, theme::flat_pressed, theme::radius_control);
        double cx = close.x + 14, cy = close.y + 14;
        c->line(cx - 4.5, cy - 4.5, cx + 4.5, cy + 4.5, 1.6, theme::text);
        c->line(cx - 4.5, cy + 4.5, cx + 4.5, cy - 4.5, 1.6, theme::text);
    }

    double y = d.y + 56;
    double right = d.right() - pad;
    auto section = [&](const char *title)
    {
        if (c)
        {
            c->text(bold(), theme::font_small, d.x + pad, y + 13, title, theme::text_dim);
            c->fill_rect(RectF(d.x + pad, y + 24, w - 2 * pad, 1), theme::separator);
        }
        y += 26;
    };
    auto label = [&](const char *text)
    {
        if (c)
        {
            c->text(regular(), theme::font_ui, d.x + pad, y + row / 2.0, text, theme::text);
        }
    };

    section("RECORDING");

    label("Output format");
    {
        const int sw = 60, n = 4;
        double x0 = right - sw * n, cy = y + row / 2.0;
        if (c)
        {
            c->fill_rounded(RectF(x0, cy - 14, sw * n, 28), theme::radius_control, theme::button);
        }
        for (int i = 0; i < n; i++)
        {
            OutputFormat f = (OutputFormat)i;
            bool enabled = !format_needs_ffmpeg(f) || has_ffmpeg_;
            Rect r = RectF(x0 + i * sw, cy - 14, sw, 28).to_rect();
            add_hit(W::PrefFormat, i, r, enabled);
            if (!c)
            {
                continue;
            }
            if (config_.format == f)
            {
                c->fill_rounded(r, theme::radius_control, theme::blue);
            }
            else if (enabled)
            {
                paint_button(c, W::PrefFormat, i, r, theme::none, theme::flat_hover, theme::flat_pressed, theme::radius_control);
            }
            c->text(regular(), theme::font_ui, r.x + sw / 2.0, cy, format_name(f), enabled ? theme::text : theme::text_disabled, Align::Center);
        }
    }
    y += row;

    label("Frame rate");
    {
        constexpr int n = std::size(options::kFramerates);
        int i = index_of(options::kFramerates, n, config_.framerate);
        stepper(c, right, y + row / 2.0, W::PrefFpsDec, W::PrefFpsInc, strprintf("%d fps", config_.framerate), i > 0, i < n - 1);
    }
    y += row;

    label("Delay before start");
    stepper(c, right, y + row / 2.0, W::PrefDelayDec, W::PrefDelayInc, config_.delay ? strprintf("%d s", config_.delay) : std::string("Off"), config_.delay > 0, config_.delay < options::kMaxDelay);
    y += row;

    label("Output size");
    {
        constexpr int n = std::size(options::kScales);
        int i = index_of(options::kScales, n, config_.scale_percent);
        stepper(c, right, y + row / 2.0, W::PrefScaleDec, W::PrefScaleInc, strprintf("%d %%", config_.scale_percent), i > 0, i < n - 1);
    }
    y += row;

    label("Capture mouse cursor");
    toggle(c, W::PrefCursor, right, y + row / 2.0, config_.capture_cursor);
    y += row;

    y += 14;
    section("OUTPUT");

    label("Save to");
    {
        double cy = y + row / 2.0;
        Rect btn = RectF(right - 86, cy - 14, 86, 28).to_rect();
        add_hit(W::PrefChangeDir, 0, btn);
        if (c)
        {
            paint_button(c, W::PrefChangeDir, 0, btn, theme::button, theme::button_hover, theme::button_pressed, theme::radius_control);
            c->text(regular(), theme::font_ui, btn.x + btn.w / 2.0, cy, "Change…", theme::text, Align::Center);
            double lx = d.x + pad + Canvas::measure(regular(), theme::font_ui, "Save to") + 16;
            std::string p = elide_left(regular(), theme::font_ui, pretty_path(config_.effective_save_dir()), btn.x - 10 - lx);
            c->text(regular(), theme::font_ui, btn.x - 10, cy, p, theme::text_dim, Align::Right);
        }
    }
    y += row;

    label("Open folder after saving");
    toggle(c, W::PrefOpenFolder, right, y + row / 2.0, config_.open_folder);
    y += row;

    if (c)
    {
        std::string note = has_ffmpeg_ ? "Changes are saved automatically." : "Install ffmpeg to enable APNG, WebM and MP4.";
        c->text(regular(), theme::font_small, d.x + w / 2.0, y + 14, note, theme::text_dim, Align::Center);
    }
}

void App::build_about(Canvas *c)
{
    const int w = 360, h = 268;
    Rect d = dialog_rect(w, h);
    popup_rect_ = d;
    add_hit(W::Panel, 0, d);
    paint_panel(c, d, theme::radius_panel);
    Rect btn{d.x + (w - 110) / 2, d.bottom() - 20 - 32, 110, 32};
    add_hit(W::AboutClose, 0, btn);
    if (!c)
    {
        return;
    }

    paint_app_icon(*c, d.x + w / 2.0 - 34, d.y + 14, 68);

    double cx = d.x + w / 2.0;
    c->text(bold(), 18, cx, d.y + 100, "GIF Recorder", theme::text, Align::Center);
    c->text(regular(), theme::font_small, cx, d.y + 122, "gif-recorder " GIFREC_VERSION, theme::text_dim, Align::Center);
    c->text(regular(), theme::font_ui, cx, d.y + 150, "Record short animated GIFs of your screen.", theme::text, Align::Center);
    c->text(regular(), theme::font_small, cx, d.y + 172, strprintf("Running on %s", platform_.name()), theme::text_dim, Align::Center);
    c->text(regular(), theme::font_small, cx, d.y + 190, "MIT License", theme::text_dim, Align::Center);
    paint_button(c, W::AboutClose, 0, btn, theme::button, theme::button_hover, theme::button_pressed, theme::radius_control);
    c->text(regular(), theme::font_ui, btn.x + btn.w / 2.0, btn.y + 16, "Close", theme::text, Align::Center);
}

void App::build_toast(Canvas *c)
{
    const bool has_file = !toast_.file.empty() && !toast_.error;
    const int w = std::min(520, std::max(280, std::min(screen_w_ - 16, region_.w - 24)));
    const int buttons = (has_file ? 64 + 6 : 0) + 28;
    const double text_w = w - 16 - 26 - buttons - 16;
    auto lines = wrap(regular(), theme::font_ui, toast_.text, text_w, 4);
    const int line_h = 18;
    const int h = std::max(46, (int)lines.size() * line_h + 24);

    int x = region_.x + (region_.w - w) / 2;
    int y;
    if (region_.h >= h + 48)
    {
        y = region_.bottom() - h - 16;
    }
    else if (header_on_top_ && outer_.bottom() + 8 + h <= screen_h_)
    {
        y = outer_.bottom() + 8;
    }
    else
    {
        y = outer_.y - 8 - h;
    }
    x = std::clamp(x, 8, std::max(8, screen_w_ - w - 8));
    y = std::clamp(y, 8, std::max(8, screen_h_ - h - 8));
    toast_rect_ = {x, y, w, h};

    double cy = y + h / 2.0;
    Rect close{x + w - 8 - 28, (int)cy - 14, 28, 28};
    Rect show{close.x - 6 - 64, (int)cy - 14, 64, 28};
    add_hit(W::Panel, 0, toast_rect_);
    if (has_file)
    {
        add_hit(W::ToastShow, 0, show);
    }
    add_hit(W::ToastClose, 0, close);
    if (!c)
    {
        return;
    }

    c->fill_rounded(RectF(x - 1, y - 1, w + 2, h + 2), theme::radius_panel + 1, toast_.error ? theme::red.alpha(0.8) : theme::popup_outline);
    c->fill_rounded(toast_rect_, theme::radius_panel, theme::popup);

    double icx = x + 16 + 9;
    c->fill_rounded(RectF(icx - 9, cy - 9, 18, 18), theme::radius_control, toast_.error ? theme::red : theme::green);
    if (toast_.error)
    {
        c->line(icx, cy - 4.5, icx, cy + 1, 2, theme::text);
        c->fill_circle(icx, cy + 4.5, 1.2, theme::text);
    }
    else
    {
        c->line(icx - 4, cy, icx - 1, cy + 3, 1.8, theme::text);
        c->line(icx - 1, cy + 3, icx + 4.5, cy - 3.5, 1.8, theme::text);
    }
    double ty = cy - (lines.size() - 1) * line_h / 2.0;
    for (size_t i = 0; i < lines.size(); i++)
        c->text(regular(), theme::font_ui, x + 16 + 26, ty + i * line_h, lines[i], theme::text);

    if (has_file)
    {
        paint_button(c, W::ToastShow, 0, show, theme::button, theme::button_hover, theme::button_pressed, theme::radius_control);
        c->text(regular(), theme::font_ui, show.x + show.w / 2.0, cy, "Show", theme::text, Align::Center);
    }
    paint_button(c, W::ToastClose, 0, close, theme::none, theme::flat_hover, theme::flat_pressed, theme::radius_control);
    double ccx = close.x + 14;
    c->line(ccx - 4, cy - 4, ccx + 4, cy + 4, 1.6, theme::text_dim);
    c->line(ccx - 4, cy + 4, ccx + 4, cy - 4, 1.6, theme::text_dim);
}
