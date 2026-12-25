#pragma once
#include <iphlpapi.h>
#include <ws2bth.h>
#include <bluetoothapis.h>

/// 4c454442-7269-6467-6500-000000000001, the phone's Bluetooth serial service.
inline constexpr GUID BLUETOOTH_SERVICE = {
    0x4c454442, 0x7269, 0x6467, {0x65, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01}};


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

struct BluetoothPhone {
    BTH_ADDR address;
    std::string name;
};
/// Loaded by hand because Windows without Bluetooth support, such as Windows Server, may lack it.
struct BluetoothLibrary {
    HMODULE module = LoadLibraryExW(L"bthprops.cpl", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    decltype(&BluetoothFindFirstDevice) findFirst = nullptr;
    decltype(&BluetoothFindNextDevice) findNext = nullptr;
    decltype(&BluetoothFindDeviceClose) close = nullptr;

    BluetoothLibrary() {
        load(findFirst, "BluetoothFindFirstDevice");
        load(findNext, "BluetoothFindNextDevice");
        load(close, "BluetoothFindDeviceClose");
    }
    explicit operator bool() const { return findFirst && findNext && close; }

  private:
    template <class Function> void load(Function &function, const char *name) {
        if (module)
            function = (Function)(void *)GetProcAddress(module, name);
    }
};
/// Phones (and tablets) already paired with this PC; this never searches for new ones.
inline std::vector<BluetoothPhone> pairedBluetoothPhones() {
    static const BluetoothLibrary bluetooth;
    std::vector<BluetoothPhone> out;
    if (!bluetooth)
        return out;
    BLUETOOTH_DEVICE_SEARCH_PARAMS search{};
    search.dwSize = sizeof(search);
    search.fReturnAuthenticated = TRUE;
    search.fReturnRemembered = TRUE;
    BLUETOOTH_DEVICE_INFO info{};
    info.dwSize = sizeof(info);
    auto find = bluetooth.findFirst(&search, &info);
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
    } while (bluetooth.findNext(find, &info));
    bluetooth.close(find);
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
        if (select((int)s + 1, nullptr, &done, &failed, &t) <= 0)
            continue;
        if (FD_ISSET(s, &failed))
            break;
        return stream;
    }
    throw ConnectionError(
        tr("LED Bridge is not running on %1, or it is out of range.", phone.name));
}
