#pragma once
#include "GnuTls.h"
#include <gnutls/abstract.h>
#include <gnutls/x509.h>

/// The server's side of TLS, with a self-signed certificate that stays the same, so that clients
/// can pin it.
class TlsServer {
    template <class T> using Handle = std::unique_ptr<std::remove_pointer_t<T>, void (*)(T)>;
    using Certificate = Handle<gnutls_x509_crt_t>;
    using Key = Handle<gnutls_x509_privkey_t>;

    class Stream : public http::Stream {
        tls::Connection connection;

      public:
        Stream(SOCKET s, gnutls_certificate_credentials_t credentials)
            : connection(s, true, credentials, std::chrono::seconds(10)) {
            connection.wait(std::chrono::seconds(60));
        }
        std::string read() override { return connection.read(); }
        void write(const std::string &data) override {
            if (!connection.write(data))
                throw http::HungUp();
        }
    };

    static void check(int result) {
        if (result < 0)
            throw std::runtime_error(tr("Could not create the API's certificate."));
    }
    static Certificate newCertificate() {
        gnutls_x509_crt_t c = nullptr;
        check(gnutls_x509_crt_init(&c));
        return {c, gnutls_x509_crt_deinit};
    }
    static Key newKey() {
        gnutls_x509_privkey_t k = nullptr;
        check(gnutls_x509_privkey_init(&k));
        return {k, gnutls_x509_privkey_deinit};
    }
    static std::string take(gnutls_datum_t &data) {
        std::string s((char *)data.data, data.size);
        gnutls_free(data.data);
        return s;
    }
    static gnutls_datum_t view(const std::string &s) {
        return {(unsigned char *)s.data(), (unsigned)s.size()};
    }
    std::string encoded() const {
        gnutls_datum_t der{};
        check(gnutls_x509_crt_export2(certificate.get(), GNUTLS_X509_FMT_DER, &der));
        return take(der);
    }
    bool load(const Json &saved) {
        if (!saved.is_object())
            return false;
        auto bytes = unhex(saved.at("certificate"));
        std::string pem = saved.at("key"), der(bytes.begin(), bytes.end());
        auto c = view(der), k = view(pem);
        return gnutls_x509_crt_import(certificate.get(), &c, GNUTLS_X509_FMT_DER) >= 0 &&
               gnutls_x509_privkey_import(key.get(), &k, GNUTLS_X509_FMT_PEM) >= 0;
    }
    void create() {
        auto serial = randomBytes(16);
        serial[0] = (serial[0] & 0x7f) | 0x40; // Positive, and never shorter.
        auto c = certificate.get();
        check(gnutls_x509_privkey_generate(
            key.get(), GNUTLS_PK_ECDSA, GNUTLS_CURVE_TO_BITS(GNUTLS_ECC_CURVE_SECP256R1), 0));
        check(gnutls_x509_crt_set_version(c, 3));
        check(gnutls_x509_crt_set_serial(c, serial.data(), serial.size()));
        check(gnutls_x509_crt_set_dn(c, "CN=LED Bridge", nullptr));
        check(gnutls_x509_crt_set_activation_time(c, std::time(nullptr)));
        check(gnutls_x509_crt_set_expiration_time(c, GNUTLS_X509_NO_WELL_DEFINED_EXPIRATION));
        check(gnutls_x509_crt_set_key(c, key.get()));
        check(gnutls_x509_crt_sign2(c, c, key.get(), GNUTLS_DIG_SHA256, 0));
    }

    Certificate certificate = newCertificate();
    Key key = newKey();
    tls::Credentials credentials;

  public:
    explicit TlsServer(Settings &settings) {
        if (!load(settings.apiIdentity())) {
            certificate = newCertificate();
            key = newKey();
            create();
            gnutls_datum_t pem{};
            check(gnutls_x509_privkey_export2(key.get(), GNUTLS_X509_FMT_PEM, &pem));
            auto der = encoded();
            settings.apiIdentity(
                {{"key", take(pem)}, {"certificate", hex(Bytes(der.begin(), der.end()))}});
        }
        auto c = certificate.get();
        check(gnutls_certificate_set_x509_key(credentials.handle, &c, 1, key.get()));
    }
    std::string fingerprint() const {
        auto der = encoded();
        return hex(sha256(der.data(), der.size()));
    }
    /// What curl's --pinnedpubkey expects after "sha256//".
    std::string publicKeyPin() const {
        gnutls_pubkey_t p = nullptr;
        check(gnutls_pubkey_init(&p));
        Handle<gnutls_pubkey_t> publicKey(p, gnutls_pubkey_deinit);
        gnutls_datum_t der{}, text{};
        check(gnutls_pubkey_import_x509(p, certificate.get(), 0));
        check(gnutls_pubkey_export2(p, GNUTLS_X509_FMT_DER, &der));
        auto encodedKey = take(der);
        auto hash = sha256(encodedKey.data(), encodedKey.size());
        gnutls_datum_t raw{hash.data(), (unsigned)hash.size()};
        check(gnutls_base64_encode2(&raw, &text));
        return take(text);
    }
    std::unique_ptr<http::Stream> accept(SOCKET socket) {
        return std::make_unique<Stream>(socket, credentials.handle);
    }
};
