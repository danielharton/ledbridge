#pragma once
#define SECURITY_WIN32
#include <ncrypt.h>
#include <schannel.h>
#include <security.h>

/// A self-signed certificate that stays the same, so that clients can pin it. Windows keeps the
/// private key; it never reaches the settings file.
class Identity {
    static void check(bool ok) {
        if (!ok)
            throw std::runtime_error(tr("Could not create the API's certificate."));
    }
    static bool keyExists(const std::wstring &name) {
        NCRYPT_PROV_HANDLE provider = 0;
        NCRYPT_KEY_HANDLE key = 0;
        bool found =
            NCryptOpenStorageProvider(&provider, MS_KEY_STORAGE_PROVIDER, 0) == ERROR_SUCCESS &&
            NCryptOpenKey(provider, &key, name.c_str(), 0, NCRYPT_SILENT_FLAG) == ERROR_SUCCESS;
        if (key)
            NCryptFreeObject(key);
        if (provider)
            NCryptFreeObject(provider);
        return found;
    }
    static CRYPT_KEY_PROV_INFO keyInfo(std::wstring &name) {
        CRYPT_KEY_PROV_INFO info{};
        info.pwszContainerName = name.data();
        info.pwszProvName = (LPWSTR)MS_KEY_STORAGE_PROVIDER;
        return info;
    }
    void create(std::wstring name) {
        NCRYPT_PROV_HANDLE provider = 0;
        NCRYPT_KEY_HANDLE key = 0;
        check(NCryptOpenStorageProvider(&provider, MS_KEY_STORAGE_PROVIDER, 0) == ERROR_SUCCESS);
        bool made = NCryptCreatePersistedKey(provider, &key, BCRYPT_ECDSA_P256_ALGORITHM,
                                             name.c_str(), 0, 0) == ERROR_SUCCESS &&
                    NCryptFinalizeKey(key, NCRYPT_SILENT_FLAG) == ERROR_SUCCESS;
        BYTE subject[128];
        DWORD size = sizeof(subject);
        made = made && CertStrToNameW(X509_ASN_ENCODING, L"CN=LED Bridge", CERT_X500_NAME_STR,
                                      nullptr, subject, &size, nullptr);
        if (made) {
            CERT_NAME_BLOB blob{size, subject};
            auto info = keyInfo(name);
            CRYPT_ALGORITHM_IDENTIFIER algorithm{};
            algorithm.pszObjId = (LPSTR)szOID_ECDSA_SHA256;
            SYSTEMTIME end;
            GetSystemTime(&end);
            end.wYear += 20;
            end.wDay = std::min<WORD>(end.wDay, 28); // No February 29 in most years.
            certificate = CertCreateSelfSignCertificate(key, &blob, 0, &info, &algorithm, nullptr,
                                                        &end, nullptr);
        }
        if (key)
            NCryptFreeObject(key);
        NCryptFreeObject(provider);
        check(certificate);
    }

  public:
    PCCERT_CONTEXT certificate = nullptr;

    explicit Identity(Settings &settings) {
        auto saved = settings.apiIdentity();
        if (saved.is_object()) {
            std::string key = saved.at("key");
            std::wstring name(key.begin(), key.end());
            auto encoded = unhex(saved.at("certificate"));
            if (keyExists(name)) {
                certificate = CertCreateCertificateContext(X509_ASN_ENCODING, encoded.data(),
                                                           (DWORD)encoded.size());
                auto info = keyInfo(name);
                check(certificate && CertSetCertificateContextProperty(
                                         certificate, CERT_KEY_PROV_INFO_PROP_ID, 0, &info));
                return;
            }
        }
        auto key = "LedBridge-" + hex(randomBytes(8));
        create(std::wstring(key.begin(), key.end()));
        settings.apiIdentity(
            {{"key", key},
             {"certificate", hex(Bytes(certificate->pbCertEncoded,
                                       certificate->pbCertEncoded + certificate->cbCertEncoded))}});
    }
    ~Identity() { CertFreeCertificateContext(certificate); }
    Identity(const Identity &) = delete;
    Identity &operator=(const Identity &) = delete;

    std::string fingerprint() const {
        return hex(sha256(certificate->pbCertEncoded, certificate->cbCertEncoded));
    }
    /// What curl's --pinnedpubkey expects after "sha256//".
    std::string publicKeyPin() const {
        BYTE *encoded = nullptr;
        DWORD size = 0;
        check(CryptEncodeObjectEx(X509_ASN_ENCODING, X509_PUBLIC_KEY_INFO,
                                  &certificate->pCertInfo->SubjectPublicKeyInfo,
                                  CRYPT_ENCODE_ALLOC_FLAG, nullptr, &encoded, &size));
        auto hash = sha256(encoded, size);
        LocalFree(encoded);
        char text[64];
        DWORD length = sizeof(text);
        check(CryptBinaryToStringA(hash.data(), (DWORD)hash.size(),
                                   CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, text, &length));
        return std::string(text, length);
    }
};

/// The server's end of a TLS connection.
class TlsStream : public http::Stream {
    SOCKET socket;
    CredHandle &credentials;
    CtxtHandle context{};
    bool started = false;
    std::string encrypted;
    SecPkgContext_StreamSizes sizes{};

    bool receive() {
        char chunk[4096];
        int n = recv(socket, chunk, sizeof(chunk), 0);
        if (n > 0)
            encrypted.append(chunk, n);
        return n > 0;
    }
    void sendAll(const char *data, size_t size) {
        while (size) {
            int n = send(socket, data, (int)size, 0);
            if (n <= 0)
                throw http::HungUp();
            data += n;
            size -= n;
        }
    }
    /// Keeps only what Windows has not used yet.
    void consume(const SecBuffer *buffers, int count) {
        std::string rest;
        for (int i = 0; i < count; i++)
            if (buffers[i].BufferType == SECBUFFER_EXTRA)
                rest = encrypted.substr(encrypted.size() - buffers[i].cbBuffer);
        encrypted = rest;
    }
    void handshake() {
        const ULONG flags = ASC_REQ_SEQUENCE_DETECT | ASC_REQ_REPLAY_DETECT |
                            ASC_REQ_CONFIDENTIALITY | ASC_REQ_ALLOCATE_MEMORY | ASC_REQ_STREAM |
                            ASC_REQ_EXTENDED_ERROR;
        SECURITY_STATUS status = SEC_E_INCOMPLETE_MESSAGE;
        while (status != SEC_E_OK) {
            if ((encrypted.empty() || status == SEC_E_INCOMPLETE_MESSAGE) &&
                (encrypted.size() > 65536 || !receive()))
                throw http::HungUp();
            SecBuffer in[2] = {{(ULONG)encrypted.size(), SECBUFFER_TOKEN, encrypted.data()},
                               {0, SECBUFFER_EMPTY, nullptr}};
            SecBuffer out[1] = {{0, SECBUFFER_TOKEN, nullptr}};
            SecBufferDesc input{SECBUFFER_VERSION, 2, in}, output{SECBUFFER_VERSION, 1, out};
            ULONG attributes = 0;
            status = AcceptSecurityContext(&credentials, started ? &context : nullptr, &input,
                                           flags, 0, &context, &output, &attributes, nullptr);
            if (status == SEC_E_INCOMPLETE_MESSAGE)
                continue;
            if (SUCCEEDED(status))
                started = true;
            std::string reply((char *)out[0].pvBuffer, out[0].pvBuffer ? out[0].cbBuffer : 0);
            if (out[0].pvBuffer)
                FreeContextBuffer(out[0].pvBuffer);
            if (!reply.empty())
                sendAll(reply.data(), reply.size());
            if (FAILED(status))
                throw http::HungUp();
            consume(in, 2);
        }
        if (QueryContextAttributes(&context, SECPKG_ATTR_STREAM_SIZES, &sizes) != SEC_E_OK)
            throw http::HungUp();
    }

  public:
    TlsStream(SOCKET s, CredHandle &serverCredentials) : socket(s), credentials(serverCredentials) {
        try {
            handshake();
        } catch (...) {
            if (started)
                DeleteSecurityContext(&context);
            throw;
        }
    }
    ~TlsStream() override { DeleteSecurityContext(&context); }
    TlsStream(const TlsStream &) = delete;
    TlsStream &operator=(const TlsStream &) = delete;

    std::string read() override {
        while (true) {
            if (!encrypted.empty()) {
                SecBuffer b[4] = {{(ULONG)encrypted.size(), SECBUFFER_DATA, encrypted.data()},
                                  {0, SECBUFFER_EMPTY, nullptr},
                                  {0, SECBUFFER_EMPTY, nullptr},
                                  {0, SECBUFFER_EMPTY, nullptr}};
                SecBufferDesc message{SECBUFFER_VERSION, 4, b};
                auto status = DecryptMessage(&context, &message, 0, nullptr);
                if (status == SEC_E_OK) {
                    std::string plain;
                    for (auto &buffer : b)
                        if (buffer.BufferType == SECBUFFER_DATA)
                            plain.append((char *)buffer.pvBuffer, buffer.cbBuffer);
                    consume(b, 4);
                    if (plain.empty())
                        continue;
                    return plain;
                }
                if (status != SEC_E_INCOMPLETE_MESSAGE)
                    return ""; // A goodbye, a renegotiation we do not offer, or garbage.
            }
            if (!receive())
                return "";
        }
    }
    void write(const std::string &data) override {
        for (size_t at = 0; at < data.size();) {
            size_t n = std::min<size_t>(sizes.cbMaximumMessage, data.size() - at);
            std::string record(sizes.cbHeader + n + sizes.cbTrailer, '\0');
            record.replace(sizes.cbHeader, n, data, at, n);
            SecBuffer b[4] = {
                {sizes.cbHeader, SECBUFFER_STREAM_HEADER, record.data()},
                {(ULONG)n, SECBUFFER_DATA, record.data() + sizes.cbHeader},
                {sizes.cbTrailer, SECBUFFER_STREAM_TRAILER, record.data() + sizes.cbHeader + n},
                {0, SECBUFFER_EMPTY, nullptr}};
            SecBufferDesc message{SECBUFFER_VERSION, 4, b};
            if (EncryptMessage(&context, 0, &message, 0) != SEC_E_OK)
                throw http::HungUp();
            sendAll(record.data(), (size_t)b[0].cbBuffer + b[1].cbBuffer + b[2].cbBuffer);
            at += n;
        }
    }
};

class TlsServer {
    Identity identity;
    CredHandle credentials{};

    static void timeouts(SOCKET s, DWORD milliseconds) {
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char *)&milliseconds, sizeof(milliseconds));
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (char *)&milliseconds, sizeof(milliseconds));
    }

  public:
    explicit TlsServer(Settings &settings) : identity(settings) {
        SCHANNEL_CRED wanted{};
        wanted.dwVersion = SCHANNEL_CRED_VERSION;
        wanted.cCreds = 1;
        wanted.paCred = &identity.certificate;
        wanted.grbitEnabledProtocols = SP_PROT_TLS1_2_SERVER;
        if (AcquireCredentialsHandleW(nullptr, (LPWSTR)UNISP_NAME_W, SECPKG_CRED_INBOUND, nullptr,
                                      &wanted, nullptr, nullptr, &credentials, nullptr) != SEC_E_OK)
            throw std::runtime_error(tr("Could not create the API's certificate."));
    }
    ~TlsServer() { FreeCredentialsHandle(&credentials); }
    TlsServer(const TlsServer &) = delete;
    TlsServer &operator=(const TlsServer &) = delete;

    std::string fingerprint() const { return identity.fingerprint(); }
    std::string publicKeyPin() const { return identity.publicKeyPin(); }
    std::unique_ptr<http::Stream> accept(SOCKET socket) {
        timeouts(socket, 10000);
        auto stream = std::make_unique<TlsStream>(socket, credentials);
        timeouts(socket, 60000);
        return stream;
    }
};
