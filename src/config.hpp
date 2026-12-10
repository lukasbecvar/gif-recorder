#pragma once

#include "geometry.hpp"

#include <string>

enum class OutputFormat { Gif, Apng, WebM, Mp4 };

const char *format_name(OutputFormat f);      // "GIF"
const char *format_extension(OutputFormat f); // "gif"
bool format_needs_ffmpeg(OutputFormat f);

struct Config
{
    OutputFormat format = OutputFormat::Gif;
    int framerate = 10;      // frames per second
    int delay = 3;           // countdown before recording, seconds
    int scale_percent = 100; // downsampling of the output
    bool capture_cursor = true;
    bool open_folder = false;  // open the file manager after saving
    std::string save_dir;      // empty -> default_save_dir()
    Rect region{};             // last recording area (logical coordinates)
    std::string restore_token; // xdg-desktop-portal screencast restore token

    static Config load();
    bool save() const;
    std::string effective_save_dir() const;
};

namespace options
{
    inline constexpr int kFramerates[] = {5, 8, 10, 12, 15, 20, 24, 25, 30, 50, 60};
    inline constexpr int kScales[] = {25, 33, 50, 67, 75, 100};
    inline constexpr int kMaxDelay = 10;
} // namespace options
