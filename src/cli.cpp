// Interactive version: type commands and see replies. Works on any system.
#include <exception>
#include <iostream>
#include <string>

#include "command.h"
#include "store.h"

int main(int argc, char** argv) {
    try {
        Store store(1000, argc > 1 ? argv[1] : "data.log");
        std::cout << "mini-kv: type a command, or QUIT to leave\n";
        std::string line;
        while (std::cout << "> " && std::getline(std::cin, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line == "QUIT" || line == "quit") break;
            if (!line.empty()) std::cout << run_command(store, line) << '\n';
        }
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << '\n';
        return 1;
    }
}
