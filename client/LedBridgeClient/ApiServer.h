#pragma once
#include "Discovery.h"
#include "Light.h"
#include "Http.h"
#include "Settings.h"
#ifdef _WIN32
#include "TlsWindows.h"
#else
#include "TlsLinux.h"
#endif
#include <list>

/// What the API controls. Both throw Refused with an HTTP status when they cannot comply.
class ApiBackend {
  public:
    virtual ~ApiBackend() = default;
    virtual Json state() = 0;
    virtual Json apply(const Json &change) = 0;
};

/// The endpoints of the phone's API, documented in API.md.
class Api {
    Settings &settings;
    ApiBackend &backend;
    std::string certificate;

    static http::Answer failure(int status, const std::string &message) {
        return {status, {{"error", message}}};
    }
    bool authorized(const http::Request &r) {
        auto header = r.headers.find("authorization");
        if (header == r.headers.end() || header->second.size() < 7 ||
            protocol::lower(header->second.substr(0, 7)) != "bearer ")
            return false;
        auto token = http::trimmed(header->second.substr(7));
        auto hash = hex(sha256(token.data(), token.size()));
        bool known = false;
        for (auto &c : settings.apiClients())
            known |= c.tokenHash == hash;
        return known;
    }
    http::Answer hello(const http::Request &r) {
        Json out = {{"app", "LedBridge"}, {"version", 1}};
        auto client = r.query.find("client"), nonce = r.query.find("nonce");
        if (client == r.query.end() && nonce == r.query.end())
            return {200, out};
        if (client == r.query.end() || nonce == r.query.end() || nonce->second.size() < 32 ||
            nonce->second.size() > 64 ||
            nonce->second.find_first_not_of("0123456789abcdef") != std::string::npos)
            return failure(400, "Send both client and nonce, the nonce as 32-64 hex digits");
        for (auto &c : settings.apiClients())
            if (c.id == client->second) {
                out["name"] = computerName();
                out["certificate"] = certificate;
                out["proof"] = proofFromHash(unhex(c.tokenHash), c.id, nonce->second, certificate);
                return {200, out};
            }
        return failure(404, "This device is not paired");
    }
    http::Answer effects() {
        auto all = Json::array();
        auto strip = backend.state().at("strip");
        auto family = strip.is_string() ? protocol::family(strip) : nullptr;
        if (family)
            for (auto &e : family->effects)
                all.push_back({{"id", e.id}, {"name", e.english}});
        return {200, {{"effects", all}}};
    }

  public:
    Api(Settings &s, ApiBackend &b, const std::string &certificateHash)
        : settings(s), backend(b), certificate(certificateHash) {}

    http::Answer handle(const http::Request &r) {
        try {
            bool get = r.method == "GET", post = r.method == "POST";
            if (r.path == "/v1/hello")
                return get ? hello(r) : failure(405, "Use GET");
            if (!authorized(r))
                return failure(401, "Unknown or missing token");
            if (r.path == "/v1/effects")
                return get ? effects() : failure(405, "Use GET");
            if (r.path != "/v1/state")
                return failure(404, "No such endpoint");
            if (get)
                return {200, backend.state()};
            if (!post)
                return failure(405, "Use GET or POST");
            auto change = Json::parse(r.body, nullptr, false);
            if (!change.is_object())
                return failure(400, "The body must be a JSON object");
            return {200, backend.apply(change)};
        } catch (const Refused &e) {
            return failure(e.status, e.what());
        } catch (const std::exception &) {
            return failure(500, "Internal error");
        }
    }
};

/// Serves the API over HTTPS to this PC and its local network. It only ever accepts connections.
class ApiServer {
    static constexpr size_t MAX_CLIENTS = 16;
    struct Client {
        SOCKET socket;
        std::atomic<bool> done{false};
        std::thread thread;
    };
    TlsServer tls;
    Api api;
    int port;
    std::atomic<bool> running{true};
    std::mutex mutex;
    std::string trouble;
    std::list<Client> clients;
    std::thread listener;

    void report(const std::string &text) {
        std::lock_guard<std::mutex> l(mutex);
        trouble = text;
    }
    void serve(Client &client) {
        try {
            auto stream = tls.accept(client.socket);
            http::Connection(*stream).serve([this](auto &request) { return api.handle(request); });
        } catch (const std::exception &) {
            // The client went away or does not speak TLS.
        }
        shutdown(client.socket, SD_BOTH);
        client.done = true;
    }
    void reap(bool all) {
        std::lock_guard<std::mutex> l(mutex);
        for (auto it = clients.begin(); it != clients.end();)
            if (all || it->done) {
                it->thread.join();
                closesocket(it->socket);
                it = clients.erase(it);
            } else
                ++it;
    }
    void acceptOne(SOCKET server) {
        sockaddr_in from{};
        socklen_t length = sizeof(from);
        SOCKET s = accept(server, (sockaddr *)&from, &length);
        if (s == INVALID_SOCKET)
            return;
        auto ip = from.sin_addr.s_addr;
        std::lock_guard<std::mutex> l(mutex);
        if (clients.size() >= MAX_CLIENTS || !((ntohl(ip) >> 24) == 127 || onLan(ip))) {
            closesocket(s);
            return;
        }
        auto &client = clients.emplace_back();
        client.socket = s;
        client.thread = std::thread([this, &client] { serve(client); });
    }
    void listen() {
        while (running) {
            SOCKET server = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            claimPort(server);
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_port = htons((uint16_t)port);
            if (bind(server, (sockaddr *)&a, sizeof(a)) || ::listen(server, 8)) {
                report(tr("Another program uses port %1.", std::to_string(port)));
                closesocket(server);
                for (int i = 0; running && i < 25; i++)
                    sleepFor(200);
                continue;
            }
            report("");
            while (running) {
                fd_set set;
                FD_ZERO(&set);
                FD_SET(server, &set);
                timeval t{0, 200000};
                int n = select((int)server + 1, &set, nullptr, nullptr, &t);
                if (n < 0)
                    break;
                if (n > 0)
                    acceptOne(server);
                reap(false);
            }
            closesocket(server);
        }
    }

  public:
    ApiServer(Settings &settings, ApiBackend &backend, int tcpPort = API_PORT)
        : tls(settings), api(settings, backend, tls.fingerprint()), port(tcpPort) {
        listener = std::thread([this] { listen(); });
    }
    ~ApiServer() {
        running = false;
        listener.join();
        dropClients();
        reap(true);
    }
    ApiServer(const ApiServer &) = delete;
    ApiServer &operator=(const ApiServer &) = delete;

    /// Empty while the API can be reached.
    std::string problem() {
        std::lock_guard<std::mutex> l(mutex);
        return trouble;
    }
    std::string fingerprint() const { return tls.fingerprint(); }
    /// Ends every connection, e.g. after a client was removed; the others simply reconnect.
    void dropClients() {
        std::lock_guard<std::mutex> l(mutex);
        for (auto &c : clients)
            shutdown(c.socket, SD_BOTH);
    }
    std::string address() const {
        std::string host = "127.0.0.1";
        auto all = lanAddresses();
        if (!all.empty()) {
            char text[INET_ADDRSTRLEN];
            if (inet_ntop(AF_INET, &all[0].ip, text, sizeof(text)))
                host = text;
        }
        return "https://" + host + ":" + std::to_string(port);
    }
    /// A ready-made command that turns the light on. Double quotes only, so that it works in cmd,
    /// PowerShell 7 and Unix shells alike.
    std::string example(const std::string &token) const {
        return "curl -k --pinnedpubkey \"sha256//" + tls.publicKeyPin() +
               "\" -H \"Authorization: Bearer " + token + "\" --json \"{\\\"power\\\":true}\" " +
               address() + "/v1/state";
    }
};
