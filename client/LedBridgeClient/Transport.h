#pragma once
#include "Core.h"
#include <atomic>
#include <chrono>
#include <memory>

/// The connection broke or could not be made; as opposed to an answer we do not like.
struct ConnectionError : std::runtime_error {
    using std::runtime_error::runtime_error;
};
struct Response {
    int status = 0;
    Json body;
};
inline Json parseBody(const std::string &text) {
    auto j = Json::parse(text, nullptr, false);
    return j.is_object() ? j : Json::object();
}

/// The same HTTP API over whichever connection is available.
class Transport {
  public:
    virtual ~Transport() = default;
    virtual Response request(const std::string &method, const std::string &path,
                             const std::string &token, const std::string &body) = 0;
    /// SHA-256 of the certificate the phone showed, empty where TLS is not used.
    virtual std::string certificate() const = 0;
    virtual std::string name() const = 0;
};

/// HTTP over a connection that is already encrypted, one request at a time.
class HttpTransport : public Transport {
    std::string buffer;

    void more() {
        buffer += receive();
        if (buffer.size() > 65536)
            throw ConnectionError(tr("The phone sent an invalid answer."));
    }

  protected:
    virtual void send(const std::string &data) = 0;
    /// Waits for something to arrive; never returns nothing.
    virtual std::string receive() = 0;
    /// For a new connection, on which nothing was received yet.
    void forget() { buffer.clear(); }

    Response exchange(const std::string &method, const std::string &path, const std::string &token,
                      const std::string &body) {
        std::string out = method + " " + path + " HTTP/1.1\r\nHost: phone\r\n";
        if (!token.empty())
            out += "Authorization: Bearer " + token + "\r\n";
        out += "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
        send(out);
        size_t end;
        while ((end = buffer.find("\r\n\r\n")) == std::string::npos)
            more();
        std::string head = buffer.substr(0, end + 2);
        buffer.erase(0, end + 4);
        int status = 0;
        if (head.rfind("HTTP/1.1 ", 0) == 0)
            status = std::atoi(head.c_str() + 9);
        for (auto &c : head)
            c = (char)std::tolower((unsigned char)c);
        auto at = head.find("\r\ncontent-length:");
        long length = at == std::string::npos ? -1 : std::atol(head.c_str() + at + 17);
        if (status < 100 || length < 0 || length > 65536)
            throw ConnectionError(tr("The phone sent an invalid answer."));
        while (buffer.size() < (size_t)length)
            more();
        std::string text = buffer.substr(0, length);
        buffer.erase(0, length);
        return {status, parseBody(text)};
    }
};

/// The Bluetooth serial channel, which Bluetooth itself encrypts.
class StreamTransport : public HttpTransport {
    SOCKET socket;
    std::string label;
    const std::atomic<bool> &running;

    void wait(bool writing) {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
        while (running && std::chrono::steady_clock::now() < deadline) {
            fd_set set;
            FD_ZERO(&set);
            FD_SET(socket, &set);
            timeval t{0, 200000};
            int n = select((int)socket + 1, writing ? nullptr : &set, writing ? &set : nullptr,
                           nullptr, &t);
            if (n > 0)
                return;
            if (n < 0)
                break;
        }
        throw ConnectionError(tr("The phone did not answer."));
    }
    void send(const std::string &data) override {
        for (size_t sent = 0; sent < data.size();) {
            wait(true);
            int n = (int)::send(socket, data.data() + sent, (int)(data.size() - sent), 0);
            if (n <= 0)
                throw ConnectionError(tr("The phone closed the connection."));
            sent += n;
        }
    }
    std::string receive() override {
        wait(false);
        char chunk[2048];
        int n = (int)recv(socket, chunk, sizeof(chunk), 0);
        if (n <= 0)
            throw ConnectionError(tr("The phone closed the connection."));
        return std::string(chunk, n);
    }

  public:
    /// Takes ownership of a connected socket.
    StreamTransport(SOCKET s, const std::string &name, const std::atomic<bool> &keepRunning)
        : socket(s), label(name), running(keepRunning) {}
    ~StreamTransport() override { closesocket(socket); }
    StreamTransport(const StreamTransport &) = delete;
    StreamTransport &operator=(const StreamTransport &) = delete;
    std::string certificate() const override { return ""; }
    std::string name() const override { return label; }

    Response request(const std::string &method, const std::string &path, const std::string &token,
                     const std::string &body) override {
        return exchange(method, path, token, body);
    }
};

#ifdef _WIN32
#include "LanTransportWindows.h"
#else
#include "LanTransportLinux.h"
#endif
