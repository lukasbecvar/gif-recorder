#include "dbus/portal.hpp"
#include "dbus/dbus.hpp"
#include "util.hpp"

#include <dbus/dbus.h>

#include <thread>

namespace portal
{
    void choose_folder_async(const std::string &current, std::function<void(std::string)> done)
    {
        std::thread([current, done = std::move(done)]
        {
            DBus bus;
            std::string error;
            if (!bus.connect_session(error))
            {
                logx::warn("%s", error.c_str());
                done({});
                return;
            }
            DOptions opts = {
                {"modal", true},
                {"directory", true},
                {"multiple", false},
                {"accept_label", std::string("Select")},
            };
            if (!current.empty())
            {
                // current_folder is "ay" (bytes); not supported by our helper, so we
                // skip it - the portal remembers the last location anyway
            }
            DBus::Response resp;
            bool ok = bus.portal_request("org.freedesktop.portal.FileChooser", "OpenFile", [](DBusMessageIter *it)
            {
                DBus::append_string(it, "");                     // parent window
                DBus::append_string(it, "Choose output folder"); // title
            }, opts, resp, error);
            std::string path;
            if (ok && resp.code == 0)
            {
                if (const DValue *uris = resp.results.get("uris"); uris && !uris->items.empty())
                {
                    path = uri_to_path(uris->items[0].str);
                }
            }
            else if (!error.empty() && resp.code != 1)
            {
                logx::warn("Folder chooser: %s", error.c_str());
            }
            done(path);
        }).detach();
    }

    void open_folder(const std::string &path)
    {
        std::thread([path]
        {
            if (!spawn_detached({"xdg-open", path}))
            {
                logx::warn("Could not open %s", path.c_str());
            }
        }).detach();
    }

    void show_in_file_manager(const std::string &path)
    {
        std::thread([path]
        {
            DBus bus;
            std::string error;
            bool ok = false;
            if (bus.connect_session(error))
            {
                DBusMessage *reply = bus.call("org.freedesktop.FileManager1", "/org/freedesktop/FileManager1", "org.freedesktop.FileManager1", "ShowItems", [&](DBusMessageIter *it)
                {
                    DBusMessageIter arr;
                    dbus_message_iter_open_container(it, DBUS_TYPE_ARRAY, "s", &arr);
                    DBus::append_string(&arr, path_to_uri(path));
                    dbus_message_iter_close_container(it, &arr);
                    DBus::append_string(it, "");
                }, error, 5000);
                ok = reply != nullptr;
                DBus::unref(reply);
            }
            if (!ok)
            {
                logx::debug("FileManager1 unavailable (%s), using xdg-open", error.c_str());
                spawn_detached({"xdg-open", parent_dir(path)});
            }
        }).detach();
    }
} // namespace portal
