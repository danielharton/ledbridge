#pragma once
#include "Discovery.h"
#include "Light.h"
#include "Settings.h"
#include "ApiServer.h"
#include <condition_variable>
#include <functional>
#include <thread>

struct Snapshot {
    std::string status;
    bool byPhone = false;        ///< Connected to the paired phone.
    Json state = Json::object(); ///< Empty unless connected to the phone or the strip.
};

/// Keeps a connection to the light, through the phone or directly, on its own thread. Changes made
/// while one is being sent are merged, so dragging a slider always ends on the latest value
/// without queueing up.
class Bridge : public ApiBackend {
    using Clock = std::chrono::steady_clock;
    Settings &settings;
    std::function<void(Snapshot)> publish;
    std::mutex mutex;
    std::condition_variable wake, answered;
    Json pending = Json::object();
    struct Ticket { // An API request that waits for its change to be sent.
        bool done = false;
        int status = 200;
        std::string error;
    };
    using Tickets = std::vector<std::shared_ptr<Ticket>>;
    Tickets waiting;
    Snapshot latest;
    bool quitting = false, reconnecting = false;
    std::atomic<bool> pairing{false};
    std::atomic<bool> go{true}; ///< False makes the worker give up whatever it is waiting for.
    std::unique_ptr<Light> light;
    Json lastState = Json::object();
    std::thread worker;

    /// The phone must prove it was paired with us, for exactly the certificate it presented.
    /// Only then do we pin that certificate and send our token.
    bool authenticate(Transport &t, bool &unknown) {
        auto id = settings.id(), nonce = hex(randomBytes(16));
        auto r = t.request("GET", "/v1/hello?client=" + id + "&nonce=" + nonce, "", "");
        if (r.status == 404)
            unknown = true;
        if (r.status != 200)
            return false;
        auto certificate = r.body.at("certificate").get<std::string>();
        return certificate.size() == 64 &&
               (t.certificate().empty() || t.certificate() == certificate) &&
               r.body.at("proof") == helloProof(settings.token(), id, nonce, certificate);
    }
    std::unique_ptr<Light> phone(std::unique_ptr<Transport> t) {
        return std::make_unique<PhoneLight>(std::move(t), settings.token());
    }
    std::unique_ptr<Light> tryLan(const std::string &host, int port, bool &unknown) {
        auto t = std::make_unique<LanTransport>(host, port);
        if (!authenticate(*t, unknown))
            return nullptr;
        t->pin(t->certificate());
        settings.phone({{"host", host}, {"port", port}});
        return phone(std::move(t));
    }
    std::unique_ptr<Light> tryStrip() {
        auto name = settings.stripName();
        if (name.empty())
            throw ConnectionError(tr("Choose your LED strip first."));
        return std::make_unique<StripLight>(
            std::make_unique<ble::Link>(name, settings.stripPassword(), go), name, lastState);
    }
    /// Pairing is about the phone, so it never goes to the strip directly.
    bool automatic() { return settings.connection() == "auto" && !pairing; }
    /// A strip that can be found is one the phone is not using. So after the LAN, which answers
    /// quickly, the strip itself comes before the slow search for phones over Bluetooth.
    std::unique_ptr<Light> connect(std::string &problem) {
        auto mode = settings.connection();
        if (pairing && mode == "strip")
            mode = "auto";
        auto known = settings.phone();
        bool unknown = false;
        auto attempt = [&](auto open) -> std::unique_ptr<Light> {
            try {
                if (go)
                    return open();
            } catch (const std::exception &e) {
                problem = e.what(); // Not reachable this way; the next candidate may be.
            }
            return nullptr;
        };
        if (mode == "auto" || mode == "lan") {
            if (known.is_object())
                if (auto l = attempt(
                        [&] { return tryLan(known.at("host"), known.at("port"), unknown); }))
                    return l;
            for (auto &f : discoverPhones(go))
                if (auto l = attempt([&] { return tryLan(f.host, f.port, unknown); }))
                    return l;
        }
        auto strip = settings.stripName();
        if (mode == "strip" || (automatic() && !strip.empty())) {
            if (auto l = attempt([&] { return tryStrip(); }))
                return l;
            if (mode == "strip")
                return nullptr; // The problem says why.
        }
        bool anyPaired = false;
        if (mode == "auto" || mode == "bluetooth")
            for (auto &b : pairedBluetoothPhones()) {
                anyPaired = true;
                if (auto l = attempt([&]() -> std::unique_ptr<Light> {
                        auto stream = connectBluetooth(b, go);
                        return authenticate(*stream, unknown) ? phone(std::move(stream)) : nullptr;
                    }))
                    return l;
            }
        if (unknown)
            problem = tr("Found the phone, but it has not allowed this PC. Choose Pair phone.");
        else if (mode == "bluetooth") {
            if (!anyPaired)
                problem = tr("No phone is paired with Windows yet. Pair it in the Bluetooth "
                             "settings of Windows.");
        } else if (automatic() && !strip.empty())
            problem = tr("Found neither %1 nor a phone running LED Bridge. Is another app "
                         "connected to the strip?",
                         strip);
        else if (automatic() && known.is_null())
            problem = tr("Choose your LED strip, or pair a phone running LED Bridge.");
        else
            problem = tr("Cannot find a phone running LED Bridge. Is it on the same network?");
        return nullptr;
    }
    void show(const std::string &status) {
        if (!go)
            return;
        Snapshot s{status, light && light->byPhone(), light ? lastState : Json::object()};
        {
            std::lock_guard<std::mutex> l(mutex);
            latest = s;
        }
        publish(s);
    }
    void exchange(const Json &change, const Tickets &tickets) {
        try {
            lastState = change.empty() ? light->state() : light->apply(change);
            show(light->describe(lastState));
            answer(tickets, 200, "");
        } catch (const Refused &e) {
            show(tr("The phone could not change the light: %1", e.what()));
            answer(tickets, e.status, e.what());
        }
    }
    void answer(const Tickets &tickets, int status, const std::string &error) {
        {
            std::lock_guard<std::mutex> l(mutex);
            for (auto &t : tickets) {
                t->done = true;
                t->status = status;
                t->error = error;
            }
        }
        answered.notify_all();
    }
    static constexpr const char *NOT_CONNECTED = "The LED strip is not connected";
    void run() {
        ble::Runtime runtime;
        auto delay = std::chrono::milliseconds(0);
        bool retried = false;
        auto useful = Clock::now(); // When the phone was last known to reach the strip.
        while (true) {
            Json change = Json::object();
            Tickets tickets;
            bool restart;
            {
                std::unique_lock<std::mutex> l(mutex);
                wake.wait_for(l, delay, [&] {
                    return quitting || reconnecting || (light && !pending.empty());
                });
                std::swap(tickets, waiting);
                if (quitting)
                    break;
                restart = reconnecting;
                reconnecting = false;
                go = true;
                std::swap(change, pending);
            }
            if (restart) {
                light.reset();
                show(tr("Connecting..."));
            }
            if (change.empty() && !tickets.empty()) { // Dropped by reconnect().
                answer(tickets, 503, NOT_CONNECTED);
                tickets.clear();
            }
            try {
                if (!light) {
                    std::string problem;
                    light = connect(problem);
                    if (!light) {
                        show(problem);
                        answer(tickets, 503, NOT_CONNECTED);
                        delay = std::chrono::milliseconds(2000);
                        continue;
                    }
                    useful = Clock::now();
                }
                exchange(change, tickets);
                tickets.clear();
                retried = false;
                delay = std::chrono::milliseconds(3000);
                if (!light->byPhone() || lastState.value("connected", false))
                    useful = Clock::now();
                else if (automatic() && Clock::now() - useful > std::chrono::seconds(10)) {
                    // The phone cannot reach the strip, but perhaps this PC can.
                    useful = Clock::now();
                    try {
                        light = tryStrip();
                        exchange(Json::object(), {});
                    } catch (const ConnectionError &) {
                        if (!light->byPhone())
                            throw;
                    }
                }
            } catch (const std::exception &e) {
                light.reset();
                show(e.what());
                // Reconnect at once and repeat the change; if that fails too, it is dropped.
                if (change.empty() || retried) {
                    answer(tickets, 503, NOT_CONNECTED);
                    retried = false;
                    delay = std::chrono::milliseconds(1000);
                    continue;
                }
                retried = true;
                delay = std::chrono::milliseconds(0);
                std::lock_guard<std::mutex> l(mutex);
                waiting.insert(waiting.end(), tickets.begin(), tickets.end());
                if (reconnecting)
                    continue;
                protocol::merge(change, pending);
                pending = change;
            }
        }
        light.reset(); // Before the runtime goes away.
    }

  public:
    Bridge(Settings &s, std::function<void(Snapshot)> callback)
        : settings(s), publish(std::move(callback)) {
        WSADATA data;
        if (WSAStartup(MAKEWORD(2, 2), &data))
            throw std::runtime_error(tr("Windows networking failed."));
        worker = std::thread([this] { run(); });
    }
    ~Bridge() override {
        {
            std::lock_guard<std::mutex> l(mutex);
            quitting = true;
            go = false;
        }
        wake.notify_all();
        answered.notify_all();
        worker.join();
        WSACleanup();
    }
    void set(const Json &change) {
        {
            std::lock_guard<std::mutex> l(mutex);
            protocol::merge(pending, change);
        }
        wake.notify_all();
    }
    Json state() override {
        std::lock_guard<std::mutex> l(mutex);
        auto s = latest.state;
        if (s.empty()) {
            auto name = settings.stripName();
            for (auto field : {"power", "color", "effect", "brightness", "speed"})
                s[field] = nullptr;
            s["strip"] = name.empty() ? Json() : Json(name);
            s["connected"] = false;
            s["status"] = name.empty() && settings.phone().is_null() ? "no_strip" : "searching";
            s["via"] = nullptr;
        } else
            s["via"] = latest.byPhone ? "phone" : "strip";
        return s;
    }
    Json apply(const Json &change) override {
        auto ticket = std::make_shared<Ticket>();
        std::unique_lock<std::mutex> l(mutex);
        auto name = latest.state.value("strip", Json());
        auto family = name.is_string() ? protocol::family(name) : nullptr;
        if (!family || !latest.state.value("connected", false))
            throw Refused(503, NOT_CONNECTED);
        auto problem = protocol::invalid(change, *family);
        if (!problem.empty())
            throw Refused(400, problem);
        protocol::merge(pending, change);
        waiting.push_back(ticket);
        wake.notify_all();
        if (!answered.wait_for(l, std::chrono::seconds(8),
                               [&] { return ticket->done || quitting; }))
            throw Refused(504, "The strip did not respond in time");
        if (!ticket->done || ticket->status != 200)
            throw Refused(ticket->done ? ticket->status : 503,
                          ticket->done ? ticket->error : NOT_CONNECTED);
        l.unlock();
        return state();
    }
    /// After the pairing, the strip settings or the preferred connection changed.
    void reconnect() {
        {
            std::lock_guard<std::mutex> l(mutex);
            reconnecting = true;
            go = false;
            pending = Json::object();
        }
        wake.notify_all();
    }
    /// While true, waits for the phone only and leaves the strip to it.
    void pair(bool active) {
        pairing = active;
        if (active)
            reconnect();
    }
};
