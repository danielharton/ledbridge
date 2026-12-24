#pragma once
#include "StripLink.h"
#include <mutex>
#include <thread>

/// Watches for LED controllers nearby while it exists. Both callbacks run on other threads.
class StripSearch {
    using Seen = std::function<void(const std::string &name, int signal)>;
    using Failed = std::function<void(const std::string &problem)>;
    struct Shared {
        std::mutex mutex;
        bool open = true;
    };
    std::shared_ptr<Shared> shared = std::make_shared<Shared>();
    std::atomic<bool> go{true};
    std::thread thread;

    void run(const Seen &seen, const Failed &failed) {
        ble::Runtime runtime;
        while (go) {
            try {
                // Windows may still deliver an event while the watcher is being destroyed.
                ble::Watcher watcher(
                    [shared = shared, seen](const std::string &name, UINT64, int signal) {
                        std::lock_guard<std::mutex> l(shared->mutex);
                        if (shared->open && protocol::accepted(name))
                            seen(name, signal);
                    });
                while (go) {
                    Sleep(50);
                    watcher.checkRunning();
                }
            } catch (const std::exception &e) {
                failed(e.what());
                for (int i = 0; go && i < 40; i++)
                    Sleep(50);
            }
        }
    }

  public:
    StripSearch(Seen seen, Failed failed)
        : thread(
              [this, seen = std::move(seen), failed = std::move(failed)] { run(seen, failed); }) {}
    ~StripSearch() {
        {
            std::lock_guard<std::mutex> l(shared->mutex);
            shared->open = false;
        }
        go = false;
        thread.join();
    }
    StripSearch(const StripSearch &) = delete;
    StripSearch &operator=(const StripSearch &) = delete;
};
