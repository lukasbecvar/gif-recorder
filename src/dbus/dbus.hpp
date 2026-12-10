#pragma once

// minimal helpers around libdbus-1, just enough for xdg-desktop-portal

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

struct DBusConnection;
struct DBusMessage;
struct DBusMessageIter;

// a parsed D-Bus value (recursive)
struct DValue
{
    int type = 0; // D-Bus type code ('s', 'u', 'a', 'v', 'r', 'e', ...)
    std::string str;
    int64_t i = 0;
    uint64_t u = 0;
    double d = 0;
    bool b = false;
    std::vector<DValue> items; // array elements / struct fields / variant / dict entry (key, value)

    const DValue &unwrap() const;                  // strips variants
    const DValue *get(std::string_view key) const; // a{sv} lookup, returns the unwrapped value
    int64_t as_int() const;
};

struct ObjectPath
{
    std::string path;
};

using DOption = std::pair<std::string, std::variant<std::string, uint32_t, bool, ObjectPath>>;
using DOptions = std::vector<DOption>;

class DBus
{
    public:
        DBus() = default;
        ~DBus();
        DBus(const DBus &) = delete;
        DBus &operator=(const DBus &) = delete;

        bool connect_session(std::string &error); // private connection
        DBusConnection *raw() const { return conn_; }
        std::string unique_name() const;
        std::string sender_token() const; // unique name formatted for portal request paths

        // synchronous method call. `append` adds the arguments; returns the reply
        // (to be released with DBus::unref) or nullptr with `error` set
        DBusMessage *call(const char *dest, const char *path, const char *iface, const char *method, const std::function<void(DBusMessageIter *)> &append, std::string &error, int timeout_ms = 30000);

        // calls a portal method returning a Request handle and waits for its
        // Response signal. `cancel` aborts the wait when it becomes true
        struct Response
        {
            uint32_t code = 2; // 0 success, 1 cancelled by user, 2 other
            DValue results;
        };
        bool portal_request(const char *iface, const char *method, const std::function<void(DBusMessageIter *)> &append_leading, DOptions options, Response &response, std::string &error, const std::atomic<bool> *cancel = nullptr);

        // reads a property (returns the unwrapped value)
        bool get_property(const char *dest, const char *path, const char *iface, const char *name, DValue &out, std::string &error);

        static void unref(DBusMessage *m);
        static void append_string(DBusMessageIter *it, const std::string &s);
        static void append_object_path(DBusMessageIter *it, const std::string &s);
        static void append_options(DBusMessageIter *it, const DOptions &options);
        static bool parse(DBusMessageIter *it, DValue &out);
        static bool parse_message(DBusMessage *m, std::vector<DValue> &args);

        std::string new_token();

    private:
        DBusConnection *conn_ = nullptr;
        unsigned counter_ = 0;
};
