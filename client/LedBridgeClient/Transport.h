#pragma once
#include "Core.h"
#include <winhttp.h>
#include <ws2tcpip.h>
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

/// HTTPS to the phone. Its certificate is self-signed, so instead of asking a certificate
/// authority we compare it with the pinned one before any header, and thus the token, is sent.
class LanTransport : public Transport {
    struct Handle {
        HINTERNET h = nullptr;
        Handle() = default;
        explicit Handle(HINTERNET x) : h(x) {}
        Handle(const Handle &) = delete;
        Handle &operator=(const Handle &) = delete;
        ~Handle() {
            if (h)
                WinHttpCloseHandle(h);
        }
    };
    Handle session, connection;
    std::string host, pinned, seen;
    bool rejected = false;

    static void CALLBACK sending(HINTERNET request, DWORD_PTR context, DWORD status, void *,
                                 DWORD) {
        if (status != WINHTTP_CALLBACK_STATUS_SENDING_REQUEST || !context)
            return;
        auto self = (LanTransport *)context;
        PCCERT_CONTEXT cert = nullptr;
        DWORD size = sizeof(cert);
        std::string fingerprint;
        if (WinHttpQueryOption(request, WINHTTP_OPTION_SERVER_CERT_CONTEXT, &cert, &size) && cert) {
            try {
                fingerprint = hex(sha256(cert->pbCertEncoded, cert->cbCertEncoded));
            } catch (...) {
            }
            CertFreeCertificateContext(cert);
        }
        if (fingerprint.empty() || (!self->pinned.empty() && fingerprint != self->pinned)) {
            self->rejected = true;
            WinHttpCloseHandle(request); // Aborts before anything is sent.
            return;
        }
        self->seen = fingerprint;
    }
    static std::wstring wide(const std::string &s) { return std::wstring(s.begin(), s.end()); }
    [[noreturn]] static void fail(const char *what) {
        auto code = std::to_string(GetLastError());
        throw ConnectionError(tr(what) + " (" + code + ")");
    }

  public:
    LanTransport(const std::string &address, int port, const std::string &pin = "")
        : host(address), pinned(pin) {
        // No proxy: requests must never leave the local network.
        session.h = WinHttpOpen(L"LedBridgeClient", WINHTTP_ACCESS_TYPE_NO_PROXY,
                                WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!session.h)
            fail("Windows networking failed.");
        WinHttpSetTimeouts(session.h, 2000, 2000, 7000, 7000);
        if (WinHttpSetStatusCallback(session.h, sending, WINHTTP_CALLBACK_FLAG_SEND_REQUEST, 0) ==
            WINHTTP_INVALID_STATUS_CALLBACK)
            fail("Windows networking failed.");
        connection.h = WinHttpConnect(session.h, wide(host).c_str(), (INTERNET_PORT)port, 0);
        if (!connection.h)
            fail("Windows networking failed.");
    }
    void pin(const std::string &fingerprint) { pinned = fingerprint; }
    std::string certificate() const override { return seen; }
    std::string name() const override { return "LAN " + host; }

    Response request(const std::string &method, const std::string &path, const std::string &token,
                     const std::string &body) override {
        if (pinned.empty() && !token.empty())
            throw std::logic_error("The phone's certificate must be pinned before sending a token");
        Handle request(WinHttpOpenRequest(connection.h, wide(method).c_str(), wide(path).c_str(),
                                          nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                          WINHTTP_FLAG_SECURE));
        if (!request.h)
            fail("Windows networking failed.");
        DWORD ignore = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID |
                       SECURITY_FLAG_IGNORE_CERT_DATE_INVALID |
                       SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
        DWORD off =
            WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_AUTHENTICATION;
        auto self = (DWORD_PTR)this;
        if (!WinHttpSetOption(request.h, WINHTTP_OPTION_SECURITY_FLAGS, &ignore, sizeof(ignore)) ||
            !WinHttpSetOption(request.h, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof(off)) ||
            !WinHttpSetOption(request.h, WINHTTP_OPTION_CONTEXT_VALUE, &self, sizeof(self)))
            fail("Windows networking failed.");
        std::wstring headers;
        if (!token.empty())
            headers += L"Authorization: Bearer " + wide(token) + L"\r\n";
        if (!body.empty())
            headers += L"Content-Type: application/json\r\n";
        rejected = false;
        BOOL sent = WinHttpSendRequest(
            request.h, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
            (DWORD)headers.size(), body.empty() ? WINHTTP_NO_REQUEST_DATA : (void *)body.data(),
            (DWORD)body.size(), (DWORD)body.size(), 0);
        if (rejected) {
            request.h = nullptr; // The callback closed it.
            throw ConnectionError(
                tr("Another device answered at %1 instead of the paired phone.", host));
        }
        if (!sent || !WinHttpReceiveResponse(request.h, nullptr))
            fail("The phone did not answer.");
        DWORD status = 0, size = sizeof(status);
        if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                                 WINHTTP_NO_HEADER_INDEX))
            fail("The phone sent an invalid answer.");
        std::string text;
        char buffer[4096];
        DWORD got = 0;
        do {
            if (!WinHttpReadData(request.h, buffer, sizeof(buffer), &got))
                fail("The phone sent an invalid answer.");
            text.append(buffer, got);
        } while (got && text.size() < 65536);
        return {(int)status, parseBody(text)};
    }
};

/// Plain HTTP over an already encrypted, connected stream: the Bluetooth serial channel.
class StreamTransport : public Transport {
    SOCKET socket;
    std::string label, buffer;
    const std::atomic<bool> &running;

    void wait(bool writing) {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
        while (running && std::chrono::steady_clock::now() < deadline) {
            fd_set set;
            FD_ZERO(&set);
            FD_SET(socket, &set);
            timeval t{0, 200000};
            int n = select(0, writing ? nullptr : &set, writing ? &set : nullptr, nullptr, &t);
            if (n > 0)
                return;
            if (n < 0)
                break;
        }
        throw ConnectionError(tr("The phone did not answer."));
    }
    void receive() {
        wait(false);
        char chunk[2048];
        int n = recv(socket, chunk, sizeof(chunk), 0);
        if (n <= 0)
            throw ConnectionError(tr("The phone closed the connection."));
        buffer.append(chunk, n);
        if (buffer.size() > 65536)
            throw ConnectionError(tr("The phone sent an invalid answer."));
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
        std::string out = method + " " + path + " HTTP/1.1\r\nHost: phone\r\n";
        if (!token.empty())
            out += "Authorization: Bearer " + token + "\r\n";
        out += "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
        for (size_t sent = 0; sent < out.size();) {
            wait(true);
            int n = send(socket, out.data() + sent, (int)(out.size() - sent), 0);
            if (n <= 0)
                throw ConnectionError(tr("The phone closed the connection."));
            sent += n;
        }
        size_t end;
        while ((end = buffer.find("\r\n\r\n")) == std::string::npos)
            receive();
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
            receive();
        std::string text = buffer.substr(0, length);
        buffer.erase(0, length);
        return {status, parseBody(text)};
    }
};
