#pragma once
#include "Protocol.h"
#include <mutex>

struct ApiClient {
    std::string id, name, tokenHash;
};
/// This PC's identity, its token (protected by Windows for this user), the paired phone, the strip
/// for direct connections, and who may use this PC's own API.
class Settings {
    std::mutex mutex;
    fs::path file;
    Json data;

    static std::string protect(const std::string &text) {
        DATA_BLOB in{(DWORD)text.size(), (BYTE *)text.data()}, out{};
        if (!CryptProtectData(&in, L"LED Bridge token", nullptr, nullptr, nullptr,
                              CRYPTPROTECT_UI_FORBIDDEN, &out))
            throw std::runtime_error(tr("Windows could not protect the saved pairing."));
        Bytes b(out.pbData, out.pbData + out.cbData);
        LocalFree(out.pbData);
        return hex(b);
    }
    static std::string unprotect(const std::string &text) {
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
    void save() {
        auto temporary = file;
        temporary += L".tmp";
        {
            std::ofstream f(temporary, std::ios::binary | std::ios::trunc);
            f << data.dump(2);
            f.flush();
            if (!f)
                throw std::runtime_error(tr("Cannot save the settings."));
        }
        if (!MoveFileExW(temporary.c_str(), file.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error(tr("Cannot save the settings."));
    }
    void reset() {
        data["id"] = hex(randomBytes(16));
        data["token"] = protect(hex(randomBytes(32)));
        data["phone"] = nullptr;
        save();
    }

  public:
    explicit Settings(const fs::path &directory) : file(directory / L"settings.json") {
        fs::create_directories(directory);
        std::ifstream f(file);
        data = f ? Json::parse(f) : Json::object();
        f.close();
        try {
            unprotect(data.at("token"));
        } catch (const std::exception &) {
            reset(); // New, or a portable copy that came from another PC or user.
        }
    }
    /// "en", "ro", or empty for the language of Windows.
    std::string language() {
        std::lock_guard<std::mutex> l(mutex);
        return data.value("language", "");
    }
    void language(const std::string &value) {
        std::lock_guard<std::mutex> l(mutex);
        data["language"] = value;
        save();
    }
    std::string id() {
        std::lock_guard<std::mutex> l(mutex);
        return data.at("id");
    }
    std::string token() {
        std::lock_guard<std::mutex> l(mutex);
        return unprotect(data.at("token"));
    }
    /// "auto", "lan" (phone), "bluetooth" (phone) or "strip" (directly).
    std::string connection() {
        std::lock_guard<std::mutex> l(mutex);
        return data.value("connection", "auto");
    }
    void connection(const std::string &value) {
        std::lock_guard<std::mutex> l(mutex);
        data["connection"] = value;
        save();
    }
    /// Empty until the user has chosen a strip.
    std::string stripName() {
        std::lock_guard<std::mutex> l(mutex);
        return data.value("strip", Json::object()).value("name", "");
    }
    std::string stripPassword() {
        std::lock_guard<std::mutex> l(mutex);
        return data.value("strip", Json::object()).value("password", protocol::DEFAULT_PASSWORD);
    }
    void strip(const std::string &name, const std::string &password) {
        std::lock_guard<std::mutex> l(mutex);
        data["strip"] = {{"name", name}, {"password", password}};
        save();
    }
    /// {"host", "port"}, or null while unpaired.
    Json phone() {
        std::lock_guard<std::mutex> l(mutex);
        return data.value("phone", Json());
    }
    void phone(const Json &value) {
        std::lock_guard<std::mutex> l(mutex);
        if (data.value("phone", Json()) == value)
            return;
        data["phone"] = value;
        save();
    }
    bool apiEnabled() {
        std::lock_guard<std::mutex> l(mutex);
        return data.value("api", Json::object()).value("enabled", false);
    }
    void apiEnabled(bool value) {
        std::lock_guard<std::mutex> l(mutex);
        data["api"]["enabled"] = value;
        save();
    }
    std::vector<ApiClient> apiClients() {
        std::lock_guard<std::mutex> l(mutex);
        std::vector<ApiClient> out;
        for (auto &c : data.value("api", Json::object()).value("clients", Json::array()))
            out.push_back({c.at("id"), c.at("name"), c.at("hash")});
        return out;
    }
    /// Returns the token, which is not kept.
    std::string addApiClient(const std::string &name) {
        std::lock_guard<std::mutex> l(mutex);
        auto token = hex(randomBytes(32));
        data["api"]["clients"].push_back({{"id", hex(randomBytes(16))},
                                          {"name", name},
                                          {"hash", hex(sha256(token.data(), token.size()))}});
        save();
        return token;
    }
    void removeApiClient(const std::string &id) {
        std::lock_guard<std::mutex> l(mutex);
        auto kept = Json::array();
        for (auto &c : data["api"]["clients"])
            if (c.at("id") != id)
                kept.push_back(c);
        data["api"]["clients"] = kept;
        save();
    }
    /// The API's certificate and the name of its private key in Windows' key store.
    Json apiIdentity() {
        std::lock_guard<std::mutex> l(mutex);
        return data.value("api", Json::object()).value("identity", Json());
    }
    void apiIdentity(const Json &value) {
        std::lock_guard<std::mutex> l(mutex);
        data["api"]["identity"] = value;
        save();
    }
    /// Forgets the phone and makes the old QR and token useless on this side.
    void unpair() {
        std::lock_guard<std::mutex> l(mutex);
        reset();
    }
    std::string pairingCode() {
        return Json{{"app", "LedBridge"},
                    {"version", 1},
                    {"id", id()},
                    {"name", computerName().substr(0, 64)},
                    {"token", token()}}
            .dump();
    }
};
