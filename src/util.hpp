#pragma once

#include <cstdint>
#include <cstdio>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace logx
{
    void set_verbose(bool v);
    bool verbose();
    void debug(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
    void info(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
    void warn(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
    void error(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
}

int64_t now_ms(); // monotonic milliseconds
std::string timestamp_for_filename();

std::string home_dir();
std::string config_dir(); // $XDG_CONFIG_HOME/gif-recorder
std::string runtime_dir(); // $XDG_RUNTIME_DIR or /tmp
std::string default_save_dir(); // XDG videos dir, falls back to $HOME
std::string pretty_path(const std::string &path); // /home/x/Videos -> ~/Videos
std::string file_name(const std::string &path);
std::string parent_dir(const std::string &path);
bool make_dirs(const std::string &path);
bool is_dir(const std::string &path);
std::string uri_to_path(const std::string &uri); // file:///a%20b -> /a b
std::string path_to_uri(const std::string &path);

std::string find_program(const std::string &name); // "" if not found
bool spawn_detached(const std::vector<std::string> &argv);

std::string strprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
std::string trim(const std::string &s);
std::string format_duration(int64_t ms); // 1:05

// cross-thread task queue drained by the ui thread
class MainQueue
{
    public:
        using Task = std::function<void()>;

        void set_waker(std::function<void()> waker) { waker_ = std::move(waker); }
        void post(Task t);
        void drain();

    private:
        std::mutex mutex_;
        std::vector<Task> tasks_;
        std::function<void()> waker_;
};
