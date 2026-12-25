#pragma once
#include "Transport.h"
#include <algorithm>

inline constexpr int API_PORT = 43330, DISCOVERY_PORT = 53329;

inline bool privateIp(uint32_t networkOrder) {
    auto a = ntohl(networkOrder);
    return (a >> 24) == 10 || (a >> 20) == 0xac1 || (a >> 16) == 0xc0a8;
}
struct LanAddress {
    uint32_t ip, mask;
    bool routed;
};
/// Those of real networks come first; virtual adapters usually have no gateway.
inline std::vector<LanAddress> lanAddresses();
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
    int yes = 1;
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
        if (select((int)s + 1, &set, nullptr, nullptr, &t) <= 0)
            continue;
        char buffer[2048];
        sockaddr_in from{};
        socklen_t length = sizeof(from);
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

#ifdef _WIN32
#include "DiscoveryWindows.h"
#else
#include "DiscoveryLinux.h"
#endif
