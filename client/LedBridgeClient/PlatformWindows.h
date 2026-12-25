#pragma once
#include <winsock2.h>
#include <windows.h>
#include <ws2tcpip.h>
#include <bcrypt.h>
#include <wincrypt.h>

struct Networking {
    Networking() {
        WSADATA data;
        if (WSAStartup(MAKEWORD(2, 2), &data))
            throw std::runtime_error(tr("Networking failed."));
    }
    ~Networking() { WSACleanup(); }
    Networking(const Networking &) = delete;
    Networking &operator=(const Networking &) = delete;
};
/// Keeps other programs off the port of a socket that is about to listen.
inline void claimPort(SOCKET s) {
    BOOL yes = TRUE;
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (char *)&yes, sizeof(yes));
}

inline Bytes randomBytes(size_t n) {
    Bytes b(n);
    if (BCryptGenRandom(nullptr, b.data(), (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
        throw std::runtime_error("Random generator failed");
    return b;
}

/// SHA-256, or HMAC-SHA-256 when a key is given.
inline Bytes sha256(const void *data, size_t size, const Bytes &key = {}) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    Bytes out(32);
    bool ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr,
                                          key.empty() ? 0 : BCRYPT_ALG_HANDLE_HMAC_FLAG) >= 0 &&
              BCryptCreateHash(alg, &hash, nullptr, 0, key.empty() ? nullptr : (PUCHAR)key.data(),
                               (ULONG)key.size(), 0) >= 0 &&
              BCryptHashData(hash, (PUCHAR)data, (ULONG)size, 0) >= 0 &&
              BCryptFinishHash(hash, out.data(), (ULONG)out.size(), 0) >= 0;
    if (hash)
        BCryptDestroyHash(hash);
    if (alg)
        BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok)
        throw std::runtime_error("Hashing failed");
    return out;
}

inline std::string computerName() {
    wchar_t name[256] = L"Windows PC";
    DWORD size = 256;
    GetComputerNameW(name, &size);
    int n = WideCharToMultiByte(CP_UTF8, 0, name, -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n : 1, '\0');
    if (n > 0)
        WideCharToMultiByte(CP_UTF8, 0, name, -1, s.data(), n, nullptr, nullptr);
    s.pop_back();
    return s;
}

/// Only this Windows user can read it back.
inline std::string protect(const std::string &text) {
    DATA_BLOB in{(DWORD)text.size(), (BYTE *)text.data()}, out{};
    if (!CryptProtectData(&in, L"LED Bridge token", nullptr, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &out))
        throw std::runtime_error(tr("Windows could not protect the saved pairing."));
    Bytes b(out.pbData, out.pbData + out.cbData);
    LocalFree(out.pbData);
    return hex(b);
}
inline std::string unprotect(const std::string &text) {
    auto b = unhex(text);
    DATA_BLOB in{(DWORD)b.size(), b.data()}, out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
                            &out))
        throw std::runtime_error(tr("The saved pairing belongs to another Windows user."));
    std::string s((char *)out.pbData, out.cbData);
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return s;
}

inline bool systemSpeaksRomanian() {
    return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_ROMANIAN;
}

inline void createFolder(const fs::path &folder) { fs::create_directories(folder); }
inline void replaceFile(const fs::path &file, const std::string &text) {
    auto temporary = file;
    temporary += L".tmp";
    {
        std::ofstream f(temporary, std::ios::binary | std::ios::trunc);
        f << text;
        f.flush();
        if (!f)
            throw std::runtime_error(tr("Cannot save the settings."));
    }
    if (!MoveFileExW(temporary.c_str(), file.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error(tr("Cannot save the settings."));
}
