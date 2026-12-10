#pragma once

#include "config.hpp"
#include "platform/platform.hpp"
#include "recorder.hpp"
#include "util.hpp"

#include <string>
#include <vector>

#include "ui/canvas.hpp"

class App final : public AppHandler
{
    public:
        App(Platform &platform, Config &config, MainQueue &queue);
        ~App() override;

        // "start", "stop", "toggle", "quit" - from the CLI / control socket
        void command(const std::string &cmd);

        // AppHandler
        void on_configure(int width, int height) override;
        void on_pointer_motion(double x, double y) override;
        void on_pointer_button(int button, bool pressed) override;
        void on_pointer_leave() override;
        void on_scroll(double dy) override;
        void on_key(int code, bool pressed, unsigned mods) override;
        void on_close_requested() override;
        void regions(std::vector<Rect> &paint, std::vector<Rect> &input) override;
        void paint(Canvas &canvas) override;
        CursorKind cursor() const override { return cursor_; }
        int64_t next_deadline_ms() override;
        void on_tick() override;
        bool should_quit() const override { return quit_now_; }

    private:
        enum class State { Idle, Preparing, Countdown, Recording, Encoding };
        enum class Popup { None, FormatMenu, MainMenu, Preferences, About };

        // interactive elements
        enum class W
        {
            None,
            Record,
            FormatArrow,
            Menu,
            Close,
            FormatItem, // + index
            MenuPreferences,
            MenuOpenFolder,
            MenuAbout,
            MenuQuit,
            PrefClose,
            PrefFormat, // + index
            PrefFpsDec,
            PrefFpsInc,
            PrefDelayDec,
            PrefDelayInc,
            PrefScaleDec,
            PrefScaleInc,
            PrefCursor,
            PrefOpenFolder,
            PrefChangeDir,
            AboutClose,
            ToastShow,
            ToastClose,
            Panel, // swallows clicks on popups/dialogs
        };
        struct Hit
        {
            W id;
            int index;
            Rect rect;
            bool enabled;
        };
        struct Toast
        {
            bool visible = false;
            bool error = false;
            std::string text;
            std::string file; // for "Show in folder"
            int64_t expires = 0;
        };

        // actions
        void start_recording();
        void stop_recording();
        void cancel_recording();
        void toggle_recording();
        void request_quit();
        void activate(W id, int index);
        void on_capture_ready(bool ok, const std::string &error);
        void on_saved(const EncodeWorker::Result &r);
        void show_toast(const std::string &text, bool error, const std::string &file = {});
        void set_popup(Popup p);
        void save_config();

        // geometry
        void clamp_region();
        void compute_frame();
        Rect dialog_rect(int w, int h) const;
        Rect popup_rect(const Rect &anchor, int w, int h, bool align_right) const;
        int edge_at(double x, double y) const;
        const Hit *hit_at(double x, double y) const;
        void update_cursor();
        void redraw();

        // layout + painting (canvas == nullptr: only compute geometry and hit areas)
        void build(Canvas *c);
        void build_frame(Canvas *c);
        void build_header(Canvas *c);
        void build_format_menu(Canvas *c);
        void build_main_menu(Canvas *c);
        void build_preferences(Canvas *c);
        void build_about(Canvas *c);
        void build_toast(Canvas *c);
        void build_countdown(Canvas *c);
        void paint_button(Canvas *c, W id, int index, const Rect &r, Color bg, Color bg_hover, Color bg_pressed, double radius);
        void menu_item(Canvas *c, W id, int index, const Rect &r, const std::string &label, const std::string &detail, bool checked, bool enabled);
        void stepper(Canvas *c, double right, double cy, W dec, W inc, const std::string &value, bool can_dec, bool can_inc);
        void toggle(Canvas *c, W id, double right, double cy, bool on);
        void spinner(Canvas *c, double cx, double cy, double r, Color color);
        void add_hit(W id, int index, const Rect &r, bool enabled = true);
        bool hovered(W id, int index = 0) const;
        bool pressed(W id, int index = 0) const;

        std::string record_label() const;
        std::string title_text() const;
        std::string subtitle_text() const;

        Platform &platform_;
        Config &config_;
        MainQueue &queue_;
        Recorder recorder_;

        State state_ = State::Idle;
        Popup popup_ = Popup::None;
        Toast toast_;
        bool has_ffmpeg_ = false;
        bool quit_after_save_ = false;
        bool quit_now_ = false;
        bool configured_ = false;
        std::string pending_command_;

        int screen_w_ = 0, screen_h_ = 0;
        Rect region_{}; // recording area (logical)
        Rect outer_{}, header_{};
        bool header_on_top_ = true;

        int64_t countdown_end_ = 0;
        int countdown_shown_ = -1;
        int64_t record_start_ = 0;
        int64_t last_label_second_ = -1;
        int64_t spinner_start_ = 0;
        double last_progress_ = -1;

        // input state
        double px_ = -1, py_ = -1;
        W hover_ = W::None;
        int hover_index_ = 0;
        W pressed_ = W::None;
        int pressed_index_ = 0;
        enum class Drag { None, Move, Resize } drag_ = Drag::None;
        int drag_edges_ = 0;
        double drag_x_ = 0, drag_y_ = 0;
        Rect drag_start_{};
        CursorKind cursor_ = CursorKind::Default;

        std::vector<Hit> hits_;
        Rect record_btn_{}, arrow_btn_{}, menu_btn_{}, close_btn_{};
        Rect popup_rect_{}, toast_rect_{}, bubble_rect_{};
};
