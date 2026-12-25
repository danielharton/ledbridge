#pragma once
#include "Protocol.h"
#include "Transport.h"
#include <mutex>

/// A connection that can hand commands to the strip.
class StripLink {
  public:
    virtual ~StripLink() = default;
    virtual void write(const Bytes &command) = 0;
    virtual bool connected() = 0;
    virtual bool passwordRejected() const = 0;
};

#ifdef _WIN32
#include "BluetoothWindows.h"
#else
#include "BluetoothLinux.h"
#endif

namespace ble {
inline Address findStrip(const std::string &name, const std::atomic<bool> &go) {
    struct Found {
        std::mutex mutex;
        std::unique_ptr<Address> address;
    };
    auto found = std::make_shared<Found>();
    Watcher watcher([found, name](const std::string &seen, const Address &address, int) {
        std::lock_guard<std::mutex> l(found->mutex);
        if (seen == name)
            found->address = std::make_unique<Address>(address);
    });
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(6);
    while (go && std::chrono::steady_clock::now() < deadline) {
        sleepFor(20);
        watcher.checkRunning();
        std::lock_guard<std::mutex> l(found->mutex);
        if (found->address)
            return *found->address;
    }
    throw ConnectionError(
        tr("Cannot find %1. Is it on, nearby, and not connected to a phone?", name));
}

/// Finds the strip, connects and logs in.
inline std::unique_ptr<StripLink> connectStrip(const std::string &name, const std::string &password,
                                               const std::atomic<bool> &go) {
    auto address = findStrip(name, go);
    for (int attempt = 1;; attempt++) // The link can drop while it is being set up.
        try {
            auto link = std::make_unique<Link>(address, go);
            // The original app also waits before logging in; the controller needs a moment.
            sleepFor(300);
            std::time_t now = std::time(nullptr);
            link->write(protocol::login(password, *std::localtime(&now)));
            return link;
        } catch (const ConnectionError &) {
            if (attempt == 3 || !go)
                throw;
            sleepFor(300);
        }
}
} // namespace ble
