#pragma once
#include "Protocol.h"
#include "Transport.h"
#include <roapi.h>
#include <windows.devices.bluetooth.advertisement.h>
#include <windows.devices.bluetooth.genericattributeprofile.h>
#include <windows.devices.bluetooth.h>
#include <windows.foundation.h>
#include <windows.security.cryptography.h>
#include <winstring.h>
#include <wrl/client.h>
#include <functional>

/// A connection that can hand commands to the strip.
class StripLink {
  public:
    virtual ~StripLink() = default;
    virtual void write(const Bytes &command) = 0;
    virtual bool connected() = 0;
    virtual bool passwordRejected() const = 0;
};

namespace ble {
using Microsoft::WRL::ComPtr;
namespace wf = ABI::Windows::Foundation;
namespace bt = ABI::Windows::Devices::Bluetooth;
namespace adv = ABI::Windows::Devices::Bluetooth::Advertisement;
namespace gatt = ABI::Windows::Devices::Bluetooth::GenericAttributeProfile;
namespace streams = ABI::Windows::Storage::Streams;
namespace crypto = ABI::Windows::Security::Cryptography;

/// IBluetoothLEDevice3 as in the Windows SDK; MinGW's headers name it but do not define it.
MIDL_INTERFACE("aee9e493-44ac-40dc-af33-b2c13c01ca46") LeDevice3 : public IInspectable {
  public:
    using Services = wf::IAsyncOperation<gatt::GattDeviceServicesResult *>;
    virtual HRESULT STDMETHODCALLTYPE get_DeviceAccessInformation(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE RequestAccessAsync(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetGattServicesAsync(Services **) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetGattServicesWithCacheModeAsync(bt::BluetoothCacheMode,
                                                                        Services **) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetGattServicesForUuidAsync(GUID, Services **) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetGattServicesForUuidWithCacheModeAsync(
        GUID, bt::BluetoothCacheMode, Services **) = 0;
};
} // namespace ble
#ifdef __MINGW32__
__CRT_UUID_DECL(ble::LeDevice3, 0xaee9e493, 0x44ac, 0x40dc, 0xaf, 0x33, 0xb2, 0xc1, 0x3c, 0x01,
                0xca, 0x46)
#endif

namespace ble {
/// Every thread that uses this file's classes needs one.
struct Runtime {
    HRESULT result = RoInitialize(RO_INIT_MULTITHREADED);
    Runtime() = default;
    Runtime(const Runtime &) = delete;
    Runtime &operator=(const Runtime &) = delete;
    ~Runtime() {
        if (SUCCEEDED(result))
            RoUninitialize();
    }
};

inline void check(HRESULT hr, const std::string &what) {
    if (SUCCEEDED(hr))
        return;
    char code[16];
    snprintf(code, sizeof(code), " (%08lx)", (unsigned long)hr);
    throw ConnectionError(what + code);
}
class Name { // An HSTRING for the length of one call.
    HSTRING h = nullptr;

  public:
    explicit Name(const wchar_t *s) {
        check(WindowsCreateString(s, (UINT32)wcslen(s), &h), "Out of memory");
    }
    Name(const Name &) = delete;
    Name &operator=(const Name &) = delete;
    ~Name() { WindowsDeleteString(h); }
    operator HSTRING() const { return h; }
};
template <class T> ComPtr<T> statics(const wchar_t *runtimeClass) {
    ComPtr<T> p;
    check(RoGetActivationFactory(Name(runtimeClass), __uuidof(T), (void **)p.GetAddressOf()),
          tr("Windows does not offer Bluetooth LE.").c_str());
    return p;
}

/// Waits for a Windows Runtime operation, but no longer than anyone wants its result.
template <class Operation, class Result>
void await(const ComPtr<Operation> &operation, Result *result, const std::atomic<bool> &go,
           const std::string &what, int milliseconds = 10000) {
    ComPtr<IAsyncInfo> info;
    check(operation->QueryInterface(__uuidof(IAsyncInfo), (void **)info.GetAddressOf()), what);
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
    while (true) {
        AsyncStatus status = AsyncStatus::Started;
        check(info->get_Status(&status), what);
        if (status == AsyncStatus::Completed)
            break;
        if (status == AsyncStatus::Error) {
            HRESULT error = E_FAIL;
            info->get_ErrorCode(&error);
            check(FAILED(error) ? error : E_FAIL, what);
        }
        if (status == AsyncStatus::Canceled || !go || std::chrono::steady_clock::now() > deadline) {
            info->Cancel();
            throw ConnectionError(what);
        }
        Sleep(5);
    }
    check(operation->GetResults(result), what);
}

/// Calls a function for each event. Windows calls it from its own threads.
template <class Handler, class Sender, class Args> class Callback : public Handler {
    std::atomic<ULONG> references{1};
    std::function<void(Args *)> function;

  public:
    explicit Callback(std::function<void(Args *)> f) : function(std::move(f)) {}
    virtual ~Callback() = default;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        if (!out)
            return E_POINTER;
        if (id == __uuidof(IUnknown) || id == __uuidof(Handler) || id == __uuidof(IAgileObject)) {
            *out = static_cast<Handler *>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG left = --references;
        if (!left)
            delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE Invoke(Sender *, Args *args) override {
        try {
            function(args);
        } catch (...) {
        }
        return S_OK;
    }
};

/// Reports every Bluetooth LE device that announces a name, until it is destroyed. The callback
/// runs on Windows' own threads. A device something is connected to stays silent.
class Watcher {
    using Handler = wf::ITypedEventHandler<adv::BluetoothLEAdvertisementWatcher *,
                                           adv::BluetoothLEAdvertisementReceivedEventArgs *>;
    using Received = Callback<Handler, adv::IBluetoothLEAdvertisementWatcher,
                              adv::IBluetoothLEAdvertisementReceivedEventArgs>;
    ComPtr<adv::IBluetoothLEAdvertisementWatcher> watcher;
    EventRegistrationToken token{};

    static std::string utf8(HSTRING text) {
        UINT32 length = 0;
        auto wide = WindowsGetStringRawBuffer(text, &length);
        int n = WideCharToMultiByte(CP_UTF8, 0, wide, (int)length, nullptr, 0, nullptr, nullptr);
        std::string out(n, '\0');
        WideCharToMultiByte(CP_UTF8, 0, wide, (int)length, out.data(), n, nullptr, nullptr);
        return out;
    }

  public:
    using Seen = std::function<void(const std::string &name, UINT64 address, int signal)>;

    explicit Watcher(Seen seen) {
        const auto off = tr("Bluetooth is off or missing on this PC.");
        ComPtr<IInspectable> object;
        check(RoActivateInstance(
                  Name(L"Windows.Devices.Bluetooth.Advertisement.BluetoothLEAdvertisementWatcher"),
                  object.GetAddressOf()),
              off);
        check(object->QueryInterface(__uuidof(adv::IBluetoothLEAdvertisementWatcher),
                                     (void **)watcher.GetAddressOf()),
              off);
        // Active: strips only tell their name when asked.
        check(watcher->put_ScanningMode(adv::BluetoothLEScanningMode_Active), off);
        ComPtr<Handler> handler;
        handler.Attach(new Received([seen](auto *args) {
            ComPtr<adv::IBluetoothLEAdvertisement> advertisement;
            HSTRING text = nullptr;
            UINT64 address = 0;
            INT16 signal = 0;
            if (FAILED(args->get_Advertisement(advertisement.GetAddressOf())) ||
                FAILED(advertisement->get_LocalName(&text)))
                return;
            auto name = utf8(text);
            WindowsDeleteString(text);
            if (!name.empty() && SUCCEEDED(args->get_BluetoothAddress(&address)) &&
                SUCCEEDED(args->get_RawSignalStrengthInDBm(&signal)))
                seen(name, address, signal);
        }));
        check(watcher->add_Received(handler.Get(), &token), off);
        HRESULT started = watcher->Start();
        if (FAILED(started)) {
            watcher->remove_Received(token);
            check(started, off);
        }
    }
    ~Watcher() {
        watcher->Stop();
        watcher->remove_Received(token);
    }
    Watcher(const Watcher &) = delete;
    Watcher &operator=(const Watcher &) = delete;

    void checkRunning() {
        auto status = adv::BluetoothLEAdvertisementWatcherStatus_Created;
        watcher->get_Status(&status);
        if (status == adv::BluetoothLEAdvertisementWatcherStatus_Aborted)
            throw ConnectionError(tr("Bluetooth is off or missing on this PC."));
    }
};

inline UINT64 findStrip(const std::string &name, const std::atomic<bool> &go) {
    auto found = std::make_shared<std::atomic<UINT64>>(0);
    Watcher watcher([found, name](const std::string &seen, UINT64 address, int) {
        if (seen == name)
            *found = address;
    });
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(6);
    while (go && !*found && std::chrono::steady_clock::now() < deadline) {
        Sleep(20);
        watcher.checkRunning();
    }
    if (!*found)
        throw ConnectionError(
            tr("Cannot find %1. Is it on, nearby, and not connected to a phone?", name));
    return *found;
}

/// Talks to the strip with this PC's own Bluetooth. It does not have to be paired in Windows.
class Link : public StripLink {
    using Handler =
        wf::ITypedEventHandler<gatt::GattCharacteristic *, gatt::GattValueChangedEventArgs *>;
    using Changed = Callback<Handler, gatt::IGattCharacteristic, gatt::IGattValueChangedEventArgs>;
    const std::atomic<bool> &go;
    ComPtr<crypto::ICryptographicBufferStatics> buffers;
    ComPtr<bt::IBluetoothLEDevice> device;
    ComPtr<gatt::IGattDeviceService> service;
    ComPtr<gatt::IGattCharacteristic> characteristic;
    EventRegistrationToken token{};
    std::shared_ptr<std::atomic<bool>> rejected = std::make_shared<std::atomic<bool>>(false);

    static constexpr GUID shortUuid(unsigned short id) {
        return {id, 0x0000, 0x1000, {0x80, 0x00, 0x00, 0x80, 0x5f, 0x9b, 0x34, 0xfb}};
    }
    template <class T> static void close(ComPtr<T> &object) {
        ComPtr<wf::IClosable> closable;
        if (object && SUCCEEDED(object->QueryInterface(__uuidof(wf::IClosable),
                                                       (void **)closable.GetAddressOf())))
            closable->Close();
        object.Reset();
    }
    /// Windows keeps the strip to itself until everything that uses it is closed.
    void close() {
        if (characteristic && token.value)
            characteristic->remove_ValueChanged(token);
        characteristic.Reset();
        token = {};
        close(service);
        close(device);
    }
    void open(UINT64 address, const std::string &password) {
        const auto failed = tr("Could not connect to the strip.");
        auto devices =
            statics<bt::IBluetoothLEDeviceStatics>(L"Windows.Devices.Bluetooth.BluetoothLEDevice");
        ComPtr<wf::IAsyncOperation<bt::BluetoothLEDevice *>> opening;
        check(devices->FromBluetoothAddressAsync(address, opening.GetAddressOf()), failed);
        await(opening, device.GetAddressOf(), go, failed);
        if (!device)
            throw ConnectionError(failed);

        ComPtr<LeDevice3> modern;
        check(device->QueryInterface(__uuidof(LeDevice3), (void **)modern.GetAddressOf()),
              tr("This needs Windows 10 version 1703 or newer."));
        ComPtr<LeDevice3::Services> findingServices;
        check(modern->GetGattServicesForUuidWithCacheModeAsync(shortUuid(0xffe0),
                                                               bt::BluetoothCacheMode_Uncached,
                                                               findingServices.GetAddressOf()),
              failed);
        ComPtr<gatt::IGattDeviceServicesResult> services;
        await(findingServices, services.GetAddressOf(), go, failed, 15000);
        ComPtr<wf::Collections::IVectorView<gatt::GattDeviceService *>> serviceList;
        check(services->get_Services(serviceList.GetAddressOf()), failed);
        if (FAILED(serviceList->GetAt(0, service.GetAddressOf()))) // Empty if the link dropped.
            throw ConnectionError(failed);

        ComPtr<gatt::IGattDeviceService3> modernService;
        check(service->QueryInterface(__uuidof(gatt::IGattDeviceService3),
                                      (void **)modernService.GetAddressOf()),
              failed);
        ComPtr<wf::IAsyncOperation<gatt::GattCharacteristicsResult *>> findingCharacteristics;
        check(modernService->GetCharacteristicsForUuidWithCacheModeAsync(
                  shortUuid(0xffe1), bt::BluetoothCacheMode_Uncached,
                  findingCharacteristics.GetAddressOf()),
              failed);
        ComPtr<gatt::IGattCharacteristicsResult> characteristics;
        await(findingCharacteristics, characteristics.GetAddressOf(), go, failed);
        ComPtr<wf::Collections::IVectorView<gatt::GattCharacteristic *>> characteristicList;
        check(characteristics->get_Characteristics(characteristicList.GetAddressOf()), failed);
        if (FAILED(characteristicList->GetAt(0, characteristic.GetAddressOf())))
            throw ConnectionError(failed);

        ComPtr<Handler> handler;
        handler.Attach(new Changed([rejected = rejected, buffers = buffers](auto *args) {
            ComPtr<streams::IBuffer> buffer;
            UINT32 size = 0;
            BYTE *data = nullptr;
            if (FAILED(args->get_CharacteristicValue(buffer.GetAddressOf())) ||
                FAILED(buffers->CopyToByteArray(buffer.Get(), &size, &data)))
                return;
            if (protocol::passwordRejected(Bytes(data, data + size)))
                *rejected = true;
            CoTaskMemFree(data);
        }));
        check(characteristic->add_ValueChanged(handler.Get(), &token), failed);
        // Only listen; do not write the descriptor that asks for notifications. The strip sometimes
        // never answers that, and Windows then blocks the connection for 30 seconds.

        // The original app also waits before logging in; the controller needs a moment.
        Sleep(300);
        std::time_t now = std::time(nullptr);
        write(protocol::login(password, *std::localtime(&now)));
    }

  public:
    Link(const std::string &name, const std::string &password, const std::atomic<bool> &keepGoing)
        : go(keepGoing) {
        buffers = statics<crypto::ICryptographicBufferStatics>(
            L"Windows.Security.Cryptography.CryptographicBuffer");
        auto address = findStrip(name, go);
        for (int attempt = 1;; attempt++) // The link can drop while it is being set up.
            try {
                open(address, password);
                return;
            } catch (const ConnectionError &) {
                close();
                if (attempt == 3 || !go)
                    throw;
                Sleep(300);
            }
    }
    ~Link() override { close(); }
    Link(const Link &) = delete;
    Link &operator=(const Link &) = delete;

    void write(const Bytes &command) override {
        const auto failed = tr("The strip did not take the command.");
        ComPtr<streams::IBuffer> buffer;
        check(buffers->CreateFromByteArray((UINT32)command.size(), (BYTE *)command.data(),
                                           buffer.GetAddressOf()),
              failed);
        ComPtr<wf::IAsyncOperation<gatt::GattCommunicationStatus>> writing;
        check(characteristic->WriteValueWithOptionAsync(
                  buffer.Get(), gatt::GattWriteOption_WriteWithoutResponse, writing.GetAddressOf()),
              failed);
        auto status = gatt::GattCommunicationStatus_Unreachable;
        await(writing, &status, go, failed, 4000);
        if (status != gatt::GattCommunicationStatus_Success)
            throw ConnectionError(tr("Lost the connection to the strip."));
    }
    bool connected() override {
        auto status = bt::BluetoothConnectionStatus_Disconnected;
        return SUCCEEDED(device->get_ConnectionStatus(&status)) &&
               status == bt::BluetoothConnectionStatus_Connected;
    }
    bool passwordRejected() const override { return *rejected; }
};
} // namespace ble
