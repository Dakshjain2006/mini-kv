#include "command.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <exception>

#include "store.h"

namespace {

// Removes the first word from `rest` and returns it.
std::string take_word(std::string& rest) {
    const auto space = rest.find(' ');
    std::string word = rest.substr(0, space);
    rest = space == std::string::npos ? "" : rest.substr(space + 1);
    return word;
}

std::string dispatch(Store& store, const std::string& line) {
    std::string rest = line;
    std::string name = take_word(rest);
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });

    if (name == "PING") return "PONG";
    if (name == "SIZE") return std::to_string(store.size());
    if (name == "COMPACT") {
        store.compact();
        return "OK";
    }

    const bool known = name == "SET" || name == "SETEX" || name == "GET" || name == "DEL" ||
                       name == "INCR" || name == "TTL";
    if (!known) return "ERROR unknown command";

    const std::string key = take_word(rest);
    if (key.empty()) return "ERROR a key is required";

    if (name == "SET") {  // the value is the rest of the line, spaces included
        store.set(key, rest);
        return "OK";
    }
    if (name == "SETEX") {
        const std::string text = take_word(rest);
        std::int64_t seconds = 0;
        const char* end = text.data() + text.size();
        auto [parsed_to, error] = std::from_chars(text.data(), end, seconds);
        constexpr std::int64_t kMaxSeconds = 10LL * 365 * 24 * 60 * 60;  // about 10 years
        if (error != std::errc() || parsed_to != end || seconds < 1 || seconds > kMaxSeconds) {
            return "ERROR seconds must be a positive whole number, at most 10 years";
        }
        store.set(key, rest, seconds * 1000);
        return "OK";
    }

    if (!rest.empty()) return "ERROR too many arguments";

    if (name == "GET") {
        const auto value = store.get(key);
        return value ? "VALUE " + *value : "NIL";
    }
    if (name == "DEL") return store.del(key) ? "1" : "0";
    if (name == "INCR") {
        const auto number = store.incr(key);
        return number ? std::to_string(*number) : "ERROR value is not an integer or is too large";
    }
    // TTL, rounded up to whole seconds
    const std::int64_t left = store.ttl_ms(key);
    return std::to_string(left < 0 ? left : (left + 999) / 1000);
}

}  // namespace

std::string run_command(Store& store, const std::string& line) {
    try {
        return dispatch(store, line);
    } catch (const std::exception& error) {
        return std::string("ERROR ") + error.what();
    }
}
