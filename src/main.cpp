#include "app.hpp"
#include "config.hpp"
#include "control.hpp"
#include "platform/platform.hpp"
#include "util.hpp"

#include <csignal>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

namespace
{
    void usage(FILE *out)
    {
        fprintf(out,
            "gif-recorder " GIFREC_VERSION " - animated GIF screen recorder for Wayland and X11\n"
            "\n"
            "Usage: gif-recorder [options]\n"
            "\n"
            "Options:\n"
            "  -s, --start          start recording right away (or tell a running instance to)\n"
            "  -t, --toggle         start/stop recording in the running instance\n"
            "      --stop           stop recording in the running instance\n"
            "  -q, --quit           quit the running instance\n"
            "  -b, --backend NAME   force a backend: wayland | x11\n"
            "  -v, --verbose        debug output\n"
            "  -V, --version        print version\n"
            "  -h, --help           show this help\n"
            "\n"
            "Tip: bind `gif-recorder --toggle` to a global shortcut in your desktop settings.\n"
            "Configuration: %s/config.ini\n",
            pretty_path(config_dir()).c_str());
    }

    std::unique_ptr<Platform> pick_platform(const std::string &forced)
    {
        const char *wl = getenv("WAYLAND_DISPLAY");
        const char *x = getenv("DISPLAY");
        std::vector<std::string> order;
        if (!forced.empty())
        {
            order.push_back(forced);
        }
        else
        {
            if (wl && *wl)
            {
                order.push_back("wayland");
            }
            if (x && *x)
            {
                order.push_back("x11");
            }
            if (order.empty())
            {
                order = {"wayland", "x11"};
            }
        }
        for (const auto &name : order)
        {
            std::unique_ptr<Platform> p;
#ifdef GIFREC_HAVE_WAYLAND
            if (name == "wayland")
            {
                p = make_wayland_platform();
            }
#endif
#ifdef GIFREC_HAVE_X11
            if (name == "x11")
            {
                p = make_x11_platform();
            }
#endif
            if (!p)
            {
                logx::warn("Backend '%s' is not available in this build", name.c_str());
                continue;
            }
            std::string error;
            if (p->init(error))
            {
                return p;
            }
            logx::warn("%s backend: %s", name.c_str(), error.c_str());
        }
        return nullptr;
    }
} // namespace

int main(int argc, char **argv)
{
    std::string command, backend;
    for (int i = 1; i < argc; i++)
    {
        std::string a = argv[i];
        if (a == "-s" || a == "--start")
        {
            command = "start";
        }
        else if (a == "-t" || a == "--toggle")
        {
            command = "toggle";
        }
        else if (a == "--stop")
        {
            command = "stop";
        }
        else if (a == "-q" || a == "--quit")
        {
            command = "quit";
        }
        else if ((a == "-b" || a == "--backend") && i + 1 < argc)
        {
            backend = argv[++i];
        }
        else if (a.rfind("--backend=", 0) == 0)
        {
            backend = a.substr(10);
        }
        else if (a == "-v" || a == "--verbose")
        {
            logx::set_verbose(true);
        }
        else if (a == "-V" || a == "--version")
        {
            printf("gif-recorder %s\n", GIFREC_VERSION);
            return 0;
        }
        else if (a == "-h" || a == "--help")
        {
            usage(stdout);
            return 0;
        }
        else
        {
            fprintf(stderr, "Unknown option: %s\n\n", a.c_str());
            usage(stderr);
            return 2;
        }
    }

    // forward to a running instance if there is one
    if (send_control_command(command.empty() ? "ping" : command))
    {
        if (command.empty())
        {
            logx::info("gif-recorder is already running");
        }
        return 0;
    }
    if (command == "stop" || command == "quit")
    {
        logx::info("gif-recorder is not running");
        return 1;
    }

    signal(SIGPIPE, SIG_IGN);

    auto platform = pick_platform(backend);
    if (!platform)
    {
        logx::error("No usable display backend (need a Wayland compositor with layer-shell, or X11)");
        return 1;
    }
    logx::info("Using the %s backend", platform->name());

    Config config = Config::load();
    MainQueue queue;
    queue.set_waker([p = platform.get()] { p->wake(); });

    App app(*platform, config, queue);
    ControlServer control;
    if (!control.start(queue, [&app](const std::string &cmd)
    {
        if (cmd != "ping")
        {
            app.command(cmd);
        }
    }))
    {
        logx::warn("Could not create the control socket; --toggle won't work");
    }

    if (!command.empty())
    {
        app.command(command);
    }
    platform->run(app);

    control.stop();
    config.save();
    return 0;
}
