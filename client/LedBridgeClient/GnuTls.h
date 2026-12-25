#pragma once
#include <poll.h>

namespace tls {
/// One end of a TLS connection on a connected socket, which stays the caller's.
class Connection {
    using Clock = std::chrono::steady_clock;
    SOCKET socket;
    std::chrono::milliseconds patience;
    gnutls_session_t session = nullptr;

    /// Repeats an operation until it is done, fails, or took too long.
    template <class Operation> ssize_t finish(Operation operation) {
        auto deadline = Clock::now() + patience;
        while (true) {
            ssize_t result = operation();
            if (result >= 0 || gnutls_error_is_fatal((int)result))
                return result;
            if (Clock::now() > deadline)
                return GNUTLS_E_TIMEDOUT;
            pollfd p{socket, (short)(gnutls_record_get_direction(session) ? POLLOUT : POLLIN), 0};
            poll(&p, 1, 200);
        }
    }

  public:
    Connection(SOCKET s, bool server, gnutls_certificate_credentials_t credentials,
               std::chrono::milliseconds handshakePatience)
        : socket(s), patience(handshakePatience) {
        fcntl(socket, F_SETFL, fcntl(socket, F_GETFL) | O_NONBLOCK);
        bool ok =
            gnutls_init(&session, server ? GNUTLS_SERVER : GNUTLS_CLIENT) >= 0 &&
            gnutls_priority_set_direct(
                session, "NORMAL:-VERS-ALL:+VERS-TLS1.3:+VERS-TLS1.2", nullptr) >= 0 &&
            gnutls_credentials_set(session, GNUTLS_CRD_CERTIFICATE, credentials) >= 0;
        if (ok) {
            gnutls_transport_set_int(session, socket);
            ok = finish([&] { return gnutls_handshake(session); }) >= 0;
        }
        if (!ok) {
            if (session)
                gnutls_deinit(session);
            throw ConnectionError("TLS failed");
        }
    }
    ~Connection() {
        gnutls_bye(session, GNUTLS_SHUT_WR);
        gnutls_deinit(session);
    }
    Connection(const Connection &) = delete;
    Connection &operator=(const Connection &) = delete;

    void wait(std::chrono::milliseconds longest) { patience = longest; }
    /// SHA-256 of the certificate the other side showed.
    std::string fingerprint() const {
        unsigned count = 0;
        auto certificates = gnutls_certificate_get_peers(session, &count);
        return count ? hex(sha256(certificates[0].data, certificates[0].size)) : "";
    }
    /// Empty once the connection ended or stayed silent for too long.
    std::string read() {
        char chunk[4096];
        auto n = finish([&] { return gnutls_record_recv(session, chunk, sizeof(chunk)); });
        return n > 0 ? std::string(chunk, n) : "";
    }
    bool write(const std::string &data) {
        for (size_t at = 0; at < data.size();) {
            auto n = finish(
                [&] { return gnutls_record_send(session, data.data() + at, data.size() - at); });
            if (n <= 0)
                return false;
            at += n;
        }
        return true;
    }
};

struct Credentials {
    gnutls_certificate_credentials_t handle = nullptr;
    Credentials() {
        if (gnutls_certificate_allocate_credentials(&handle) < 0)
            throw std::bad_alloc();
    }
    ~Credentials() { gnutls_certificate_free_credentials(handle); }
    Credentials(const Credentials &) = delete;
    Credentials &operator=(const Credentials &) = delete;
};
} // namespace tls
