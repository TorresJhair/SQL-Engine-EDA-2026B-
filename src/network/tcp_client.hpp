#pragma once

#include "network/protocol.hpp"

#include <csignal>
#include <cstdint>
#include <string>

namespace sql {

// Cliente TCP bloqueante. Cada instancia es de un solo hilo; roundTrip envia una
// peticion y espera una respuesta completa.
class TCPClient {
public:
    TCPClient() = default;
    ~TCPClient();
    TCPClient(const TCPClient&) = delete;
    TCPClient& operator=(const TCPClient&) = delete;

    bool connectTo(const std::string& host, std::uint16_t port, std::string& error);
    bool roundTrip(const std::string& sql, Response& response, std::string& error,
                   const volatile std::sig_atomic_t* interrupted = nullptr);
    void close();
    bool connected() const { return fd_ >= 0; }
    int fd() const { return fd_; }

private:
    int fd_ = -1;
};

}  // namespace sql
