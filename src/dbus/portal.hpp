#pragma once

#include <functional>
#include <string>

namespace portal
{
    // folder picker (portal FileChooser) on a background thread; `done` runs there with the path, "" if cancelled
    void choose_folder_async(const std::string &current, std::function<void(std::string)> done);

    // reveals a file via org.freedesktop.FileManager1, falls back to xdg-open on its folder; non-blocking
    void show_in_file_manager(const std::string &path);

    // opens a folder in the file manager; non-blocking
    void open_folder(const std::string &path);
}
