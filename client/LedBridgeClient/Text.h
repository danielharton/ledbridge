#pragma once
#include <atomic>
#include <cstring>
#include <string>

/// English texts are the keys; anything without a translation stays English.
namespace text {
inline std::atomic<bool> romanian{false};

struct Pair {
    const char *en, *ro;
};
inline constexpr Pair ROMANIAN[] = {
#include "Romanian.inc"
};

inline const char *find(const char *english) {
    for (auto &p : ROMANIAN)
        if (!std::strcmp(p.en, english))
            return p.ro;
    return nullptr;
}
} // namespace text

inline std::string tr(const char *english) {
    auto translated = text::romanian ? text::find(english) : nullptr;
    return translated ? translated : english;
}
/// Puts the value where the text says %1.
inline std::string tr(const char *english, const std::string &value) {
    auto s = tr(english);
    auto at = s.find("%1");
    return at == std::string::npos ? s : s.replace(at, 2, value);
}
