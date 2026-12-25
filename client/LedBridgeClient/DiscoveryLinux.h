#pragma once
#include "Bluez.h"
#include <ifaddrs.h>
#include <net/if.h>
#include <net/route.h>
#include <set>
#include <sstream>

/// The phone's Bluetooth serial service.
inline constexpr const char *BLUETOOTH_SERVICE = "4c454442-7269-6467-6500-000000000001";

inline std::set<std::string> interfacesWithGateway() {
    std::set<std::string> out;
    std::ifstream f("/proc/net/route");
    std::string line, name;
    std::getline(f, line);
    while (std::getline(f, line)) {
        unsigned long destination = 1, gateway = 0, flags = 0;
        std::istringstream fields(line);
        fields >> name >> std::hex >> destination >> gateway >> flags;
        if (!destination && (flags & RTF_GATEWAY))
            out.insert(name);
    }
    return out;
}
inline std::vector<LanAddress> lanAddresses() {
    std::vector<LanAddress> out;
    ifaddrs *all = nullptr;
    if (getifaddrs(&all))
        return out;
    auto routed = interfacesWithGateway();
    for (auto p = all; p; p = p->ifa_next) {
        if (!p->ifa_addr || !p->ifa_netmask || p->ifa_addr->sa_family != AF_INET ||
            !(p->ifa_flags & IFF_UP) || !(p->ifa_flags & IFF_RUNNING) ||
            (p->ifa_flags & (IFF_LOOPBACK | IFF_POINTOPOINT)))
            continue;
        auto ip = ((sockaddr_in *)p->ifa_addr)->sin_addr.s_addr;
        auto mask = ((sockaddr_in *)p->ifa_netmask)->sin_addr.s_addr;
        if (privateIp(ip) && mask)
            out.push_back({ip, mask, routed.count(p->ifa_name) > 0});
    }
    freeifaddrs(all);
    std::stable_partition(out.begin(), out.end(), [](auto &a) { return a.routed; });
    return out;
}

using BluetoothPhone = bluez::Device;

/// Phones (and tablets) already paired with this PC; this never searches for new ones.
inline std::vector<BluetoothPhone> pairedBluetoothPhones() {
    const unsigned computer = 1, phone = 2;
    std::vector<BluetoothPhone> out, all;
    try {
        bluez::Bus().look(all, bluez::always);
    } catch (const ConnectionError &) {
        return out;
    }
    for (auto &d : all) {
        auto major = d.kind >> 8 & 0x1f;
        if (d.paired && (major == phone || major == computer))
            out.push_back(d);
    }
    return out;
}

/// BlueZ ends the connection when whoever asked for it leaves the bus.
class BluetoothTransport : public StreamTransport {
    std::unique_ptr<bluez::Bus> bus;

  public:
    BluetoothTransport(SOCKET s, const std::string &name, const std::atomic<bool> &running,
                       std::unique_ptr<bluez::Bus> owner)
        : StreamTransport(s, name, running), bus(std::move(owner)) {}
};
inline std::unique_ptr<Transport> connectBluetooth(const BluetoothPhone &phone,
                                                   const std::atomic<bool> &running) {
    const char *profile = "/com/lupbyte/ledbridge/phone";
    const auto failed = tr("LED Bridge is not running on %1, or it is out of range.", phone.name);
    int socket = -1;
    std::function<void(int)> connected = [&](int s) {
        if (socket >= 0)
            closesocket(socket);
        socket = s;
    };
    auto bus = std::make_unique<bluez::Bus>();
    bus->serveProfile(profile, &connected);
    GVariantBuilder options;
    g_variant_builder_init(&options, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&options, "{sv}", "Name", g_variant_new_string("LED Bridge"));
    g_variant_builder_add(&options, "{sv}", "Role", g_variant_new_string("client"));
    g_variant_builder_add(&options, "{sv}", "AutoConnect", g_variant_new_boolean(FALSE));
    bus->call("/org/bluez", "org.bluez.ProfileManager1", "RegisterProfile",
              g_variant_new("(osa{sv})", profile, BLUETOOTH_SERVICE, &options), running, failed);
    std::string problem;
    try {
        bus->call(phone.path, "org.bluez.Device1", "ConnectProfile",
                  g_variant_new("(s)", BLUETOOTH_SERVICE), running, failed, 15000);
    } catch (const ConnectionError &e) {
        problem = e.what();
    }
    for (int i = 0; problem.empty() && socket < 0 && running && i < 100; i++) {
        bus->iterate();
        sleepFor(10);
    }
    if (socket < 0)
        throw ConnectionError(problem.empty() ? failed : problem);
    fcntl(socket, F_SETFL, fcntl(socket, F_GETFL) | O_NONBLOCK);
    return std::make_unique<BluetoothTransport>(socket, "Bluetooth " + phone.name, running,
                                                std::move(bus));
}
