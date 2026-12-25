#pragma once
#include <chrono>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include "Text.h"
#include "third_party/json.hpp"
using Json = nlohmann::json;
namespace fs = std::filesystem;
using Bytes = std::vector<unsigned char>;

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

inline void sleepFor(int milliseconds) {
    std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
}

#ifdef _WIN32
#include "PlatformWindows.h"
#else
#include "PlatformLinux.h"
#endif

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
