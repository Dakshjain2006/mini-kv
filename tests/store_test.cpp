// A small test program with no outside library. Exit code 0 = all passed.
#include <filesystem>
#include <fstream>
#include <iostream>
#include <list>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "../src/command.h"
#include "../src/store.h"

static int failures = 0;
static int checks = 0;

#define CHECK(condition)                                                              \
    do {                                                                              \
        ++checks;                                                                     \
        if (!(condition)) {                                                           \
            ++failures;                                                               \
            std::cerr << "FAILED line " << __LINE__ << ": " << #condition << '\n';    \
        }                                                                             \
    } while (false)

struct TempLog {
    std::string path = (std::filesystem::temp_directory_path() / "mini_kv_test.log").string();
    TempLog() { std::filesystem::remove(path); }
    ~TempLog() { std::filesystem::remove(path); }
};

void test_basic_operations() {
    Store store(10);
    CHECK(!store.get("a"));
    store.set("a", "1");
    CHECK(store.get("a") == "1");
    store.set("a", "2");
    CHECK(store.get("a") == "2");
    CHECK(store.size() == 1);
    CHECK(store.del("a"));
    CHECK(!store.del("a"));
    CHECK(!store.get("a"));
}

void test_evicts_least_recently_used() {
    Store store(2);
    store.set("a", "1");
    store.set("b", "2");
    store.get("a");       // b is now the least recently used
    store.set("c", "3");  // removes b
    CHECK(store.get("a") == "1");
    CHECK(!store.get("b"));
    CHECK(store.get("c") == "3");
    CHECK(store.size() == 2);
}

void test_expiry() {
    std::int64_t now = 1000;
    Store store(10, "", [&] { return now; });
    store.set("a", "1", 500);
    store.set("b", "2");
    CHECK(store.ttl_ms("a") == 500);
    CHECK(store.ttl_ms("b") == -1);
    CHECK(store.ttl_ms("missing") == -2);
    now = 1499;
    CHECK(store.get("a") == "1");
    now = 1500;
    CHECK(!store.get("a"));
    CHECK(store.size() == 1);

    store.set("b", "3", 100);
    store.set("b", "4");  // a plain set removes the old expiry
    now = 9999;
    CHECK(store.get("b") == "4");
}

void test_incr() {
    std::int64_t now = 0;
    Store store(10, "", [&] { return now; });
    CHECK(store.incr("n") == 1);
    CHECK(store.incr("n") == 2);
    store.set("text", "hello");
    CHECK(!store.incr("text"));
    CHECK(store.get("text") == "hello");
    store.set("max", "9223372036854775807");
    CHECK(!store.incr("max"));
    store.set("limited", "5", 100);
    CHECK(store.incr("limited") == 6);
    CHECK(store.ttl_ms("limited") == 100);  // incr keeps the expiry
}

void test_data_survives_restart() {
    TempLog log;
    {
        Store store(10, log.path);
        store.set("name", "Asha Rao");
        store.set("odd bytes", std::string("a\nb\0c", 5));
        store.set("gone", "x");
        store.del("gone");
    }
    Store store(10, log.path);
    CHECK(store.get("name") == "Asha Rao");
    CHECK(store.get("odd bytes") == std::string("a\nb\0c", 5));
    CHECK(!store.get("gone"));
    CHECK(store.size() == 2);
}

void test_eviction_is_the_same_after_restart() {
    TempLog log;
    {
        Store store(2, log.path);
        store.set("a", "1");
        store.set("b", "2");
        store.get("a");
        store.set("c", "3");
    }
    Store store(2, log.path);
    CHECK(store.get("a") == "1");
    CHECK(!store.get("b"));
    CHECK(store.get("c") == "3");
}

void test_keys_expire_while_stopped() {
    TempLog log;
    std::int64_t now = 1000;
    {
        Store store(10, log.path, [&] { return now; });
        store.set("a", "old");
        store.set("a", "new", 500);
    }
    now = 2000;
    Store store(10, log.path, [&] { return now; });
    CHECK(!store.get("a"));  // must not fall back to "old"
}

// Cut the log at every possible byte, as a crash might, and restart.
void test_recovers_from_log_cut_at_any_byte() {
    TempLog log;
    {
        Store store(10, log.path);
        store.set("first", "one");
        store.set("second", "two");
    }
    std::string full;
    {
        std::ifstream in(log.path, std::ios::binary);
        full.assign(std::istreambuf_iterator<char>(in), {});
    }
    const std::size_t first_record = full.find("S ", 1);
    for (std::size_t length = 0; length <= full.size(); ++length) {
        {
            std::ofstream out(log.path, std::ios::binary | std::ios::trunc);
            out.write(full.data(), static_cast<std::streamsize>(length));
        }
        {
            Store store(10, log.path);
            CHECK(store.get("first").has_value() == (length >= first_record));
            CHECK(store.get("second").has_value() == (length == full.size()));
            store.set("after", "crash");
        }
        Store store(10, log.path);
        CHECK(store.get("after") == "crash");
    }
}

void test_compact() {
    TempLog log;
    {
        Store store(2, log.path);
        for (int i = 0; i < 1000; ++i) store.set("counter", std::to_string(i));
        store.set("other", "x");
        store.get("counter");
        const auto before = std::filesystem::file_size(log.path);
        store.compact();
        CHECK(std::filesystem::file_size(log.path) < before / 100);
        store.set("counter", "after");  // the log still works
        store.get("other");
        store.compact();
    }
    Store store(2, log.path);
    CHECK(store.get("counter") == "after");
    CHECK(store.get("other") == "x");
}

// Compare 200,000 random operations with a simple, slow and obviously correct
// version that searches a list from the front each time.
void test_matches_simple_version() {
    constexpr std::size_t kCapacity = 20;
    Store store(kCapacity);
    std::list<std::pair<std::string, std::string>> simple;
    auto find = [&](const std::string& key) {
        auto it = simple.begin();
        while (it != simple.end() && it->first != key) ++it;
        return it;
    };
    std::mt19937 random(42);
    bool same = true;
    for (int i = 0; i < 200000 && same; ++i) {
        const std::string key = "k" + std::to_string(random() % 40);
        const int action = static_cast<int>(random() % 10);
        auto it = find(key);
        if (action < 5) {
            const auto actual = store.get(key);
            if (it == simple.end()) {
                same = !actual;
            } else {
                same = actual == it->second;
                simple.splice(simple.begin(), simple, it);
            }
        } else if (action < 9) {
            const std::string value = std::to_string(i);
            store.set(key, value);
            if (it != simple.end()) simple.erase(it);
            else if (simple.size() == kCapacity) simple.pop_back();
            simple.emplace_front(key, value);
        } else {
            same = store.del(key) == (it != simple.end());
            if (it != simple.end()) simple.erase(it);
        }
    }
    CHECK(same);
    CHECK(store.size() == simple.size());
}

void test_no_lost_updates_between_threads() {
    Store store(10);
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&] {
            for (int i = 0; i < 10000; ++i) store.incr("hits");
        });
    }
    for (auto& thread : threads) thread.join();
    CHECK(store.get("hits") == "80000");
}

void test_commands() {
    Store store(10);
    CHECK(run_command(store, "PING") == "PONG");
    CHECK(run_command(store, "SET name Asha Rao") == "OK");
    CHECK(run_command(store, "get name") == "VALUE Asha Rao");
    CHECK(run_command(store, "GET missing") == "NIL");
    CHECK(run_command(store, "SET word NIL") == "OK");
    CHECK(run_command(store, "GET word") == "VALUE NIL");  // not confused with "no key"
    CHECK(run_command(store, "SETEX code 60 1234") == "OK");
    CHECK(run_command(store, "TTL code") == "60");
    CHECK(run_command(store, "SETEX code abc 1").rfind("ERROR", 0) == 0);
    CHECK(run_command(store, "SETEX code -5 1").rfind("ERROR", 0) == 0);
    CHECK(run_command(store, "SETEX code 9223372036854775807 1").rfind("ERROR", 0) == 0);
    CHECK(run_command(store, "INCR name").rfind("ERROR", 0) == 0);
    CHECK(run_command(store, "GET").rfind("ERROR", 0) == 0);
    CHECK(run_command(store, "GET a b").rfind("ERROR", 0) == 0);
    CHECK(run_command(store, "FLY").rfind("ERROR", 0) == 0);
    CHECK(run_command(store, "").rfind("ERROR", 0) == 0);
}

int main() {
    test_basic_operations();
    test_evicts_least_recently_used();
    test_expiry();
    test_incr();
    test_data_survives_restart();
    test_eviction_is_the_same_after_restart();
    test_keys_expire_while_stopped();
    test_recovers_from_log_cut_at_any_byte();
    test_compact();
    test_matches_simple_version();
    test_no_lost_updates_between_threads();
    test_commands();
    std::cout << checks - failures << " of " << checks << " checks passed\n";
    return failures == 0 ? 0 : 1;
}
