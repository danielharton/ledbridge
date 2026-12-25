#pragma once
#include "Bluez.h"

namespace ble {
/// Only Windows needs its threads prepared.
struct Runtime {
    Runtime() {}
};
using Address = std::string; ///< The D-Bus path of the device.

/// Reports every Bluetooth LE device that announces a name, whenever checkRunning() is called.
class Watcher {
  public:
    using Seen = std::function<void(const std::string &name, const Address &address, int signal)>;

  private:
    using Clock = std::chrono::steady_clock;
    bluez::Bus bus;
    Seen seen;
    std::string adapter;
    std::vector<bluez::Device> devices;
    Clock::time_point next;

  public:
    explicit Watcher(Seen callback) : seen(std::move(callback)) {
        const auto off = tr("Bluetooth is off or missing on this PC.");
        adapter = bus.look(devices, bluez::always);
        GVariantBuilder filter;
        g_variant_builder_init(&filter, G_VARIANT_TYPE_VARDICT);
        g_variant_builder_add(&filter, "{sv}", "Transport", g_variant_new_string("le"));
        bus.call(adapter, "org.bluez.Adapter1", "SetDiscoveryFilter",
                 g_variant_new("(a{sv})", &filter), bluez::always, off);
        bus.call(adapter, "org.bluez.Adapter1", "StartDiscovery", nullptr, bluez::always, off);
    }
    ~Watcher() {
        try {
            bus.call(adapter, "org.bluez.Adapter1", "StopDiscovery", nullptr, bluez::always, "");
        } catch (const ConnectionError &) {
        }
    }
    Watcher(const Watcher &) = delete;
    Watcher &operator=(const Watcher &) = delete;

    void checkRunning() {
        if (Clock::now() < next)
            return;
        next = Clock::now() + std::chrono::milliseconds(250);
        if (bus.look(devices, bluez::always) != adapter)
            throw ConnectionError(tr("Bluetooth is off or missing on this PC."));
        for (auto &d : devices)
            // A connected strip is silent. BlueZ keeps it connected if this program was killed.
            if (!d.name.empty() && (d.signal || d.connected) &&
                d.path.compare(0, adapter.size() + 1, adapter + "/") == 0)
                seen(d.name, d.path, d.signal);
    }
};

/// Talks to the strip with this PC's own Bluetooth. It does not have to be paired.
class Link : public StripLink {
    static constexpr const char *DEVICE = "org.bluez.Device1";
    const std::atomic<bool> &go;
    bluez::Bus bus;
    std::string device, characteristic;

    bool property(const char *name) {
        auto reply = bus.call(device, "org.freedesktop.DBus.Properties", "Get",
                              g_variant_new("(ss)", DEVICE, name), go,
                              tr("Lost the connection to the strip."));
        GVariant *value = nullptr;
        g_variant_get(reply.get(), "(v)", &value);
        bluez::Variant owner(value, g_variant_unref);
        return g_variant_is_of_type(value, G_VARIANT_TYPE_BOOLEAN) && g_variant_get_boolean(value);
    }
    /// BlueZ would keep the strip connected, even after this program has ended.
    void close() {
        try {
            bus.call(device, DEVICE, "Disconnect", nullptr, bluez::always, "", 3000);
        } catch (const ConnectionError &) {
        }
    }
    void open() {
        const auto failed = tr("Could not connect to the strip.");
        bus.call(device, DEVICE, "Connect", nullptr, go, failed, 15000);
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while (!property("ServicesResolved")) {
            if (!go || std::chrono::steady_clock::now() > deadline || !property("Connected"))
                throw ConnectionError(failed);
            sleepFor(50);
        }
        std::string service;
        std::vector<std::pair<std::string, std::string>> candidates;
        bus.objects(go, [&](const std::string &path, GVariant *interfaces) {
            if (path.compare(0, device.size() + 1, device + "/"))
                return;
            auto s = bus.properties(interfaces, "org.bluez.GattService1");
            if (s && bus.text(s.get(), "UUID") == "0000ffe0-0000-1000-8000-00805f9b34fb")
                service = path;
            auto c = bus.properties(interfaces, "org.bluez.GattCharacteristic1");
            if (c && bus.text(c.get(), "UUID") == "0000ffe1-0000-1000-8000-00805f9b34fb")
                candidates.push_back({path, bus.text(c.get(), "Service")});
        });
        for (auto &c : candidates)
            if (c.second == service)
                characteristic = c.first;
        if (characteristic.empty())
            throw ConnectionError(failed);
    }

  public:
    Link(const Address &address, const std::atomic<bool> &keepGoing)
        : go(keepGoing), device(address) {
        try {
            open();
        } catch (...) {
            close();
            throw;
        }
    }
    ~Link() override { close(); }
    Link(const Link &) = delete;
    Link &operator=(const Link &) = delete;

    void write(const Bytes &command) override {
        GVariantBuilder options;
        g_variant_builder_init(&options, G_VARIANT_TYPE_VARDICT);
        g_variant_builder_add(&options, "{sv}", "type", g_variant_new_string("command"));
        auto bytes =
            g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, command.data(), command.size(), 1);
        bus.call(characteristic, "org.bluez.GattCharacteristic1", "WriteValue",
                 g_variant_new("(@aya{sv})", bytes, &options), go,
                 tr("The strip did not take the command."), 4000);
    }
    bool connected() override {
        try {
            return property("Connected");
        } catch (const ConnectionError &) {
            return false;
        }
    }
    /// Never known: BlueZ only listens after it asked the strip for notifications. The strip
    /// sometimes never answers that, and BlueZ then ends the connection.
    bool passwordRejected() const override { return false; }
};
} // namespace ble
