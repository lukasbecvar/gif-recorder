#include "config.hpp"
#include "util.hpp"
#include <cstdlib>
#include <fstream>

const char *format_name(OutputFormat f)
{
    switch (f)
    {
        case OutputFormat::Gif: return "GIF";
        case OutputFormat::Apng: return "APNG";
        case OutputFormat::WebM: return "WebM";
        case OutputFormat::Mp4: return "MP4";
    }
    return "GIF";
}

const char *format_extension(OutputFormat f)
{
    switch (f)
    {
        case OutputFormat::Gif: return "gif";
        case OutputFormat::Apng: return "apng";
        case OutputFormat::WebM: return "webm";
        case OutputFormat::Mp4: return "mp4";
    }
    return "gif";
}

bool format_needs_ffmpeg(OutputFormat f)
{
    return f != OutputFormat::Gif;
}

namespace
{
    OutputFormat parse_format(const std::string &s)
    {
        if (s == "apng")
        {
            return OutputFormat::Apng;
        }
        if (s == "webm")
        {
            return OutputFormat::WebM;
        }
        if (s == "mp4")
        {
            return OutputFormat::Mp4;
        }
        return OutputFormat::Gif;
    }

    bool parse_bool(const std::string &s)
    {
        return s == "1" || s == "true" || s == "yes";
    }

    int clamp_int(const std::string &s, int lo, int hi, int def)
    {
        char *end = nullptr;
        long v = strtol(s.c_str(), &end, 10);
        if (end == s.c_str())
        {
            return def;
        }
        return int(std::clamp<long>(v, lo, hi));
    }

    std::string config_path()
    {
        return config_dir() + "/config.ini";
    }
}

Config Config::load()
{
    Config c;
    std::ifstream in(config_path());
    std::string line;
    while (std::getline(in, line))
    {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[')
        {
            continue;
        }
        auto eq = line.find('=');
        if (eq == std::string::npos)
        {
            continue;
        }
        std::string k = trim(line.substr(0, eq)), v = trim(line.substr(eq + 1));
        if (k == "format")
        {
            c.format = parse_format(v);
        }
        else if (k == "framerate")
        {
            c.framerate = clamp_int(v, 1, 60, c.framerate);
        }
        else if (k == "delay")
        {
            c.delay = clamp_int(v, 0, options::kMaxDelay, c.delay);
        }
        else if (k == "scale")
        {
            c.scale_percent = clamp_int(v, 10, 100, c.scale_percent);
        }
        else if (k == "capture_cursor")
        {
            c.capture_cursor = parse_bool(v);
        }
        else if (k == "open_folder")
        {
            c.open_folder = parse_bool(v);
        }
        else if (k == "save_dir")
        {
            c.save_dir = v;
        }
        else if (k == "restore_token")
        {
            c.restore_token = v;
        }
        else if (k == "region")
        {
            int x, y, w, h;
            if (sscanf(v.c_str(), "%d,%d,%d,%d", &x, &y, &w, &h) == 4 && w > 0 && h > 0)
            {
                c.region = {x, y, w, h};
            }
        }
    }
    return c;
}

bool Config::save() const
{
    if (!make_dirs(config_dir()))
    {
        return false;
    }
    std::string tmp = config_path() + ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        if (!out)
        {
            return false;
        }
        std::string fmt = format_extension(format);
        out << "# gif-recorder configuration\n"
            << "[recording]\n"
            << "format=" << fmt << "\n"
            << "framerate=" << framerate << "\n"
            << "delay=" << delay << "\n"
            << "scale=" << scale_percent << "\n"
            << "capture_cursor=" << (capture_cursor ? "true" : "false") << "\n"
            << "\n[output]\n"
            << "save_dir=" << save_dir << "\n"
            << "open_folder=" << (open_folder ? "true" : "false") << "\n"
            << "\n[state]\n"
            << "region=" << region.x << "," << region.y << "," << region.w << "," << region.h << "\n"
            << "restore_token=" << restore_token << "\n";
        if (!out)
        {
            return false;
        }
    }
    return rename(tmp.c_str(), config_path().c_str()) == 0;
}

std::string Config::effective_save_dir() const
{
    return save_dir.empty() ? default_save_dir() : save_dir;
}
