#pragma once

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <functional>
#include <list>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

// A thread-safe key-value store with a fixed capacity.
//
//   * entries_ is a doubly linked list. Front = most recently used.
//   * index_ maps each key to its position in that list.
//
// Together they make get, set and del O(1) on average.
class Store {
public:
    // Returns the current time in milliseconds. Tests pass a fake clock.
    using Clock = std::function<std::int64_t()>;

    // An empty log_path means "memory only".
    explicit Store(std::size_t capacity, std::string log_path = "", Clock clock = system_clock_ms);

    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;

    std::optional<std::string> get(const std::string& key);

    // ttl_ms: how long the key lives. No value = it never expires.
    void set(const std::string& key, const std::string& value,
             std::optional<std::int64_t> ttl_ms = std::nullopt);

    bool del(const std::string& key);

    // Adds 1 to an integer value and returns the result. A missing key counts
    // as 0. Returns nullopt if the value is not an integer or would overflow.
    std::optional<std::int64_t> incr(const std::string& key);

    // Milliseconds left. -1 = never expires, -2 = no such key.
    std::int64_t ttl_ms(const std::string& key);

    // Number of stored keys, after removing expired ones. O(n).
    std::size_t size();

    // Rewrites the log so that it holds one record per live key.
    void compact();

    static std::int64_t system_clock_ms();

private:
    static constexpr std::int64_t kNeverExpires = 0;

    struct Entry {
        std::string key;
        std::string value;
        std::int64_t expires_at;  // kNeverExpires, or a time in ms
    };
    using EntryList = std::list<Entry>;

    // The functions below expect mutex_ to be held by the caller.
    EntryList::iterator find_live(const std::string& key);
    void put(const std::string& key, const std::string& value, std::int64_t expires_at);
    void erase(EntryList::iterator it);
    void remove_expired();
    bool is_expired(const Entry& entry) const;

    void replay_log();
    void open_log();
    void log_set(const Entry& entry);
    void log_del(const std::string& key);

    const std::size_t capacity_;
    const std::string log_path_;
    const Clock clock_;

    std::mutex mutex_;
    EntryList entries_;
    std::unordered_map<std::string, EntryList::iterator> index_;
    std::ofstream log_;
};
