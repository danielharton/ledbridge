#pragma once
#include "StripLink.h"

/// The phone answered, but could not do what we asked.
struct Refused : std::runtime_error {
    int status;
    Refused(int httpStatus, const std::string &what)
        : std::runtime_error(what), status(httpStatus) {}
};

/// The strip, however we reach it. States are JSON as in the phone's /v1/state.
class Light {
  public:
    virtual ~Light() = default;
    virtual Json state() = 0;
    virtual Json apply(const Json &change) = 0;
    virtual std::string describe(const Json &state) const = 0;
    virtual bool byPhone() const = 0;
};

class PhoneLight : public Light {
    std::unique_ptr<Transport> transport;
    std::string token;

    Json request(const char *method, const std::string &body) {
        auto r = transport->request(method, "/v1/state", token, body);
        if (r.status == 200)
            return r.body;
        if (r.status == 401)
            throw ConnectionError(tr("The phone no longer allows this PC. Choose Pair phone."));
        throw Refused(r.status,
                      r.body.value("error", "The phone answered " + std::to_string(r.status)));
    }

  public:
    PhoneLight(std::unique_ptr<Transport> t, const std::string &bearer)
        : transport(std::move(t)), token(bearer) {}
    Json state() override { return request("GET", ""); }
    Json apply(const Json &change) override { return request("POST", change.dump()); }
    bool byPhone() const override { return true; }
    std::string describe(const Json &state) const override {
        auto strip = state.contains("strip") && state["strip"].is_string()
                         ? state["strip"].get<std::string>()
                         : std::string();
        auto status = state.value("status", std::string());
        auto text = tr("Connected through the phone (%1).", transport->name()) + " ";
        if (status == "no_strip" || strip.empty())
            return text + tr("Choose the LED strip on the phone.");
        if (status == "ready")
            return text + tr("%1 is ready.", strip);
        if (status == "wrong_password")
            return text + tr("%1 rejected its password; check it on the phone.", strip);
        if (status == "bluetooth_off")
            return text + tr("Bluetooth is off on the phone.");
        return text + tr("The phone is looking for %1.", strip);
    }
};

class StripLight : public Light {
    std::unique_ptr<StripLink> link;
    std::string name;
    const protocol::Family &family;
    Json current;
    int spacing;

    static const protocol::Family &known(const std::string &name) {
        if (auto f = protocol::family(name))
            return *f;
        throw ConnectionError(tr("%1 is not supported.", name));
    }

  public:
    /// The strip cannot tell its state, so `before` carries over what we last heard, if anything.
    StripLight(std::unique_ptr<StripLink> l, const std::string &stripName, const Json &before,
               int millisecondsBetweenCommands = 50)
        : link(std::move(l)), name(stripName), family(known(stripName)),
          spacing(millisecondsBetweenCommands) {
        bool same = before.value("strip", Json()) == name;
        for (auto field : {"power", "color", "effect", "brightness", "speed"})
            current[field] = same ? before.value(field, Json()) : Json();
        current["strip"] = name;
        current["connected"] = true;
    }
    Json state() override {
        if (!link->connected())
            throw ConnectionError(tr("Lost the connection to the strip."));
        current["status"] = link->passwordRejected() ? "wrong_password" : "ready";
        return current;
    }
    Json apply(const Json &change) override {
        for (auto &command : protocol::commands(family, change, current)) {
            link->write(command);
            sleepFor(spacing);
        }
        if (change.contains("color"))
            current["effect"] = nullptr;
        if (change.contains("effect"))
            current["color"] = nullptr;
        if (change.contains("color") || change.contains("effect"))
            current["power"] = true;
        current.update(change);
        return state();
    }
    bool byPhone() const override { return false; }
    std::string describe(const Json &state) const override {
        auto text = tr("Connected directly to %1.", name) + " ";
        return state.value("status", std::string()) == "wrong_password"
                   ? text + tr("It rejected the password; check it under Choose LED strip.")
                   : text + tr("The phone cannot use it meanwhile.");
    }
};
