#pragma once
#include "GnuTls.h"

/// HTTPS to the phone. Its certificate is self-signed, so instead of asking a certificate
/// authority we compare it with the pinned one before any header, and thus the token, is sent.
class LanTransport : public HttpTransport {
    std::string host, pinned, seen;
    int port;
    tls::Credentials credentials;
    SOCKET socket = INVALID_SOCKET;
    std::unique_ptr<tls::Connection> connection;

    void close() {
        connection.reset();
        if (socket != INVALID_SOCKET)
            closesocket(socket);
        socket = INVALID_SOCKET;
        forget();
    }
    void open() {
        const auto silent = tr("The phone did not answer.");
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_port = htons((uint16_t)port);
        socket = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (socket < 0 || inet_pton(AF_INET, host.c_str(), &to.sin_addr) != 1 ||
            (connect(socket, (sockaddr *)&to, sizeof(to)) && errno != EINPROGRESS))
            throw ConnectionError(silent);
        pollfd p{socket, POLLOUT, 0};
        int error = 0;
        socklen_t size = sizeof(error);
        if (poll(&p, 1, 2000) != 1 || getsockopt(socket, SOL_SOCKET, SO_ERROR, &error, &size) ||
            error)
            throw ConnectionError(silent);
        try {
            connection = std::make_unique<tls::Connection>(socket, false, credentials.handle,
                                                           std::chrono::seconds(7));
        } catch (const ConnectionError &) {
            throw ConnectionError(silent);
        }
        auto fingerprint = connection->fingerprint();
        if (fingerprint.empty() || (!pinned.empty() && fingerprint != pinned))
            throw ConnectionError(
                tr("Another device answered at %1 instead of the paired phone.", host));
        seen = fingerprint;
    }
    void send(const std::string &data) override {
        if (!connection->write(data))
            throw ConnectionError(tr("The phone closed the connection."));
    }
    std::string receive() override {
        auto data = connection->read();
        if (data.empty())
            throw ConnectionError(tr("The phone did not answer."));
        return data;
    }

  public:
    LanTransport(const std::string &address, int tcpPort, const std::string &pin = "")
        : host(address), pinned(pin), port(tcpPort) {}
    ~LanTransport() override { close(); }
    LanTransport(const LanTransport &) = delete;
    LanTransport &operator=(const LanTransport &) = delete;
    void pin(const std::string &fingerprint) {
        if (fingerprint != seen)
            close();
        pinned = fingerprint;
    }
    std::string certificate() const override { return seen; }
    std::string name() const override { return "LAN " + host; }

    Response request(const std::string &method, const std::string &path, const std::string &token,
                     const std::string &body) override {
        if (pinned.empty() && !token.empty())
            throw std::logic_error("The phone's certificate must be pinned before sending a token");
        while (true) {
            bool reused = connection != nullptr;
            try {
                if (!reused)
                    open();
                return exchange(method, path, token, body);
            } catch (const ConnectionError &) {
                close();
                if (!reused) // Otherwise the phone may just have ended an idle connection.
                    throw;
            }
        }
    }
};
