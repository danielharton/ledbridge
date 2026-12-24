#pragma once
#include "Discovery.h"
#include "Light.h"
#include "Settings.h"
#define SECURITY_WIN32
#include <ncrypt.h>
#include <schannel.h>
#include <security.h>
#include <list>
#include <map>
#include <thread>

/// What the API controls. Both throw Refused with an HTTP status when they cannot comply.
class ApiBackend {
  public:
    virtual ~ApiBackend() = default;
    virtual Json state() = 0;
    virtual Json apply(const Json &change) = 0;
};

namespace http {
/// Bytes in both directions, decrypted.
class Stream {
  public:
    virtual ~Stream() = default;
    /// Empty once the peer has hung up.
    virtual std::string read() = 0;
    virtual void write(const std::string &data) = 0;
};
struct Request {
    std::string method, path, body;
    std::map<std::string, std::string> query, headers;
    bool keepAlive = true;
};
struct Answer {
    int status;
    Json body;
};
using Handler = std::function<Answer(const Request &)>;
struct Failure : std::runtime_error {
    int status;
    Failure(int httpStatus, const std::string &what)
        : std::runtime_error(what), status(httpStatus) {}
};
struct HungUp : std::runtime_error {
    HungUp() : std::runtime_error("The client went away") {}
};

inline const char *reason(int status) {
    switch (status) {
    case 200:
        return "OK";
    case 400:
        return "Bad Request";
    case 401:
        return "Unauthorized";
    case 404:
        return "Not Found";
    case 405:
        return "Method Not Allowed";
    case 411:
        return "Length Required";
    case 413:
        return "Content Too Large";
    case 431:
        return "Request Header Fields Too Large";
    case 503:
        return "Service Unavailable";
    case 504:
        return "Gateway Timeout";
    default:
        return "Internal Server Error";
    }
}
inline std::string trimmed(const std::string &s) {
    auto from = s.find_first_not_of(" \t"), to = s.find_last_not_of(" \t");
    return from == std::string::npos ? "" : s.substr(from, to - from + 1);
}

/// The small part of HTTP/1.1 the API needs, with the same limits as the phone's.
class Connection {
    static constexpr size_t MAX_HEAD = 8192, MAX_BODY = 4096;
    Stream &stream;
    std::string buffer;

    bool more() {
        auto data = stream.read();
        buffer += data;
        return !data.empty();
    }
    std::string line(size_t &budget) {
        size_t end;
        while ((end = buffer.find('\n')) == std::string::npos && buffer.size() <= budget)
            if (!more())
                throw HungUp();
        if (end == std::string::npos || end >= budget)
            throw Failure(431, "The request headers are too large");
        budget -= end + 1;
        auto text = buffer.substr(0, end);
        buffer.erase(0, end + 1);
        if (!text.empty() && text.back() == '\r')
            text.pop_back();
        return text;
    }
    Request read() {
        size_t budget = MAX_HEAD;
        Request r;
        auto first = line(budget);
        auto a = first.find(' '), b = first.rfind(' ');
        auto version = b == std::string::npos ? "" : first.substr(b + 1);
        if (a == std::string::npos || b <= a + 1 || first[a + 1] != '/' ||
            first.find(' ', a + 1) != b || (version != "HTTP/1.1" && version != "HTTP/1.0"))
            throw Failure(400, "Not an HTTP/1.1 request");
        r.method = first.substr(0, a);
        auto target = first.substr(a + 1, b - a - 1);
        auto question = target.find('?');
        r.path = target.substr(0, question);
        for (auto at = question; at != std::string::npos;) {
            auto next = target.find('&', at + 1);
            auto pair = target.substr(at + 1, next == std::string::npos ? next : next - at - 1);
            auto equals = pair.find('=');
            if (equals != std::string::npos && equals > 0)
                r.query[pair.substr(0, equals)] = pair.substr(equals + 1);
            at = next;
        }
        while (true) {
            auto header = line(budget);
            if (header.empty())
                break;
            auto colon = header.find(':');
            if (colon == std::string::npos || colon == 0)
                throw Failure(400, "Malformed header");
            auto name = protocol::lower(header.substr(0, colon));
            if (name == "content-length" && r.headers.count(name))
                throw Failure(400, "Repeated Content-Length");
            r.headers[name] = trimmed(header.substr(colon + 1));
        }
        if (r.headers.count("transfer-encoding"))
            throw Failure(411, "Send a Content-Length instead of a chunked body");
        if (r.headers.count("content-length")) {
            auto &text = r.headers["content-length"];
            if (text.empty() || text.size() > 9 ||
                text.find_first_not_of("0123456789") != std::string::npos)
                throw Failure(400, "Invalid Content-Length");
            size_t length = std::stoul(text);
            if (length > MAX_BODY)
                throw Failure(413, "The request body is too large");
            while (buffer.size() < length)
                if (!more())
                    throw HungUp();
            r.body = buffer.substr(0, length);
            buffer.erase(0, length);
        }
        r.keepAlive = version == "HTTP/1.1" && protocol::lower(r.headers["connection"]) != "close";
        return r;
    }
    void write(const Answer &answer, bool keepAlive) {
        auto body = answer.body.dump(-1, ' ', false, Json::error_handler_t::replace);
        stream.write("HTTP/1.1 " + std::to_string(answer.status) + " " + reason(answer.status) +
                     "\r\nContent-Type: application/json\r\nCache-Control: no-store\r\n"
                     "Content-Length: " +
                     std::to_string(body.size()) +
                     "\r\nConnection: " + (keepAlive ? "keep-alive" : "close") + "\r\n\r\n" + body);
    }

  public:
    explicit Connection(Stream &s) : stream(s) {}
    /// Answers requests until the peer hangs up, asks to close, or sends something invalid.
    void serve(const Handler &handler) {
        while (true) {
            Request request;
            try {
                if (buffer.empty() && !more())
                    return;
                request = read();
            } catch (const Failure &e) {
                write({e.status, {{"error", e.what()}}}, false);
                return;
            }
            write(handler(request), request.keepAlive);
            if (!request.keepAlive)
                return;
        }
    }
};
} // namespace http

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

/// A self-signed certificate that stays the same, so that clients can pin it. Windows keeps the
/// private key; it never reaches the settings file.
class Identity {
    static void check(bool ok) {
        if (!ok)
            throw std::runtime_error(tr("Windows could not create the API's certificate."));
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

/// Serves the API over HTTPS to this PC and its local network. It only ever accepts connections.
class ApiServer {
    static constexpr size_t MAX_CLIENTS = 16;
    struct Client {
        SOCKET socket;
        std::atomic<bool> done{false};
        std::thread thread;
    };
    Identity identity;
    Api api;
    int port;
    CredHandle credentials{};
    std::atomic<bool> running{true};
    std::mutex mutex;
    std::string trouble;
    std::list<Client> clients;
    std::thread listener;

    void report(const std::string &text) {
        std::lock_guard<std::mutex> l(mutex);
        trouble = text;
    }
    static void timeouts(SOCKET s, DWORD milliseconds) {
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char *)&milliseconds, sizeof(milliseconds));
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (char *)&milliseconds, sizeof(milliseconds));
    }
    void serve(Client &client) {
        try {
            timeouts(client.socket, 10000);
            TlsStream stream(client.socket, credentials);
            timeouts(client.socket, 60000);
            http::Connection(stream).serve([this](auto &request) { return api.handle(request); });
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
        int length = sizeof(from);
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
            BOOL yes = TRUE;
            setsockopt(server, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (char *)&yes, sizeof(yes));
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_port = htons((u_short)port);
            if (bind(server, (sockaddr *)&a, sizeof(a)) || ::listen(server, 8)) {
                report(tr("Another program uses port %1.", std::to_string(port)));
                closesocket(server);
                for (int i = 0; running && i < 25; i++)
                    Sleep(200);
                continue;
            }
            report("");
            while (running) {
                fd_set set;
                FD_ZERO(&set);
                FD_SET(server, &set);
                timeval t{0, 200000};
                int n = select(0, &set, nullptr, nullptr, &t);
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
        : identity(settings), api(settings, backend, identity.fingerprint()), port(tcpPort) {
        SCHANNEL_CRED wanted{};
        wanted.dwVersion = SCHANNEL_CRED_VERSION;
        wanted.cCreds = 1;
        wanted.paCred = &identity.certificate;
        wanted.grbitEnabledProtocols = SP_PROT_TLS1_2_SERVER;
        if (AcquireCredentialsHandleW(nullptr, (LPWSTR)UNISP_NAME_W, SECPKG_CRED_INBOUND, nullptr,
                                      &wanted, nullptr, nullptr, &credentials, nullptr) != SEC_E_OK)
            throw std::runtime_error(tr("Windows could not create the API's certificate."));
        listener = std::thread([this] { listen(); });
    }
    ~ApiServer() {
        running = false;
        listener.join();
        dropClients();
        reap(true);
        FreeCredentialsHandle(&credentials);
    }
    ApiServer(const ApiServer &) = delete;
    ApiServer &operator=(const ApiServer &) = delete;

    /// Empty while the API can be reached.
    std::string problem() {
        std::lock_guard<std::mutex> l(mutex);
        return trouble;
    }
    std::string fingerprint() const { return identity.fingerprint(); }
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
        return "curl -k --pinnedpubkey \"sha256//" + identity.publicKeyPin() +
               "\" -H \"Authorization: Bearer " + token + "\" --json \"{\\\"power\\\":true}\" " +
               address() + "/v1/state";
    }
};
