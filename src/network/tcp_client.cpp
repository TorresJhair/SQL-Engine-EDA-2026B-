#include "network/tcp_client.hpp"

#include <cerrno>
#include <cstring>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

namespace sql {

TCPClient::~TCPClient() { close(); }

void TCPClient::close() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

bool TCPClient::connectTo(const std::string& host, std::uint16_t port, std::string& error) {
    close();

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    addrinfo* addresses = nullptr;
    const std::string service = std::to_string(port);
    const int resolved = ::getaddrinfo(host.c_str(), service.c_str(), &hints, &addresses);
    if (resolved != 0) {
        error = std::string("no se pudo resolver '") + host + "': " + ::gai_strerror(resolved);
        return false;
    }

    std::string last_error = "sin direcciones para conectar";
    for (addrinfo* address = addresses; address != nullptr; address = address->ai_next) {
        const int fd = ::socket(address->ai_family, address->ai_socktype, address->ai_protocol);
        if (fd < 0) {
            last_error = std::string("no se pudo crear el socket: ") + std::strerror(errno);
            continue;
        }
        if (::connect(fd, address->ai_addr, address->ai_addrlen) == 0) {
            fd_ = fd;
            ::freeaddrinfo(addresses);
            return true;
        }
        last_error = std::string("no se pudo conectar: ") + std::strerror(errno);
        ::close(fd);
    }

    ::freeaddrinfo(addresses);
    error = last_error;
    return false;
}

bool TCPClient::roundTrip(const std::string& sql, Response& response, std::string& error,
                          const volatile std::sig_atomic_t* interrupted) {
    if (fd_ < 0) {
        error = "el cliente no esta conectado";
        return false;
    }

    std::vector<std::uint8_t> frame;
    if (!encodeRequestFrame(sql, frame, error)) return false;
    if (!writeExact(fd_, frame.data(), frame.size(), error, interrupted)) return false;
    return readResponse(fd_, response, error, interrupted);
}

}  // namespace sql
