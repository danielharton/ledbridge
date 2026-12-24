#pragma once
#include "Core.h"
#include "families_json.h" // Generated from protocol/data/families.json.
#include <ctime>

/// The nine-byte commands of the controllers the original app knows, the same ones the phone app
/// sends. Changes and states are JSON with the fields of the phone's /v1/state.
namespace protocol {
inline constexpr const char *DEFAULT_PASSWORD = "A1234567";

inline std::string lower(std::string s) {
    for (auto &c : s)
        c = (char)std::tolower((unsigned char)c);
    return s;
}
struct Effect {
    int id;
    std::string english, romanian;
    const std::string &name() const { return text::romanian ? romanian : english; }
};
class Family {
    std::string powerCommand, colorCommand, brightnessCommand, speedCommand, effectCommand;

    static void replace(std::string &command, const char *what, int value) {
        auto at = command.find(what);
        if (at != std::string::npos)
            command.replace(at, 2, hex({(unsigned char)value}));
    }
    static Bytes fill(std::string command, int value) {
        replace(command, "NN", value);
        // DMX controllers also want the brightness on a scale of 32.
        replace(command, "SS", value * 32 / 100);
        return unhex(command);
    }
    static std::string optional(const Json &json, const char *key) {
        return json.at(key).is_null() ? "" : json.at(key).get<std::string>();
    }

  public:
    std::vector<std::string> prefixes;
    std::vector<Effect> effects;

    Family(const Json &json, const Json &effectLists)
        : powerCommand(json.at("power")), colorCommand(optional(json, "color")),
          brightnessCommand(json.at("brightness")), speedCommand(json.at("speed")),
          effectCommand(optional(json, "effect")),
          prefixes(json.at("prefixes").get<std::vector<std::string>>()) {
        if (json.at("effects").is_null())
            return;
        for (auto &range : effectLists.at(json.at("effects").get<std::string>()))
            for (int id = range.at("from"); id <= range.at("to"); id++) {
                auto name = [&](const char *language) {
                    std::string s = range.at(language);
                    auto at = s.find('#');
                    return at == std::string::npos ? s : s.replace(at, 1, std::to_string(id));
                };
                effects.push_back({id, name("en"), name("ro")});
            }
    }
    bool hasColor() const { return !colorCommand.empty(); }
    bool hasEffect(int id) const {
        for (auto &e : effects)
            if (e.id == id)
                return true;
        return false;
    }
    Bytes power(bool on) const { return fill(powerCommand, on); }
    Bytes brightness(int percent) const { return fill(brightnessCommand, percent); }
    Bytes speed(int percent) const { return fill(speedCommand, percent); }
    Bytes effect(int id) const { return fill(effectCommand, id); }
    Bytes color(const std::string &html) const {
        auto rgb = html.size() == 7 && html[0] == '#' ? unhex(lower(html.substr(1))) : Bytes();
        if (rgb.size() != 3 || !hasColor())
            throw std::runtime_error("Invalid color");
        auto command = colorCommand;
        replace(command, "RR", rgb[0]);
        replace(command, "GG", rgb[1]);
        replace(command, "BB", rgb[2]);
        return unhex(command);
    }
};

inline const Json &table() {
    static const Json json = Json::parse(FAMILIES_JSON);
    return json;
}
inline bool startsWith(const std::string &s, const std::string &prefix) {
    return s.compare(0, prefix.size(), prefix) == 0;
}
/// Whether the original app would list a device with this name.
inline bool accepted(const std::string &name) {
    static const std::string prefix = table().at("namePrefix");
    return startsWith(name, prefix);
}
/// Null for controllers whose commands are not known. The most specific prefixes come first.
inline const Family *family(const std::string &name) {
    static const std::vector<Family> all = [] {
        std::vector<Family> out;
        for (auto &f : table().at("families"))
            out.emplace_back(f, table().at("effects"));
        return out;
    }();
    for (auto &f : all)
        for (auto &prefix : f.prefixes)
            if (startsWith(name, prefix))
                return &f;
    return nullptr;
}
inline bool validPassword(const std::string &password) {
    return password.size() == 8 &&
           password.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos;
}
/// Sent once per connection: the controller's password plus the clock for its own timers.
inline Bytes login(const std::string &password, const std::tm &now) {
    auto p = unhex(lower(password));
    int day = now.tm_wday ? now.tm_wday : 7;
    return {0x2a,
            0x02,
            p.at(0),
            p.at(1),
            p.at(2),
            p.at(3),
            (unsigned char)(day << 5 | now.tm_hour),
            (unsigned char)now.tm_min,
            0xaf};
}
inline bool passwordRejected(const Bytes &reply) {
    return reply.size() >= 3 && reply[0] == 0x2a && reply[1] == 0x05 && reply[2] == 0x01;
}

/// Why an API client's change makes no sense for this strip, empty if it does. The messages are
/// those of the phone's API.
inline std::string invalid(const Json &change, const Family &family) {
    if (!change.is_object())
        return "The body must be a JSON object";
    for (auto &[key, value] : change.items()) {
        auto within = [&, v = &value](int low, int high) {
            return v->is_number_integer() && *v >= low && *v <= high;
        };
        if (key == "power") {
            if (!value.is_boolean())
                return "power must be true or false";
        } else if (key == "color") {
            auto text = value.is_string() ? value.get<std::string>() : "";
            if (text.size() != 7 || text[0] != '#' ||
                text.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos)
                return "color must look like #ff8800";
            if (!family.hasColor())
                return "This strip has no colors";
        } else if (key == "effect") {
            if (!within(0, 255) || !family.hasEffect(value))
                return "Unknown effect; see /v1/effects";
        } else if (key == "brightness" || key == "speed") {
            if (!within(0, 100))
                return key + " must be a whole number from 0 to 100";
        } else
            return "Unknown field: " + key;
    }
    if (change.contains("color") && change.contains("effect"))
        return "Send either color or effect, not both";
    return change.empty() ? "Nothing to change" : "";
}
/// Puts a newer change on top of an older one that was not sent yet.
inline void merge(Json &into, const Json &newer) {
    bool look = newer.contains("color") || newer.contains("effect");
    if (look) {
        into.erase("color");
        into.erase("effect");
        if (into.contains("power")) // Off, then a color: the light should end up on.
            into["power"] = true;
    }
    into.update(newer);
}
/// Choosing a color or effect also switches the light on unless the change says otherwise.
inline std::vector<Bytes> commands(const Family &family, const Json &change, const Json &current) {
    bool look = change.contains("color") || change.contains("effect");
    bool on = change.contains("power") ? change["power"].get<bool>()
                                       : look && current.value("power", Json()) != true;
    std::vector<Bytes> out;
    if (on)
        out.push_back(family.power(true));
    if (change.contains("color"))
        out.push_back(family.color(change["color"]));
    if (change.contains("effect"))
        out.push_back(family.effect(change["effect"]));
    if (change.contains("brightness"))
        out.push_back(family.brightness(change["brightness"]));
    if (change.contains("speed"))
        out.push_back(family.speed(change["speed"]));
    if (change.contains("power") && !on)
        out.push_back(family.power(false));
    return out;
}
} // namespace protocol
