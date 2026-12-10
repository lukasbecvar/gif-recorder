#include "util.hpp"

#include <cerrno>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <fstream>

extern char **environ;

// ---------------------------------------------------------------------------
// Logging
// ---------------------------------------------------------------------------
namespace
{
    bool g_verbose = false;

    void vlog(const char *tag, const char *color, const char *fmt, va_list ap)
    {
        bool tty = isatty(STDERR_FILENO);
        if (tty)
        {
            fprintf(stderr, "%s%s\033[0m ", color, tag);
        }
        else
        {
            fprintf(stderr, "%s ", tag);
        }
        vfprintf(stderr, fmt, ap);
        fputc('\n', stderr);
    }
} // namespace

namespace logx
{
    void set_verbose(bool v)
    {
        g_verbose = v;
    }

    bool verbose()
    {
        return g_verbose;
    }

#define GIFREC_LOG_FN(name, tag, color, cond) \
    void name(const char *fmt, ...) \
    { \
        if (!(cond)) \
        { \
            return; \
        } \
        va_list ap; \
        va_start(ap, fmt); \
        vlog(tag, color, fmt, ap); \
        va_end(ap); \
    }
    GIFREC_LOG_FN(debug, "[debug]", "\033[2m", g_verbose)
    GIFREC_LOG_FN(info, "[info ]", "\033[34m", true)
    GIFREC_LOG_FN(warn, "[warn ]", "\033[33m", true)
    GIFREC_LOG_FN(error, "[error]", "\033[31m", true)
#undef GIFREC_LOG_FN
} // namespace logx

// ---------------------------------------------------------------------------
// Time
// ---------------------------------------------------------------------------
int64_t now_ms()
{
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

std::string timestamp_for_filename()
{
    time_t t = time(nullptr);
    tm lt{};
    localtime_r(&t, &lt);
    char buf[64];
    strftime(buf, sizeof buf, "%Y-%m-%d_%H-%M-%S", &lt);
    return buf;
}

// ---------------------------------------------------------------------------
// Paths
// ---------------------------------------------------------------------------
std::string home_dir()
{
    const char *h = getenv("HOME");
    return h && *h ? h : "/tmp";
}

std::string config_dir()
{
    const char *x = getenv("XDG_CONFIG_HOME");
    std::string base = x && *x ? x : home_dir() + "/.config";
    return base + "/gif-recorder";
}

std::string runtime_dir()
{
    const char *x = getenv("XDG_RUNTIME_DIR");
    return x && *x ? x : "/tmp";
}

std::string default_save_dir()
{
    // parse ~/.config/user-dirs.dirs for XDG_VIDEOS_DIR="$HOME/Videos"
    const char *x = getenv("XDG_CONFIG_HOME");
    std::string cfg = (x && *x ? std::string(x) : home_dir() + "/.config") + "/user-dirs.dirs";
    std::ifstream in(cfg);
    std::string line;
    while (std::getline(in, line))
    {
        line = trim(line);
        const std::string key = "XDG_VIDEOS_DIR=";
        if (line.rfind(key, 0) != 0)
        {
            continue;
        }
        std::string v = line.substr(key.size());
        if (v.size() >= 2 && v.front() == '"' && v.back() == '"')
        {
            v = v.substr(1, v.size() - 2);
        }
        if (v.rfind("$HOME", 0) == 0)
        {
            v = home_dir() + v.substr(5);
        }
        if (!v.empty() && v != home_dir() && v != home_dir() + "/")
        {
            return v;
        }
    }
    std::string videos = home_dir() + "/Videos";
    if (is_dir(videos))
    {
        return videos;
    }
    return home_dir();
}

std::string pretty_path(const std::string &path)
{
    std::string h = home_dir();
    if (path == h)
    {
        return "~";
    }
    if (path.rfind(h + "/", 0) == 0)
    {
        return "~" + path.substr(h.size());
    }
    return path;
}

std::string file_name(const std::string &path)
{
    auto p = path.find_last_of('/');
    return p == std::string::npos ? path : path.substr(p + 1);
}

std::string parent_dir(const std::string &path)
{
    auto p = path.find_last_of('/');
    if (p == std::string::npos)
    {
        return ".";
    }
    if (p == 0)
    {
        return "/";
    }
    return path.substr(0, p);
}

bool is_dir(const std::string &path)
{
    struct stat st{};
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool make_dirs(const std::string &path)
{
    if (path.empty() || is_dir(path))
    {
        return true;
    }
    std::string parent = parent_dir(path);
    if (parent != path && !make_dirs(parent))
    {
        return false;
    }
    return mkdir(path.c_str(), 0755) == 0 || errno == EEXIST;
}

std::string uri_to_path(const std::string &uri)
{
    std::string s = uri;
    if (s.rfind("file://", 0) == 0)
    {
        s = s.substr(7);
    }
    std::string out;
    for (size_t i = 0; i < s.size(); i++)
    {
        if (s[i] == '%' && i + 2 < s.size())
        {
            out += (char)strtol(s.substr(i + 1, 2).c_str(), nullptr, 16);
            i += 2;
        }
        else
        {
            out += s[i];
        }
    }
    return out;
}

std::string path_to_uri(const std::string &path)
{
    static const char *hex = "0123456789ABCDEF";
    std::string out = "file://";
    for (unsigned char c : path)
    {
        if (isalnum(c) || strchr("/-_.~", c))
        {
            out += (char)c;
        }
        else
        {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// Processes
// ---------------------------------------------------------------------------
std::string find_program(const std::string &name)
{
    const char *path = getenv("PATH");
    std::string p = path ? path : "/usr/local/bin:/usr/bin:/bin";
    size_t start = 0;
    while (start <= p.size())
    {
        size_t end = p.find(':', start);
        if (end == std::string::npos)
        {
            end = p.size();
        }
        std::string dir = p.substr(start, end - start);
        if (!dir.empty())
        {
            std::string full = dir + "/" + name;
            if (access(full.c_str(), X_OK) == 0)
            {
                return full;
            }
        }
        start = end + 1;
    }
    return {};
}

bool spawn_detached(const std::vector<std::string> &args)
{
    if (args.empty())
    {
        return false;
    }
    // double fork so we never leave zombies behind
    pid_t pid = fork();
    if (pid < 0)
    {
        return false;
    }
    if (pid == 0)
    {
        setsid();
        pid_t pid2 = fork();
        if (pid2 != 0)
        {
            _exit(pid2 < 0 ? 1 : 0);
        }
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0)
        {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
        }
        std::vector<char *> argv;
        for (auto &a : args)
            argv.push_back(const_cast<char *>(a.c_str()));
        argv.push_back(nullptr);
        execvp(argv[0], argv.data());
        _exit(127);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

// ---------------------------------------------------------------------------
// Strings
// ---------------------------------------------------------------------------
std::string strprintf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char buf[512];
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < (int)sizeof buf)
    {
        return std::string(buf, n < 0 ? 0 : n);
    }
    std::string out(n + 1, '\0');
    va_start(ap, fmt);
    vsnprintf(out.data(), out.size(), fmt, ap);
    va_end(ap);
    out.resize(n);
    return out;
}

std::string trim(const std::string &s)
{
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos)
    {
        return {};
    }
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::string format_duration(int64_t ms)
{
    if (ms < 0)
    {
        ms = 0;
    }
    int64_t s = ms / 1000;
    if (s >= 3600)
    {
        return strprintf("%d:%02d:%02d", (int)(s / 3600), (int)(s / 60 % 60), (int)(s % 60));
    }
    return strprintf("%d:%02d", (int)(s / 60), (int)(s % 60));
}

// ---------------------------------------------------------------------------
// MainQueue
// ---------------------------------------------------------------------------
void MainQueue::post(Task t)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        tasks_.push_back(std::move(t));
    }
    if (waker_)
    {
        waker_();
    }
}

void MainQueue::drain()
{
    std::vector<Task> tasks;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        tasks.swap(tasks_);
    }
    for (auto &t : tasks)
        t();
}
