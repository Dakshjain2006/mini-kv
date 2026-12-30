// Measures operations per second inside one process, on one thread.
#include <chrono>
#include <filesystem>
#include <iostream>
#include <random>
#include <string>
#include <vector>

#include "../src/store.h"

template <typename Work>
void measure(const char* name, int operations, Work work) {
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < operations; ++i) work(i);
    const std::chrono::duration<double> taken = std::chrono::steady_clock::now() - start;
    std::cout << name << ": " << static_cast<long>(operations / taken.count()) << " ops/sec\n";
}

int main() {
    constexpr int kKeys = 100000;
    constexpr int kOperations = 1000000;
    std::vector<std::string> keys;
    for (int i = 0; i < kKeys; ++i) keys.push_back("key:" + std::to_string(i));
    std::mt19937 random(1);
    std::vector<int> order(kOperations);
    for (int& i : order) i = static_cast<int>(random() % kKeys);
    const std::string value(100, 'x');

    Store memory(kKeys);
    measure("SET, memory only", kOperations, [&](int i) { memory.set(keys[order[i]], value); });
    measure("GET             ", kOperations, [&](int i) { memory.get(keys[order[i]]); });

    const auto path = (std::filesystem::temp_directory_path() / "mini_kv_bench.log").string();
    std::filesystem::remove(path);
    {
        Store logged(kKeys, path);
        measure("SET, with log   ", kOperations / 5,
                [&](int i) { logged.set(keys[order[i]], value); });
    }
    std::filesystem::remove(path);
}
