#include "Bridge.h"
#include <iostream>
#include <regex>
#include <set>

// Unlike the standard one, this also works in release builds.
#undef assert
#define assert(condition)                                                                          \
    ((condition) ? (void)0                                                                         \
                 : throw std::logic_error("Line " + std::to_string(__LINE__) + ": " #condition))

template <class F> static bool throws(F f) {
    try {
        f();
    } catch (const std::exception &) {
        return true;
    }
    return false;
}

/// Plays the phone's part of a Bluetooth channel on a loopback socket.
class FakePhone {
    SOCKET listener;
    std::thread thread;

  public:
    SOCKET client;
    std::vector<std::string> requests;
    /// Each reply is sent in the given pieces, to prove the client copes with split reads.
    explicit FakePhone(std::vector<std::vector<std::string>> replies) {
        listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t size = sizeof(a);
        assert(!bind(listener, (sockaddr *)&a, size) && !listen(listener, 1));
        getsockname(listener, (sockaddr *)&a, &size);
        client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        assert(!connect(client, (sockaddr *)&a, size));
        SOCKET peer = accept(listener, nullptr, nullptr);
        thread = std::thread([this, peer, replies] {
            for (auto &pieces : replies) {
                std::string text;
                char buffer[1024];
                size_t need = std::string::npos;
                while (text.size() < need) {
                    int n = (int)recv(peer, buffer, sizeof(buffer), 0);
                    if (n <= 0)
                        break;
                    text.append(buffer, n);
                    auto end = text.find("\r\n\r\n"), length = text.find("Content-Length: ");
                    if (end != std::string::npos)
                        need = end + 4 + std::atoi(text.c_str() + length + 16);
                }
                requests.push_back(text);
                for (auto &p : pieces) {
                    send(peer, p.data(), (int)p.size(), 0);
                    sleepFor(20);
                }
            }
            closesocket(peer);
        });
    }
    void finish() { thread.join(); }
    ~FakePhone() {
        if (thread.joinable())
            thread.join();
        closesocket(listener);
    }
};

static void hashing() {
    assert(hex(sha256("abc", 3)) ==
           "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    assert(unhex("00ff10") == (Bytes{0, 255, 16}));
    assert(throws([] { unhex("0"); }) && throws([] { unhex("zz"); }));
    // The same values are checked by the Android app's tests.
    assert(helloProof("00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff",
                      "0123456789abcdef0123456789abcdef", "ffeeddccbbaa99887766554433221100",
                      "aa11aa11aa11aa11aa11aa11aa11aa11aa11aa11aa11aa11aa11aa11aa11aa11") ==
           "f275ac2092e87fd58107e0b54dcea33ba0695857e2bc01d18b5ef38d96f6dcdb");
}
static void addresses() {
    for (auto ip : {0x0a010203u, 0xac100001u, 0xac1f0001u, 0xc0a82b07u})
        assert(privateIp(htonl(ip)));
    for (auto ip : {0x08080808u, 0x7f000001u, 0xac200001u, 0x64400001u})
        assert(!privateIp(htonl(ip)));
}
/// vectors.json is also what the other LED Bridge apps are tested against.
static void families() {
    std::ifstream f(VECTORS_FILE);
    auto vectors = Json::parse(f);
    std::string color = vectors.at("color");
    assert(vectors.at("families").size() > 10);
    for (auto &v : vectors.at("families")) {
        std::string name = v.at("name");
        auto family = protocol::family(name);
        assert(family && protocol::accepted(name));
        assert(hex(family->power(true)) == v.at("powerOn"));
        assert(hex(family->brightness(60)) == v.at("brightness60"));
        assert(hex(family->speed(100)) == v.at("speed100"));
        assert(family->hasColor() == !v.at("color").is_null());
        if (family->hasColor())
            assert(hex(family->color(color)) == v.at("color"));
        assert((int)family->effects.size() == v.at("effects"));
        if (!family->effects.empty())
            assert(hex(family->effect(family->effects[0].id)) == v.at("firstEffect"));
    }
    for (std::string name : vectors.at("unsupported"))
        assert(protocol::accepted(name) && !protocol::family(name));
    for (std::string name : vectors.at("ignored"))
        assert(!protocol::accepted(name));
}
static void changeRules() {
    auto &ble = *protocol::family("LEDBLE-01-1"), &sun = *protocol::family("LEDSUN-1"),
         &dmx = *protocol::family("LEDDMX-00-1");
    using protocol::invalid;
    assert(invalid({{"color", "#ff0000"}, {"power", true}, {"speed", 0}}, ble).empty());
    assert(!invalid({{"color", "#ff0000"}}, sun).empty());
    assert(invalid({{"effect", 157}}, ble).empty() && !invalid({{"effect", 158}}, ble).empty());
    assert(invalid({{"effect", 255}}, dmx).empty() && !invalid({{"effect", 211}}, dmx).empty());
    assert(!invalid({{"color", "red"}}, ble).empty() && !invalid({{"color", 5}}, ble).empty());
    assert(!invalid({{"brightness", 101}}, ble).empty() && !invalid({{"speed", 1.5}}, ble).empty());
    assert(!invalid({{"power", 1}}, ble).empty() && !invalid({{"colour", "#ff0000"}}, ble).empty());
    assert(!invalid(Json::object(), ble).empty() && !invalid(Json::array(), ble).empty());
    assert(!invalid({{"color", "#ff0000"}, {"effect", 140}}, ble).empty());
}
static void stripProtocol() {
    using namespace protocol;
    auto &ble = *family("LEDBLE-01-1");
    assert(hex(ble.power(false)) == "7eff040000ffff00ef");
    assert(ble.color("#FF80AB") == ble.color("#ff80ab")); // wxWidgets writes capitals.
    std::tm t{};
    t.tm_wday = 3;
    t.tm_hour = 21;
    t.tm_min = 5;
    assert(hex(login("A1234567", t)) == "2a02a12345677505af");
    t.tm_wday = t.tm_hour = t.tm_min = 0; // Sunday is day 7.
    assert(hex(login("a1234567", t)) == "2a02a1234567e000af");
    assert(passwordRejected({0x2a, 5, 1}) && !passwordRejected({0x2a, 5, 2}) &&
           !passwordRejected({}));
    assert(validPassword("a1B2c3D4") && !validPassword("a1b2c3") && !validPassword("a1b2c3zz"));
    assert(throws([&] { ble.color("red"); }) && throws([&] { ble.color("#ff800g"); }));

    Json pending = {{"power", false}};
    merge(pending, {{"color", "#000001"}});
    assert((pending == Json{{"power", true}, {"color", "#000001"}}));
    merge(pending, {{"effect", 140}, {"power", false}});
    assert((pending == Json{{"power", false}, {"effect", 140}}));
    merge(pending, {{"brightness", 5}});
    assert(pending["power"] == false && pending["brightness"] == 5);
}
struct FakeLink : StripLink {
    struct Log {
        std::vector<std::string> sent;
        bool up = true, rejected = false;
    };
    std::shared_ptr<Log> log;
    explicit FakeLink(std::shared_ptr<Log> l) : log(std::move(l)) {}
    void write(const Bytes &command) override {
        if (!log->up)
            throw ConnectionError("gone");
        log->sent.push_back(hex(command));
    }
    bool connected() override { return log->up; }
    bool passwordRejected() const override { return log->rejected; }
};
static void directLight() {
    auto log = std::make_shared<FakeLink::Log>();
    StripLight light(std::make_unique<FakeLink>(log), "LEDBLE-01-ABCD",
                     {{"strip", "LEDBLE-01-ABCD"}, {"brightness", 70}}, 0);
    auto s = light.state();
    assert(s["power"].is_null() && s["brightness"] == 70 && s["connected"] == true);
    assert(s["status"] == "ready" && s["strip"] == "LEDBLE-01-ABCD" && !light.byPhone());

    using Sent = std::vector<std::string>;
    s = light.apply({{"color", "#ff0050"}, {"brightness", 60}}); // Also turns the light on.
    assert((log->sent == Sent{"7eff040100ffff00ef", "7eff0503ff0050ffef", "7eff013c00ffffffef"}));
    assert(s["power"] == true && s["color"] == "#ff0050" && s["brightness"] == 60);
    log->sent.clear();
    s = light.apply({{"effect", 157}, {"speed", 80}});
    assert((log->sent == Sent{"7eff039d03ffffffef", "7eff025000ffffffef"}));
    assert(s["effect"] == 157 && s["color"].is_null());
    log->sent.clear();
    s = light.apply({{"power", false}, {"color", "#00ff00"}});
    assert((log->sent == Sent{"7eff050300ff00ffef", "7eff040000ffff00ef"}));
    assert(s["power"] == false && s["color"] == "#00ff00" && s["effect"].is_null());

    // What is known about one strip says nothing about another.
    StripLight other(std::make_unique<FakeLink>(log), "LEDBLE-01-EEEE", s, 0);
    assert(other.state()["color"].is_null());
    assert(throws([&] { StripLight(std::make_unique<FakeLink>(log), "LEDPHO-1", s, 0); }));

    log->rejected = true;
    assert(light.state()["status"] == "wrong_password");
    log->up = false;
    assert(throws([&] { light.state(); }) && throws([&] { light.apply({{"speed", 1}}); }));
}
static void bluetoothHttp() {
    std::atomic<bool> running{true};
    FakePhone phone(
        {{"HTTP/1.1 200 OK\r\nContent-Le", "ngth: 14\r\n\r\n{\"power\"", ":true}"},
         {"HTTP/1.1 503 Service Unavailable\r\ncontent-length: 13\r\n\r\n{\"error\":\"x\"}"},
         {"nonsense\r\n\r\n"}});
    StreamTransport t(phone.client, "test", running);
    auto r = t.request("GET", "/v1/state", "secret", "");
    assert(r.status == 200 && r.body.at("power") == true);
    r = t.request("POST", "/v1/state", "secret", "{\"power\":true}");
    assert(r.status == 503 && r.body.at("error") == "x");
    assert(throws([&] { t.request("GET", "/", "", ""); }));
    assert(throws([&] { t.request("GET", "/", "", ""); })); // The peer has hung up.
    phone.finish();
    assert(phone.requests[0].find("Authorization: Bearer secret\r\n") != std::string::npos);
    assert(phone.requests[1].find("\r\n\r\n{\"power\":true}") != std::string::npos);
    assert(phone.requests[2].find("Authorization") == std::string::npos);
}
static void lanRules() {
    LanTransport unpinned("127.0.0.1", 1);
    bool refused = false;
    try {
        unpinned.request("GET", "/v1/state", "secret", "");
    } catch (const std::logic_error &) {
        refused = true;
    } catch (const std::exception &) {
    }
    assert(refused);
    assert(throws([&] { unpinned.request("GET", "/v1/hello", "", ""); }));
}
static void settingsFile(const fs::path &directory) {
    fs::remove_all(directory);
    std::string id, token;
    {
        Settings s(directory);
        id = s.id();
        token = s.token();
        assert(id.size() == 32 && token.size() == 64 && s.phone().is_null());
        s.connection("bluetooth");
        assert(s.stripName().empty() && s.stripPassword() == "A1234567" && s.language().empty());
        s.language("ro");
        s.strip("LEDBLE-01-2222", "00112233");
        s.phone({{"host", "192.168.1.5"}, {"port", 43330}});
        auto code = Json::parse(s.pairingCode());
        assert(code.at("token") == token && code.at("id") == id && code.at("app") == "LedBridge");
    }
    std::ifstream f(directory / L"settings.json");
    std::string text((std::istreambuf_iterator<char>(f)), {});
    f.close();
#ifdef _WIN32
    assert(text.find(token) == std::string::npos);
#else
    assert((fs::status(directory / "settings.json").permissions() &
            (fs::perms::group_all | fs::perms::others_all)) == fs::perms::none);
    assert((fs::status(directory).permissions() & fs::perms::others_all) == fs::perms::none);
#endif
    Settings again(directory);
    assert(again.id() == id && again.token() == token && again.connection() == "bluetooth");
    assert(again.phone().at("host") == "192.168.1.5");
    again.unpair();
    assert(again.token() != token && again.id() != id && again.phone().is_null());
    assert(again.connection() == "bluetooth" && again.stripName() == "LEDBLE-01-2222");
    assert(again.language() == "ro" && !again.apiEnabled());

    auto apiToken = again.addApiClient("script");
    assert(again.apiClients().size() == 1 && again.apiClients()[0].name == "script");
    assert(again.apiClients()[0].tokenHash == hex(sha256(apiToken.data(), apiToken.size())));
    again.removeApiClient(again.apiClients()[0].id);
    assert(again.apiClients().empty());

    { // A portable copy from another PC, where Windows cannot unprotect the token.
        std::ofstream moved(directory / L"settings.json");
        moved << R"({"id":"x","token":"00","language":"en","strip":{"name":"LEDBLE-01-3333"}})";
    }
    Settings moved(directory);
    assert(moved.token().size() == 64 && moved.id() != "x");
    assert(moved.language() == "en" && moved.stripName() == "LEDBLE-01-3333");
}

/// Every text given to tr() and its relatives must have a Romanian translation.
static void translations() {
    std::set<std::string> used;
    std::regex call(
        R"re((?:\bw?tr|\bfail|\bheading|\bbutton)\((?:this, )?((?:"(?:[^"\\]|\\.)*"\s*)+))re");
    std::regex label(R"re(\{"[a-z]*", ("(?:[^"\\]|\\.)*")\})re");
    std::regex piece(R"re("((?:[^"\\]|\\.)*)")re");
    auto collect = [&](const std::string &text, const std::regex &pattern) {
        for (std::sregex_iterator m(text.begin(), text.end(), pattern), end; m != end; ++m) {
            std::string pieces = (*m)[1], whole;
            for (std::sregex_iterator p(pieces.begin(), pieces.end(), piece); p != end; ++p)
                whole += (*p)[1];
            for (size_t at; (at = whole.find("\\\"")) != std::string::npos;)
                whole.erase(at, 1);
            used.insert(whole);
        }
    };
    for (auto &file : fs::directory_iterator(SOURCE_DIRECTORY)) {
        if (file.path().extension() != ".h" && file.path().extension() != ".cpp")
            continue;
        std::ifstream f(file.path());
        std::string text((std::istreambuf_iterator<char>(f)), {});
        collect(text, call);
        if (file.path().filename() == "LedBridgeClient.cpp")
            collect(text, label);
    }
    assert(used.size() > 70);
    std::string missing;
    for (auto &text : used)
        if (text != "OK" && text != "English" && text != "Rom\xc3\xa2n\xc4\x83" &&
            !text::find(text.c_str()))
            missing += "\n  " + text;
    if (!missing.empty())
        throw std::logic_error("Not translated:" + missing);
    for (auto &p : text::ROMANIAN) {
        if (!used.count(p.en))
            throw std::logic_error(std::string("Translated but not used: ") + p.en);
        assert((std::strstr(p.en, "%1") != nullptr) == (std::strstr(p.ro, "%1") != nullptr));
    }
    text::romanian = true;
    assert(tr("%1 is ready.", "X") == "X este preg\xc4\x83tit\xc4\x83.");
    assert(protocol::family("LEDBLE-01-1")->effects[4].name() == "Pulsa\xc8\x9bie ro\xc8\x99ie");
    text::romanian = false;
    assert(tr("%1 is ready.", "X") == "X is ready.");
}

struct FakeBackend : ApiBackend {
    Json light = {{"strip", "LEDBLE-01-ABCD"}, {"connected", true}, {"power", false}};
    bool connected = true;
    Json state() override { return light; }
    Json apply(const Json &change) override {
        if (!connected)
            throw Refused(503, "The LED strip is not connected");
        auto problem = protocol::invalid(change, *protocol::family("LEDBLE-01-ABCD"));
        if (!problem.empty())
            throw Refused(400, problem);
        light.update(change);
        return light;
    }
};
struct TextStream : http::Stream {
    std::string in, out;
    explicit TextStream(std::string text) : in(std::move(text)) {}
    std::string read() override { // One byte at a time: the worst way a request can arrive.
        auto next = in.substr(0, 1);
        in.erase(0, 1);
        return next;
    }
    void write(const std::string &data) override { out += data; }
};
static std::string talk(const std::string &input) {
    TextStream stream(input);
    try {
        http::Connection(stream).serve([](const http::Request &r) -> http::Answer {
            return {200, {{"got", r.method + r.path + r.body}, {"x", r.query.count("x")}}};
        });
    } catch (const http::HungUp &) {
    }
    return stream.out;
}
/// The same rules as in the Android app's tests.
static void apiHttp() {
    auto two = talk("GET /a?x=1&y HTTP/1.1\r\n\r\nPOST /b HTTP/1.1\r\nContent-Length: 2\r\n\r\nhi");
    assert(two.find("\"GET/a\"") != std::string::npos && two.find("\"x\":1") != std::string::npos);
    assert(two.find("\"POST/bhi\"") != std::string::npos);
    auto closed = talk("GET /a HTTP/1.1\r\nConnection: close\r\n\r\nGET /b HTTP/1.1\r\n\r\n");
    assert(closed.find("/a") != std::string::npos && closed.find("/b") == std::string::npos);
    auto status = [](const std::string &input) { return talk(input).substr(9, 3); };
    assert(status("hello\r\n\r\n") == "400" && status("GET a HTTP/1.1\r\n\r\n") == "400");
    assert(status("GET / HTTP/2\r\n\r\n") == "400" &&
           status("GET / HTTP/1.1\r\nx\r\n\r\n") == "400");
    assert(status("POST / HTTP/1.1\r\nContent-Length: 5000\r\n\r\n") == "413");
    assert(status("POST / HTTP/1.1\r\nContent-Length: -1\r\n\r\n") == "400");
    assert(status("POST / HTTP/1.1\r\nContent-Length: 1\r\nContent-Length: 2\r\n\r\n") == "400");
    assert(status("POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n") == "411");
    assert(status("GET /" + std::string(9000, 'a') + " HTTP/1.1\r\n\r\n") == "431");
    assert(status("GET /" + std::string(9000, 'a')) == "431");
    assert(talk("").empty() && talk("GET / HT").empty());
}
/// Tries again while the listener starts, or while Windows reuses a connection that is just ending.
static Response insist(LanTransport &t, const std::string &path, const std::string &token) {
    for (int i = 0;; i++)
        try {
            return t.request("GET", path, token, "");
        } catch (const ConnectionError &) {
            if (i == 20)
                throw;
            sleepFor(100);
        }
}
/// The real server and the real client, over TLS on this PC.
static void apiServer(const fs::path &directory) {
    fs::remove_all(directory);
    Settings settings(directory);
    FakeBackend backend;
    const int port = 43339;
    std::string fingerprint;
    auto token = settings.addApiClient("test");
    {
        ApiServer server(settings, backend, port);
        for (int i = 0; i < 50 && !server.problem().empty(); i++)
            sleepFor(100);
        fingerprint = server.fingerprint();
        LanTransport t("127.0.0.1", port);
        auto hello = insist(t, "/v1/hello", "");
        assert(hello.status == 200 && hello.body.at("app") == "LedBridge");
        assert(t.certificate() == fingerprint);
        t.pin(fingerprint);
        assert(t.request("GET", "/v1/state", std::string(64, '0'), "").status == 401);
        assert(t.request("GET", "/v1/state", "", "").status == 401);
        assert(t.request("GET", "/v1/state", token, "").body.at("strip") == "LEDBLE-01-ABCD");
        assert(t.request("GET", "/v1/effects", token, "").body.at("effects").size() == 23);
        assert(t.request("GET", "/v1/nothing", token, "").status == 404);
        assert(t.request("DELETE", "/v1/state", token, "").status == 405);
        auto changed = t.request("POST", "/v1/state", token, "{\"color\":\"#ff0050\"}");
        assert(changed.status == 200 && changed.body.at("color") == "#ff0050");
        assert(t.request("POST", "/v1/state", token, "{\"color\":\"red\"}").status == 400);
        assert(t.request("POST", "/v1/state", token, "nonsense").status == 400);
        backend.connected = false;
        assert(t.request("POST", "/v1/state", token, "{\"power\":true}").status == 503);
        backend.connected = true;

        auto id = settings.apiClients()[0].id, nonce = std::string(32, 'a');
        auto proof = t.request("GET", "/v1/hello?client=" + id + "&nonce=" + nonce, "", "");
        assert(proof.body.at("proof") == helloProof(token, id, nonce, fingerprint));
        assert(t.request("GET", "/v1/hello?client=x&nonce=" + nonce, "", "").status == 404);
        assert(t.request("GET", "/v1/hello?client=" + id, "", "").status == 400);

        std::vector<std::thread> many;
        std::atomic<int> good{0};
        for (int i = 0; i < 8; i++)
            many.emplace_back([&] {
                try {
                    LanTransport own("127.0.0.1", port, fingerprint);
                    for (int k = 0; k < 10; k++)
                        good += own.request("GET", "/v1/state", token, "").status == 200;
                } catch (const std::exception &) {
                }
            });
        for (auto &m : many)
            m.join();
        assert(good == 80);
        assert(server.example(token).find("sha256//") != std::string::npos);
        settings.removeApiClient(id);
        server.dropClients();
        LanTransport again("127.0.0.1", port, fingerprint);
        assert(insist(again, "/v1/state", token).status == 401);
    }
    { // The certificate is still the same after a restart, or pinning would be useless.
        ApiServer server(settings, backend, port);
        assert(server.fingerprint() == fingerprint);
    }
#ifdef _WIN32
    auto key = settings.apiIdentity().at("key").get<std::string>();
    NCRYPT_PROV_HANDLE provider = 0;
    NCRYPT_KEY_HANDLE handle = 0;
    NCryptOpenStorageProvider(&provider, MS_KEY_STORAGE_PROVIDER, 0);
    if (NCryptOpenKey(provider, &handle, std::wstring(key.begin(), key.end()).c_str(), 0, 0) ==
        ERROR_SUCCESS)
        NCryptDeleteKey(handle, NCRYPT_SILENT_FLAG);
    NCryptFreeObject(provider);
#endif
}

/// LedBridgeTests live HOST PORT TOKEN: exercises a real phone or emulator.
static int live(const std::string &host, int port, const std::string &token) {
    LanTransport t(host, port);
    auto hello = t.request("GET", "/v1/hello", "", "");
    assert(hello.status == 200 && hello.body.at("app") == "LedBridge");
    auto certificate = t.certificate();
    assert(certificate.size() == 64);
    t.pin(certificate);
    auto state = t.request("GET", "/v1/state", token, "");
    std::cout << "state: " << state.status << " " << state.body.dump() << "\n";
    assert(state.status == 200);
    assert(t.request("GET", "/v1/state", std::string(64, '0'), "").status == 401);
    auto bad = t.request("POST", "/v1/state", token, "{\"color\":\"red\"}");
    std::cout << "bad colour: " << bad.status << " " << bad.body.dump() << "\n";
    assert(bad.status == 400);
    auto change =
        t.request("POST", "/v1/state", token, "{\"color\":\"#ff0050\",\"brightness\":60}");
    std::cout << "change: " << change.status << " " << change.body.dump() << "\n";
    auto begin = std::chrono::steady_clock::now();
    for (int i = 0; i < 20; i++)
        assert(t.request("GET", "/v1/state", token, "").status == 200);
    std::cout << "20 requests: "
              << std::chrono::duration_cast<std::chrono::milliseconds>(
                     std::chrono::steady_clock::now() - begin)
                     .count()
              << " ms\n";
    LanTransport wrong(host, port, std::string(64, 'a'));
    assert(throws([&] { wrong.request("GET", "/v1/state", token, ""); }));
    std::cout << "PASS: live API, wrong certificate refused\n";
    return 0;
}

/// LedBridgeTests strip NAME [PASSWORD COLOR...]: finds a real strip, or lists all
/// of them if NAME is ?. With a password it also
/// connects and shows the colors, which changes the light.
static int strip(const std::string &name, const std::vector<std::string> &rest) {
    ble::Runtime runtime;
    std::atomic<bool> go{true};
    auto begin = std::chrono::steady_clock::now();
    auto say = [&](const std::string &text) {
        std::cout << std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now() - begin)
                         .count()
                  << " ms: " << text << "\n";
    };
    if (name == "?") { // Lists every controller nearby.
        std::mutex mutex;
        std::set<std::string> found;
        ble::Watcher watcher([&](const std::string &seen, const ble::Address &, int signal) {
            std::lock_guard<std::mutex> l(mutex);
            if (protocol::accepted(seen) && found.insert(seen).second)
                say(seen + " " + std::to_string(signal) + " dBm" +
                    (protocol::family(seen) ? "" : ", not supported"));
        });
        for (int i = 0; i < 60; i++) {
            sleepFor(100);
            watcher.checkRunning();
        }
        return found.empty();
    }
    ble::findStrip(name, go);
    say("found " + name);
    if (rest.empty())
        return 0;
    {
        StripLight light(ble::connectStrip(name, rest[0], go), name, Json::object());
        say("connected and logged in");
        for (size_t i = 1; i < rest.size(); i++) {
            say(light.apply({{"color", rest[i]}}).dump());
            sleepFor(1200);
        }
        say(light.state().dump());
    }
    say("disconnected");
    ble::findStrip(name, go);
    say("free for others again");
    return 0;
}

/// LedBridgeTests phone: asks the first phone paired over Bluetooth for its state.
static int phone() {
    std::atomic<bool> go{true};
    auto phones = pairedBluetoothPhones();
    for (auto &p : phones)
        std::cout << "paired: " << p.name << "\n";
    if (phones.empty())
        return 1;
    auto connection = connectBluetooth(phones[0], go);
    for (int i = 0; i < 2; i++) {
        auto r = connection->request("GET", "/v1/state", "", "");
        std::cout << connection->name() << ": " << r.status << " " << r.body.dump() << "\n";
    }
    return 0;
}

int main(int argc, char **argv) {
    std::cout << std::unitbuf;
    try {
        Networking networking;
        if (argc == 5 && std::string(argv[1]) == "live")
            return live(argv[2], std::atoi(argv[3]), argv[4]);
        if (argc >= 3 && std::string(argv[1]) == "strip")
            return strip(argv[2], {argv + 3, argv + argc});
        if (argc == 2 && std::string(argv[1]) == "phone")
            return phone();
        if (argc != 2)
            throw std::runtime_error("Expected a folder for temporary files");
        hashing();
        addresses();
        families();
        changeRules();
        stripProtocol();
        directLight();
        bluetoothHttp();
        lanRules();
        auto directory = fs::path(argv[1]);
        settingsFile(directory);
        translations();
        apiHttp();
        apiServer(directory);
        std::cout << "PASS: hashing, addresses, device families, change rules, strip protocol, "
                     "direct light, Bluetooth HTTP, token pinning, settings, translations, API "
                     "HTTP, API server\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
