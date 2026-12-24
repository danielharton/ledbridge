#pragma once
#include <winsock2.h>
#include <windows.h>
#include <bcrypt.h>
#include <wincrypt.h>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>
#include "Text.h"
#include "third_party/json.hpp"
using Json = nlohmann::json;
namespace fs = std::filesystem;
using Bytes = std::vector<unsigned char>;

inline Bytes randomBytes(size_t n) {
    Bytes b(n);
    if (BCryptGenRandom(nullptr, b.data(), (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
        throw std::runtime_error("Random generator failed");
    return b;
}
inline std::string hex(const Bytes &b) {
    const char *digits = "0123456789abcdef";
    std::string s;
    for (auto x : b) {
        s += digits[x >> 4];
        s += digits[x & 15];
    }
    return s;
}
inline Bytes unhex(const std::string &s) {
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        throw std::runtime_error("Invalid hex");
    };
    if (s.size() % 2)
        throw std::runtime_error("Invalid hex");
    Bytes b;
    for (size_t i = 0; i < s.size(); i += 2)
        b.push_back((unsigned char)(nibble(s[i]) << 4 | nibble(s[i + 1])));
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

/// What a server answers to prove it knows the client's token and owns this certificate.
inline std::string proofFromHash(const Bytes &tokenHash, const std::string &client,
                                 const std::string &nonce, const std::string &certificate) {
    auto text = "LedBridge hello\n" + client + "\n" + nonce + "\n" + certificate;
    return hex(sha256(text.data(), text.size(), tokenHash));
}
inline std::string helloProof(const std::string &token, const std::string &client,
                              const std::string &nonce, const std::string &certificate) {
    return proofFromHash(sha256(token.data(), token.size()), client, nonce, certificate);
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
