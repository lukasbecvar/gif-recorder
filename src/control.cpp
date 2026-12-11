#include "control.hpp"
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace
{
    std::string socket_path()
    {
        return runtime_dir() + "/gif-recorder.sock";
    }

    bool make_addr(const std::string &path, sockaddr_un &addr)
    {
        memset(&addr, 0, sizeof addr);
        addr.sun_family = AF_UNIX;
        if (path.size() >= sizeof addr.sun_path)
        {
            return false;
        }
        memcpy(addr.sun_path, path.c_str(), path.size() + 1);
        return true;
    }
}

bool send_control_command(const std::string &cmd)
{
    sockaddr_un addr;
    if (!make_addr(socket_path(), addr))
    {
        return false;
    }
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
    {
        return false;
    }
    if (connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof addr) != 0)
    {
        close(fd);
        return false;
    }
    std::string line = cmd + "\n";
    bool ok = write(fd, line.data(), line.size()) == ssize_t(line.size());
    char buf[16];
    pollfd p{fd, POLLIN, 0};
    if (ok && poll(&p, 1, 2000) > 0)
    {
        ok = read(fd, buf, sizeof buf) > 0;
    }
    close(fd);
    return ok;
}

ControlServer::~ControlServer()
{
    stop();
}

bool ControlServer::start(MainQueue &queue, std::function<void(const std::string &)> handler)
{
    queue_ = &queue;
    handler_ = std::move(handler);
    path_ = socket_path();
    sockaddr_un addr;
    if (!make_addr(path_, addr))
    {
        return false;
    }

    listen_fd_ = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listen_fd_ < 0)
    {
        return false;
    }
    if (bind(listen_fd_, reinterpret_cast<sockaddr *>(&addr), sizeof addr) != 0)
    {
        if (errno != EADDRINUSE)
        {
            close(listen_fd_);
            listen_fd_ = -1;
            return false;
        }
        // stale socket from a crashed instance? (a live one was checked by main)
        unlink(path_.c_str());
        if (bind(listen_fd_, reinterpret_cast<sockaddr *>(&addr), sizeof addr) != 0)
        {
            close(listen_fd_);
            listen_fd_ = -1;
            return false;
        }
    }
    chmod(path_.c_str(), 0600);
    if (listen(listen_fd_, 4) != 0 || pipe2(stop_pipe_, O_CLOEXEC) != 0)
    {
        stop();
        return false;
    }
    thread_ = std::thread([this] { run(); });
    return true;
}

void ControlServer::stop()
{
    if (thread_.joinable())
    {
        if (write(stop_pipe_[1], "x", 1) < 0)
        {
        }
        thread_.join();
    }
    if (listen_fd_ >= 0)
    {
        close(listen_fd_);
        unlink(path_.c_str());
        listen_fd_ = -1;
    }
    for (int &fd : stop_pipe_)
    {
        if (fd >= 0)
        {
            close(fd);
        }
        fd = -1;
    }
}

void ControlServer::run()
{
    for (;;)
    {
        pollfd fds[2] = {{listen_fd_, POLLIN, 0}, {stop_pipe_[0], POLLIN, 0}};
        if (poll(fds, 2, -1) < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            return;
        }
        if (fds[1].revents)
        {
            return;
        }
        if (!(fds[0].revents & POLLIN))
        {
            continue;
        }
        int fd = accept4(listen_fd_, nullptr, nullptr, SOCK_CLOEXEC);
        if (fd < 0)
        {
            continue;
        }
        char buf[64] = {};
        pollfd p{fd, POLLIN, 0};
        ssize_t n = poll(&p, 1, 1000) > 0 ? read(fd, buf, sizeof buf - 1) : 0;
        if (n > 0)
        {
            std::string cmd = trim(std::string(buf, size_t(n)));
            if (write(fd, "ok\n", 3) < 0)
            {
            }
            auto handler = handler_;
            queue_->post([handler, cmd] { handler(cmd); });
        }
        close(fd);
    }
}
