#pragma once

// single instance control over a unix socket in $XDG_RUNTIME_DIR, for `gif-recorder --toggle` on a global shortcut

#include "util.hpp"
#include <atomic>
#include <functional>
#include <string>
#include <thread>

class ControlServer
{
    public:
        ControlServer() = default;
        ~ControlServer();
        ControlServer(const ControlServer &) = delete;
        ControlServer &operator=(const ControlServer &) = delete;
        // `handler` runs on the UI thread (posted through `queue`)
        bool start(MainQueue &queue, std::function<void(const std::string &)> handler);
        void stop();

    private:
        void run();

        int listen_fd_ = -1;
        int stop_pipe_[2] = {-1, -1};
        std::thread thread_;
        MainQueue *queue_ = nullptr;
        std::function<void(const std::string &)> handler_;
        std::string path_;
};

// sends a command to a running instance; returns true if one answered
bool send_control_command(const std::string &cmd);
