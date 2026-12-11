#include "dbus/dbus.hpp"
#include "util.hpp"
#include <dbus/dbus.h>
#include <unistd.h>

const DValue &DValue::unwrap() const
{
    const DValue *v = this;
    while (v->type == DBUS_TYPE_VARIANT && !v->items.empty())
    {
        v = &v->items[0];
    }
    return *v;
}

const DValue *DValue::get(std::string_view key) const
{
    const DValue &self = unwrap();
    for (const DValue &e : self.items)
    {
        if (e.type == DBUS_TYPE_DICT_ENTRY && e.items.size() == 2 && e.items[0].str == key)
        {
            return &e.items[1].unwrap();
        }
    }
    return nullptr;
}

int64_t DValue::as_int() const
{
    const DValue &v = unwrap();
    switch (v.type)
    {
        case DBUS_TYPE_BYTE:
        case DBUS_TYPE_UINT16:
        case DBUS_TYPE_UINT32:
        case DBUS_TYPE_UINT64: return int64_t(v.u);
        case DBUS_TYPE_BOOLEAN: return v.b;
        case DBUS_TYPE_DOUBLE: return int64_t(v.d);
        default: return v.i;
    }
}

DBus::~DBus()
{
    if (conn_)
    {
        dbus_connection_close(conn_);
        dbus_connection_unref(conn_);
    }
}

bool DBus::connect_session(std::string &error)
{
    DBusError err;
    dbus_error_init(&err);
    conn_ = dbus_bus_get_private(DBUS_BUS_SESSION, &err);
    if (!conn_)
    {
        error = strprintf("Cannot connect to the session bus: %s", err.message ? err.message : "?");
        dbus_error_free(&err);
        return false;
    }
    dbus_connection_set_exit_on_disconnect(conn_, false);
    return true;
}

std::string DBus::unique_name() const
{
    const char *n = conn_ ? dbus_bus_get_unique_name(conn_) : nullptr;
    return n ? n : "";
}

std::string DBus::sender_token() const
{
    std::string s = unique_name();
    if (!s.empty() && s[0] == ':')
    {
        s.erase(0, 1);
    }
    for (char &c : s)
    {
        if (c == '.')
        {
            c = '_';
        }
    }
    return s;
}

std::string DBus::new_token()
{
    return strprintf("gifrec_%d_%u", int(getpid()), ++counter_);
}

void DBus::unref(DBusMessage *m)
{
    if (m)
    {
        dbus_message_unref(m);
    }
}

void DBus::append_string(DBusMessageIter *it, const std::string &s)
{
    const char *p = s.c_str();
    dbus_message_iter_append_basic(it, DBUS_TYPE_STRING, &p);
}

void DBus::append_object_path(DBusMessageIter *it, const std::string &s)
{
    const char *p = s.c_str();
    dbus_message_iter_append_basic(it, DBUS_TYPE_OBJECT_PATH, &p);
}

void DBus::append_options(DBusMessageIter *it, const DOptions &options)
{
    DBusMessageIter arr;
    dbus_message_iter_open_container(it, DBUS_TYPE_ARRAY, "{sv}", &arr);
    for (const auto &[key, value] : options)
    {
        DBusMessageIter entry, var;
        dbus_message_iter_open_container(&arr, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
        append_string(&entry, key);
        if (auto *s = std::get_if<std::string>(&value))
        {
            dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &var);
            append_string(&var, *s);
        }
        else if (auto *o = std::get_if<ObjectPath>(&value))
        {
            dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "o", &var);
            append_object_path(&var, o->path);
        }
        else if (auto *u = std::get_if<uint32_t>(&value))
        {
            dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "u", &var);
            dbus_message_iter_append_basic(&var, DBUS_TYPE_UINT32, u);
        }
        else
        {
            dbus_bool_t b = std::get<bool>(value);
            dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "b", &var);
            dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b);
        }
        dbus_message_iter_close_container(&entry, &var);
        dbus_message_iter_close_container(&arr, &entry);
    }
    dbus_message_iter_close_container(it, &arr);
}

bool DBus::parse(DBusMessageIter *it, DValue &out)
{
    int t = dbus_message_iter_get_arg_type(it);
    out.type = t;
    switch (t)
    {
        case DBUS_TYPE_INVALID: return false;
        case DBUS_TYPE_STRING:
        case DBUS_TYPE_OBJECT_PATH:
        case DBUS_TYPE_SIGNATURE:
        {
            const char *s = nullptr;
            dbus_message_iter_get_basic(it, &s);
            out.str = s ? s : "";
            return true;
        }
        case DBUS_TYPE_BOOLEAN:
        {
            dbus_bool_t b;
            dbus_message_iter_get_basic(it, &b);
            out.b = b;
            return true;
        }
        case DBUS_TYPE_BYTE:
        {
            uint8_t v;
            dbus_message_iter_get_basic(it, &v);
            out.u = v;
            return true;
        }
        case DBUS_TYPE_UINT16:
        {
            uint16_t v;
            dbus_message_iter_get_basic(it, &v);
            out.u = v;
            return true;
        }
        case DBUS_TYPE_INT16:
        {
            int16_t v;
            dbus_message_iter_get_basic(it, &v);
            out.i = v;
            return true;
        }
        case DBUS_TYPE_UINT32:
        {
            uint32_t v;
            dbus_message_iter_get_basic(it, &v);
            out.u = v;
            return true;
        }
        case DBUS_TYPE_INT32:
        {
            int32_t v;
            dbus_message_iter_get_basic(it, &v);
            out.i = v;
            return true;
        }
        case DBUS_TYPE_UINT64:
        {
            uint64_t v;
            dbus_message_iter_get_basic(it, &v);
            out.u = v;
            return true;
        }
        case DBUS_TYPE_INT64:
        {
            int64_t v;
            dbus_message_iter_get_basic(it, &v);
            out.i = v;
            return true;
        }
        case DBUS_TYPE_DOUBLE:
        {
            double v;
            dbus_message_iter_get_basic(it, &v);
            out.d = v;
            return true;
        }
        case DBUS_TYPE_UNIX_FD:
        {
            int fd = -1;
            dbus_message_iter_get_basic(it, &fd);
            out.i = fd;
            return true;
        }
        case DBUS_TYPE_ARRAY:
        case DBUS_TYPE_STRUCT:
        case DBUS_TYPE_VARIANT:
        case DBUS_TYPE_DICT_ENTRY:
        {
            DBusMessageIter sub;
            dbus_message_iter_recurse(it, &sub);
            while (dbus_message_iter_get_arg_type(&sub) != DBUS_TYPE_INVALID)
            {
                DValue child;
                parse(&sub, child);
                out.items.push_back(std::move(child));
                dbus_message_iter_next(&sub);
            }
            return true;
        }
        default: return true;
    }
}

bool DBus::parse_message(DBusMessage *m, std::vector<DValue> &args)
{
    DBusMessageIter it;
    if (!dbus_message_iter_init(m, &it))
    {
        return true;
    }
    do
    {
        DValue v;
        parse(&it, v);
        args.push_back(std::move(v));
    } while (dbus_message_iter_next(&it));
    return true;
}

DBusMessage *DBus::call(const char *dest, const char *path, const char *iface, const char *method, const std::function<void(DBusMessageIter *)> &append, std::string &error, int timeout_ms)
{
    DBusMessage *msg = dbus_message_new_method_call(dest, path, iface, method);
    if (!msg)
    {
        error = "Out of memory";
        return nullptr;
    }
    if (append)
    {
        DBusMessageIter it;
        dbus_message_iter_init_append(msg, &it);
        append(&it);
    }
    DBusError err;
    dbus_error_init(&err);
    DBusMessage *reply = dbus_connection_send_with_reply_and_block(conn_, msg, timeout_ms, &err);
    dbus_message_unref(msg);
    if (!reply)
    {
        error = strprintf("%s.%s failed: %s", iface, method, err.message ? err.message : "unknown error");
        dbus_error_free(&err);
    }
    return reply;
}

bool DBus::get_property(const char *dest, const char *path, const char *iface, const char *name, DValue &out, std::string &error)
{
    DBusMessage *reply = call(dest, path, "org.freedesktop.DBus.Properties", "Get", [&](DBusMessageIter *it)
    {
        append_string(it, iface);
        append_string(it, name);
    }, error, 5000);
    if (!reply)
    {
        return false;
    }
    std::vector<DValue> args;
    parse_message(reply, args);
    dbus_message_unref(reply);
    if (args.empty())
    {
        error = "Empty property reply";
        return false;
    }
    out = args[0].unwrap();
    return true;
}

bool DBus::portal_request(const char *iface, const char *method, const std::function<void(DBusMessageIter *)> &append_leading, DOptions options, Response &response, std::string &error, const std::atomic<bool> *cancel)
{
    std::string token = new_token();
    std::string handle = "/org/freedesktop/portal/desktop/request/" + sender_token() + "/" + token;
    options.emplace_back("handle_token", token);

    auto match_for = [](const std::string &path)
    {
        return "type='signal',sender='org.freedesktop.portal.Desktop',"
               "interface='org.freedesktop.portal.Request',member='Response',path='" +
            path + "'";
    };
    std::string match = match_for(handle);
    dbus_bus_add_match(conn_, match.c_str(), nullptr);

    DBusMessage *reply = call("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop", iface, method, [&](DBusMessageIter *it)
    {
        if (append_leading)
        {
            append_leading(it);
        }
        append_options(it, options);
    }, error);
    if (!reply)
    {
        dbus_bus_remove_match(conn_, match.c_str(), nullptr);
        return false;
    }
    std::vector<DValue> args;
    parse_message(reply, args);
    dbus_message_unref(reply);
    std::string actual = !args.empty() ? args[0].str : handle;
    std::string match2;
    // very old portal versions
    if (actual != handle)
    {
        match2 = match_for(actual);
        dbus_bus_add_match(conn_, match2.c_str(), nullptr);
    }

    bool got = false;
    while (!got)
    {
        if (cancel && cancel->load())
        {
            error = "Cancelled";
            break;
        }
        if (!dbus_connection_read_write(conn_, 100))
        {
            error = "D-Bus connection lost";
            break;
        }
        while (DBusMessage *m = dbus_connection_pop_message(conn_))
        {
            if (!got && dbus_message_is_signal(m, "org.freedesktop.portal.Request", "Response") && dbus_message_get_path(m) && actual == dbus_message_get_path(m))
            {
                std::vector<DValue> sargs;
                parse_message(m, sargs);
                response.code = sargs.size() > 0 ? uint32_t(sargs[0].u) : 2;
                response.results = sargs.size() > 1 ? std::move(sargs[1]) : DValue{};
                got = true;
            }
            dbus_message_unref(m);
        }
    }
    dbus_bus_remove_match(conn_, match.c_str(), nullptr);
    if (!match2.empty())
    {
        dbus_bus_remove_match(conn_, match2.c_str(), nullptr);
    }
    if (got && response.code != 0 && error.empty())
    {
        error = response.code == 1 ? "Cancelled by the user" : strprintf("%s.%s was refused", iface, method);
    }
    return got;
}
