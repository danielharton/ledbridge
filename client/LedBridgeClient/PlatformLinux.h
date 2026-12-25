#pragma once
#include <arpa/inet.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <gnutls/crypto.h>
#include <gnutls/gnutls.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <csignal>
#include <memory>

using SOCKET = int;
inline constexpr int INVALID_SOCKET = -1, SD_BOTH = SHUT_RDWR;
inline void closesocket(SOCKET s) { close(s); }

struct Networking {
    Networking() { signal(SIGPIPE, SIG_IGN); } // Writing to a closed connection is no reason to die.
};
/// Lets the API start again right after it was stopped. Linux never lets two programs listen.
inline void claimPort(SOCKET s) {
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
}

inline Bytes randomBytes(size_t n) {
    Bytes b(n);
    if (gnutls_rnd(GNUTLS_RND_KEY, b.data(), n) < 0)
        throw std::runtime_error("Random generator failed");
    return b;
}
/// SHA-256, or HMAC-SHA-256 when a key is given.
inline Bytes sha256(const void *data, size_t size, const Bytes &key = {}) {
    Bytes out(32);
    int result = key.empty() ? gnutls_hash_fast(GNUTLS_DIG_SHA256, data, size, out.data())
                             : gnutls_hmac_fast(GNUTLS_MAC_SHA256, key.data(), key.size(), data,
                                                size, out.data());
    if (result < 0)
        throw std::runtime_error("Hashing failed");
    return out;
}
inline std::string computerName() {
    char name[256] = "";
    gethostname(name, sizeof(name) - 1);
    return *name ? name : "Linux PC";
}
inline bool systemSpeaksRomanian() {
    std::string first = g_get_language_names()[0];
    return first.compare(0, 2, "ro") == 0 && (first.size() == 2 || !std::isalpha(first[2]));
}

/// There is no protection like that of Windows on every desktop. Secrets stay as they are, in a
/// file that only this user can read.
inline std::string protect(const std::string &text) { return text; }
inline std::string unprotect(const std::string &text) {
    if (unhex(text).size() != 32)
        throw std::runtime_error("Not a token");
    return text;
}

inline void createFolder(const fs::path &folder) {
    if (fs::create_directories(folder))
        fs::permissions(folder, fs::perms::owner_all);
}
inline void replaceFile(const fs::path &file, const std::string &text) {
    auto temporary = file;
    temporary += ".tmp";
    unlink(temporary.c_str());
    int f = open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, S_IRUSR | S_IWUSR);
    bool ok = f >= 0;
    for (size_t at = 0; ok && at < text.size();) {
        auto n = ::write(f, text.data() + at, text.size() - at);
        ok = n > 0;
        at += ok ? n : 0;
    }
    ok = ok && !fsync(f);
    if (f >= 0)
        ok = !close(f) && ok;
    if (!ok || rename(temporary.c_str(), file.c_str()))
        throw std::runtime_error(tr("Cannot save the settings."));
}
