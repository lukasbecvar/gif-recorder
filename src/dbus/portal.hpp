#pragma once

#include <functional>
#include <string>

namespace portal
{
    // opens the desktop's folder picker (xdg-desktop-portal FileChooser) on a
    // background thread. `done` runs on that thread with the chosen path, or an
    // empty string if cancelled / unavailable
    void choose_folder_async(const std::string &current, std::function<void(std::string)> done);

    // reveals a file in the file manager (org.freedesktop.FileManager1), falling
    // back to xdg-open on the containing folder; non-blocking
    void show_in_file_manager(const std::string &path);

    // opens a folder in the file manager; non-blocking
    void open_folder(const std::string &path);
} // namespace portal
