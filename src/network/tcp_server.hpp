#pragma once

#include "network/protocol.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

namespace sql {

// Servidor TCP con un hilo por cliente. start() abre el socket y serve() bloquea en el
// accept; stop() cierra las conexiones activas y hace que serve() haga join de sus hilos.
class TCPServer {
public:
    using Handler = std::function<Response(const std::string&)>;

    TCPServer(std::uint16_t port, Handler handler);
    ~TCPServer();
    TCPServer(const TCPServer&) = delete;
    TCPServer& operator=(const TCPServer&) = delete;

    bool start(std::string& error);
    void serve();
    void stop();
    std::uint16_t boundPort() const { return bound_port_; }

private:
    void handleClient(int fd);

    std::uint16_t port_ = 0;
    std::uint16_t bound_port_ = 0;
    Handler handler_;
    int listen_fd_ = -1;
    std::atomic<bool> stop_{false};
    std::mutex clients_mutex_;
    std::unordered_set<int> clients_;
    std::vector<std::thread> workers_;
};

}  // namespace sql
