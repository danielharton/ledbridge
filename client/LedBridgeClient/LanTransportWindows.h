#pragma once
#include <winhttp.h>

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
            fail("Networking failed.");
        WinHttpSetTimeouts(session.h, 2000, 2000, 7000, 7000);
        if (WinHttpSetStatusCallback(session.h, sending, WINHTTP_CALLBACK_FLAG_SEND_REQUEST, 0) ==
            WINHTTP_INVALID_STATUS_CALLBACK)
            fail("Networking failed.");
        connection.h = WinHttpConnect(session.h, wide(host).c_str(), (INTERNET_PORT)port, 0);
        if (!connection.h)
            fail("Networking failed.");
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
            fail("Networking failed.");
        DWORD ignore = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID |
                       SECURITY_FLAG_IGNORE_CERT_DATE_INVALID |
                       SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
        DWORD off =
            WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_AUTHENTICATION;
        auto self = (DWORD_PTR)this;
        if (!WinHttpSetOption(request.h, WINHTTP_OPTION_SECURITY_FLAGS, &ignore, sizeof(ignore)) ||
            !WinHttpSetOption(request.h, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof(off)) ||
            !WinHttpSetOption(request.h, WINHTTP_OPTION_CONTEXT_VALUE, &self, sizeof(self)))
            fail("Networking failed.");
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
