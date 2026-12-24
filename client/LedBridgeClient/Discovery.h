#pragma once
#include "Transport.h"
#include <iphlpapi.h>
#include <ws2bth.h>
#include <bluetoothapis.h>
#include <algorithm>

inline constexpr int API_PORT = 43330, DISCOVERY_PORT = 53329;
/// 4c454442-7269-6467-6500-000000000001, the phone's Bluetooth serial service.
inline constexpr GUID BLUETOOTH_SERVICE = {
    0x4c454442, 0x7269, 0x6467, {0x65, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01}};

inline bool privateIp(uint32_t networkOrder) {
    auto a = ntohl(networkOrder);
    return (a >> 24) == 10 || (a >> 20) == 0xac1 || (a >> 16) == 0xc0a8;
}
struct LanAddress {
    uint32_t ip, mask;
    bool routed;
};
/// Those of real networks come first; virtual adapters usually have no gateway.
inline std::vector<LanAddress> lanAddresses() {
    const ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER |
                        GAA_FLAG_INCLUDE_GATEWAYS;
    ULONG size = 16384, result;
    std::vector<unsigned char> data;
    IP_ADAPTER_ADDRESSES *p;
    do {
        data.resize(size);
        p = (IP_ADAPTER_ADDRESSES *)data.data();
        result = GetAdaptersAddresses(AF_INET, flags, nullptr, p, &size);
    } while (result == ERROR_BUFFER_OVERFLOW);
    std::vector<LanAddress> out;
    if (result != NO_ERROR)
        return out;
    for (; p; p = p->Next)
        if (p->OperStatus == IfOperStatusUp && p->IfType != IF_TYPE_SOFTWARE_LOOPBACK &&
            p->IfType != IF_TYPE_TUNNEL)
            for (auto u = p->FirstUnicastAddress; u; u = u->Next) {
                auto ip = ((sockaddr_in *)u->Address.lpSockaddr)->sin_addr.s_addr;
                if (privateIp(ip) && u->OnLinkPrefixLength > 0 && u->OnLinkPrefixLength <= 32)
                    out.push_back({ip, htonl(0xffffffffUL << (32 - u->OnLinkPrefixLength)),
                                   p->FirstGatewayAddress != nullptr});
            }
    std::stable_partition(out.begin(), out.end(), [](auto &a) { return a.routed; });
    return out;
}
inline bool onLan(uint32_t ip) {
    if (privateIp(ip))
        for (auto a : lanAddresses())
            if ((a.ip & a.mask) == (ip & a.mask))
                return true;
    return false;
}

struct FoundPhone {
    std::string host;
    int port;
};
/// Asks every local subnet for phones running LED Bridge. An answer proves nothing yet.
inline std::vector<FoundPhone> discoverPhones(const std::atomic<bool> &running) {
    std::vector<FoundPhone> found;
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET)
        return found;
    BOOL yes = TRUE;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, (char *)&yes, sizeof(yes));
    auto probe = Json{{"app", "LedBridge"}, {"version", 1}, {"role", "client"}}.dump();
    for (auto a : lanAddresses()) {
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_port = htons(DISCOVERY_PORT);
        to.sin_addr.s_addr = a.ip | ~a.mask;
        sendto(s, probe.data(), (int)probe.size(), 0, (sockaddr *)&to, sizeof(to));
    }
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1200);
    while (running && std::chrono::steady_clock::now() < deadline && found.size() < 16) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(s, &set);
        timeval t{0, 200000};
        if (select(0, &set, nullptr, nullptr, &t) <= 0)
            continue;
        char buffer[2048];
        sockaddr_in from{};
        int length = sizeof(from);
        int n = recvfrom(s, buffer, sizeof(buffer), 0, (sockaddr *)&from, &length);
        if (n <= 0 || !onLan(from.sin_addr.s_addr))
            continue;
        try {
            auto j = Json::parse(buffer, buffer + n);
            int port = j.at("port");
            if (j.at("app") != "LedBridge" || j.at("version") != 1 || j.at("role") != "bridge" ||
                port < 1024 || port > 65535)
                continue;
            char ip[INET_ADDRSTRLEN];
            inet_ntop(AF_INET, &from.sin_addr, ip, sizeof(ip));
            found.push_back({ip, port});
        } catch (const Json::exception &) {
        }
    }
    closesocket(s);
    return found;
}

struct BluetoothPhone {
    BTH_ADDR address;
    std::string name;
};
/// Phones (and tablets) already paired in Windows; this never searches for new ones.
inline std::vector<BluetoothPhone> pairedBluetoothPhones() {
    std::vector<BluetoothPhone> out;
    BLUETOOTH_DEVICE_SEARCH_PARAMS search{};
    search.dwSize = sizeof(search);
    search.fReturnAuthenticated = TRUE;
    search.fReturnRemembered = TRUE;
    BLUETOOTH_DEVICE_INFO info{};
    info.dwSize = sizeof(info);
    auto find = BluetoothFindFirstDevice(&search, &info);
    if (!find)
        return out;
    do {
        auto kind = GET_COD_MAJOR(info.ulClassofDevice);
        if (info.fAuthenticated && (kind == COD_MAJOR_PHONE || kind == COD_MAJOR_COMPUTER)) {
            char name[BLUETOOTH_MAX_NAME_SIZE * 3] = "";
            WideCharToMultiByte(CP_UTF8, 0, info.szName, -1, name, sizeof(name), nullptr, nullptr);
            out.push_back({info.Address.ullLong, name});
        }
        info.dwSize = sizeof(info);
    } while (BluetoothFindNextDevice(find, &info));
    BluetoothFindDeviceClose(find);
    return out;
}
inline std::unique_ptr<Transport> connectBluetooth(const BluetoothPhone &phone,
                                                   const std::atomic<bool> &running) {
    SOCKET s = socket(AF_BTH, SOCK_STREAM, BTHPROTO_RFCOMM);
    if (s == INVALID_SOCKET)
        throw ConnectionError(tr("Bluetooth is off or missing on this PC."));
    auto stream = std::make_unique<StreamTransport>(s, "Bluetooth " + phone.name, running);
    u_long nonBlocking = 1;
    ioctlsocket(s, FIONBIO, &nonBlocking);
    SOCKADDR_BTH to{};
    to.addressFamily = AF_BTH;
    to.btAddr = phone.address;
    to.serviceClassId = BLUETOOTH_SERVICE;
    if (connect(s, (sockaddr *)&to, sizeof(to)) == SOCKET_ERROR &&
        WSAGetLastError() != WSAEWOULDBLOCK)
        throw ConnectionError(
            tr("LED Bridge is not running on %1, or it is out of range.", phone.name));
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(12);
    while (running && std::chrono::steady_clock::now() < deadline) {
        fd_set done, failed;
        FD_ZERO(&done);
        FD_ZERO(&failed);
        FD_SET(s, &done);
        FD_SET(s, &failed);
        timeval t{0, 200000};
        if (select(0, nullptr, &done, &failed, &t) <= 0)
            continue;
        if (FD_ISSET(s, &failed))
            break;
        return stream;
    }
    throw ConnectionError(
        tr("LED Bridge is not running on %1, or it is out of range.", phone.name));
}
