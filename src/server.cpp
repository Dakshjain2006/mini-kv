// TCP server (Linux and macOS). One thread per client, all sharing one Store.
// It listens on localhost only, because there is no login.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <string>
#include <thread>

#include "command.h"
#include "store.h"

namespace {

constexpr std::size_t kMaxLineLength = 1024 * 1024;  // 1 MB
constexpr int kMaxClients = 100;
std::atomic<int> active_clients{0};

bool send_all(int socket, const std::string& data) {
    std::size_t sent = 0;
    while (sent < data.size()) {  // send() may accept only part of the data
        const ssize_t count = send(socket, data.data() + sent, data.size() - sent, 0);
        if (count <= 0) return false;
        sent += static_cast<std::size_t>(count);
    }
    return true;
}

void serve_client(int client, Store& store) {
    std::string buffer;
    char chunk[4096];
    bool open = true;
    while (open) {
        const ssize_t count = recv(client, chunk, sizeof chunk, 0);
        if (count <= 0) break;
        buffer.append(chunk, static_cast<std::size_t>(count));

        // TCP is a stream: one recv() may hold half a command, or several.
        std::size_t start = 0;
        std::size_t newline;
        while (open && (newline = buffer.find('\n', start)) != std::string::npos) {
            std::string line = buffer.substr(start, newline - start);
            start = newline + 1;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line == "QUIT") {
                open = false;
            } else {
                open = send_all(client, run_command(store, line) + "\n");
            }
        }
        buffer.erase(0, start);
        if (buffer.size() > kMaxLineLength) {
            send_all(client, "ERROR line too long\n");
            break;
        }
    }
    close(client);
    --active_clients;
}

}  // namespace

int main(int argc, char** argv) {
    const int port = argc > 1 ? std::atoi(argv[1]) : 7878;
    const std::string log_path = argc > 2 ? argv[2] : "data.log";
    const long capacity = argc > 3 ? std::atol(argv[3]) : 10000;
    if (port < 1 || port > 65535 || capacity < 1) {
        std::cerr << "usage: kv_server [port] [log file] [capacity]\n";
        return 1;
    }
    // Without this, writing to a client that has left would end the program.
    std::signal(SIGPIPE, SIG_IGN);

    try {
        Store store(static_cast<std::size_t>(capacity), log_path);

        const int listener = socket(AF_INET, SOCK_STREAM, 0);
        const int yes = 1;
        setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = htons(static_cast<std::uint16_t>(port));
        if (listener < 0 || bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0 ||
            listen(listener, 64) != 0) {
            std::cerr << "cannot listen on port " << port << '\n';
            return 1;
        }
        std::cout << "listening on 127.0.0.1:" << port << std::endl;

        while (true) {
            const int client = accept(listener, nullptr, nullptr);
            if (client < 0) continue;
            if (active_clients >= kMaxClients) {
                send_all(client, "ERROR too many clients\n");
                close(client);
                continue;
            }
            ++active_clients;
            std::thread(serve_client, client, std::ref(store)).detach();
        }
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << '\n';
        return 1;
    }
}
