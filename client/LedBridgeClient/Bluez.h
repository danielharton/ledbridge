#pragma once
#include <functional>
#include <gio/gio.h>
#include <gio/gunixfdlist.h>

/// BlueZ, the Bluetooth service of Linux, over D-Bus.
namespace bluez {
using Variant = std::unique_ptr<GVariant, decltype(&g_variant_unref)>;
inline const std::atomic<bool> always{true};

struct Device {
    std::string path, name;
    bool connected = false, paired = false;
    int signal = 0; ///< 0 unless it was heard during the current search.
    unsigned kind = 0;
};

/// A connection of its own: BlueZ ends the searches of whoever leaves the bus, and counts only one
/// search for each connection.
class Bus {
    GMainContext *context = g_main_context_new();
    GDBusConnection *connection = nullptr;

    struct Call {
        GVariant *reply = nullptr;
        GError *error = nullptr;
        bool done = false;
    };

  public:
    Bus() {
        g_main_context_push_thread_default(context);
        GError *error = nullptr;
        if (char *address = g_dbus_address_get_for_bus_sync(G_BUS_TYPE_SYSTEM, nullptr, &error)) {
            connection = g_dbus_connection_new_for_address_sync(
                address,
                (GDBusConnectionFlags)(G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
                                       G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION),
                nullptr, nullptr, &error);
            g_free(address);
        }
        g_main_context_pop_thread_default(context);
        g_clear_error(&error);
        if (!connection) {
            g_main_context_unref(context);
            throw ConnectionError(tr("Bluetooth is off or missing on this PC."));
        }
    }
    ~Bus() {
        g_dbus_connection_close_sync(connection, nullptr, nullptr);
        g_object_unref(connection);
        g_main_context_unref(context);
    }
    Bus(const Bus &) = delete;
    Bus &operator=(const Bus &) = delete;

    void iterate() {
        while (g_main_context_iteration(context, FALSE)) {
        }
    }
    /// Waits for BlueZ, but no longer than anyone wants the answer.
    Variant call(const std::string &path, const char *interface, const char *method,
                 GVariant *arguments, const std::atomic<bool> &go, const std::string &problem,
                 int milliseconds = 5000) {
        Call call;
        auto cancel = g_cancellable_new();
        g_main_context_push_thread_default(context);
        g_dbus_connection_call(
            connection, "org.bluez", path.c_str(), interface, method, arguments, nullptr,
            G_DBUS_CALL_FLAGS_NONE, milliseconds, cancel,
            [](GObject *source, GAsyncResult *result, gpointer data) {
                auto c = (Call *)data;
                c->reply =
                    g_dbus_connection_call_finish((GDBusConnection *)source, result, &c->error);
                c->done = true;
            },
            &call);
        g_main_context_pop_thread_default(context);
        while (!call.done) {
            iterate();
            if (call.done)
                break;
            if (!go)
                g_cancellable_cancel(cancel);
            sleepFor(2);
        }
        g_object_unref(cancel);
        if (call.error) {
            std::string reason;
            if (char *name = g_dbus_error_get_remote_error(call.error)) {
                reason = name;
                reason = " (" + reason.substr(reason.rfind('.') + 1) + ")";
                g_free(name);
            }
            g_error_free(call.error);
            throw ConnectionError(problem + reason);
        }
        return Variant(call.reply, g_variant_unref);
    }
    /// Calls f(path, interfaces) for every adapter, device, service and so on.
    template <class F> void objects(const std::atomic<bool> &go, F f) {
        auto reply = call("/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", nullptr,
                          go, tr("Bluetooth is off or missing on this PC."));
        GVariantIter *all = nullptr;
        g_variant_get(reply.get(), "(a{oa{sa{sv}}})", &all);
        const char *path;
        GVariant *interfaces;
        while (g_variant_iter_next(all, "{&o@a{sa{sv}}}", &path, &interfaces)) {
            Variant owner(interfaces, g_variant_unref);
            f(std::string(path), interfaces);
        }
        g_variant_iter_free(all);
    }
    static Variant properties(GVariant *interfaces, const char *interface) {
        return Variant(g_variant_lookup_value(interfaces, interface, G_VARIANT_TYPE_VARDICT),
                       [](GVariant *v) {
                           if (v)
                               g_variant_unref(v);
                       });
    }
    static std::string text(GVariant *properties, const char *key) {
        const char *s = nullptr;
        return g_variant_lookup(properties, key, "&s", &s) ||
                       g_variant_lookup(properties, key, "&o", &s)
                   ? s
                   : "";
    }
    static bool flag(GVariant *properties, const char *key) {
        gboolean b = FALSE;
        return g_variant_lookup(properties, key, "b", &b) && b;
    }
    /// The first adapter that is switched on, and the devices it knows.
    std::string look(std::vector<Device> &devices, const std::atomic<bool> &go) {
        std::string adapter;
        devices.clear();
        objects(go, [&](const std::string &path, GVariant *interfaces) {
            if (auto a = properties(interfaces, "org.bluez.Adapter1");
                a && adapter.empty() && flag(a.get(), "Powered"))
                adapter = path;
            if (auto d = properties(interfaces, "org.bluez.Device1")) {
                Device out;
                out.path = path;
                out.name = text(d.get(), "Name");
                out.connected = flag(d.get(), "Connected");
                out.paired = flag(d.get(), "Paired");
                gint16 signal = 0;
                g_variant_lookup(d.get(), "RSSI", "n", &signal);
                out.signal = signal;
                g_variant_lookup(d.get(), "Class", "u", &out.kind);
                devices.push_back(out);
            }
        });
        if (adapter.empty())
            throw ConnectionError(tr("Bluetooth is off or missing on this PC."));
        return adapter;
    }

    /// Offers BlueZ an object that accepts connections, and hands over their sockets.
    void serveProfile(const char *path, std::function<void(int)> *connected) {
        static const char *xml =
            "<node><interface name='org.bluez.Profile1'><method name='Release'/>"
            "<method name='NewConnection'><arg type='o' direction='in'/>"
            "<arg type='h' direction='in'/><arg type='a{sv}' direction='in'/></method>"
            "<method name='RequestDisconnection'><arg type='o' direction='in'/></method>"
            "</interface></node>";
        static GDBusNodeInfo *node = g_dbus_node_info_new_for_xml(xml, nullptr);
        static const GDBusInterfaceVTable functions = {
            [](GDBusConnection *, const char *, const char *, const char *, const char *method,
               GVariant *arguments, GDBusMethodInvocation *invocation, gpointer data) {
                if (std::string(method) == "NewConnection") {
                    gint32 index = -1;
                    g_variant_get_child(arguments, 1, "h", &index);
                    auto files = g_dbus_message_get_unix_fd_list(
                        g_dbus_method_invocation_get_message(invocation));
                    int file = files ? g_unix_fd_list_get(files, index, nullptr) : -1;
                    if (file >= 0)
                        (*(std::function<void(int)> *)data)(file);
                }
                g_dbus_method_invocation_return_value(invocation, nullptr);
            },
            nullptr, nullptr, {}};
        g_main_context_push_thread_default(context);
        g_dbus_connection_register_object(connection, path, node->interfaces[0], &functions,
                                          connected, nullptr, nullptr);
        g_main_context_pop_thread_default(context);
    }
};
} // namespace bluez
