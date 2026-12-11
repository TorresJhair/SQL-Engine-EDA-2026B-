#include "network/tcp_server.hpp"

#include <cerrno>
#include <csignal>
#include <cstring>
#include <exception>
#include <functional>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>

namespace sql {
namespace {

bool fail(std::string& error, const std::string& message) {
    error = message;
    return false;
}

}  // namespace

TCPServer::TCPServer(std::uint16_t port, Handler handler)
    : port_(port), handler_(std::move(handler)) {}

TCPServer::~TCPServer() {
    stop();
    if (listen_fd_ >= 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
    }
    joinAll();
}

std::size_t TCPServer::workerCount() {
    std::lock_guard<std::mutex> lock(workers_mutex_);
    return workers_.size();
}

void TCPServer::reapFinished() {
    std::lock_guard<std::mutex> lock(workers_mutex_);
    for (auto it = workers_.begin(); it != workers_.end();) {
        if (it->done.load()) {
            it->thread.join();
            it = workers_.erase(it);
        } else {
            ++it;
        }
    }
}

void TCPServer::joinAll() {
    std::lock_guard<std::mutex> lock(workers_mutex_);
    for (Worker& worker : workers_) {
        if (worker.thread.joinable()) worker.thread.join();
    }
    workers_.clear();
}

bool TCPServer::start(std::string& error) {
    if (listen_fd_ >= 0) return fail(error, "el servidor ya esta iniciado");
    if (!handler_) return fail(error, "el servidor no tiene un handler de consultas");

    // Un cliente que se desconecta no debe tumbar el proceso al escribirle.
    std::signal(SIGPIPE, SIG_IGN);

    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return fail(error, std::string("no se pudo crear el socket: ") + std::strerror(errno));

    int yes = 1;
    if (::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)) != 0) {
        const std::string message = std::strerror(errno);
        ::close(fd);
        return fail(error, std::string("no se pudo configurar SO_REUSEADDR: ") + message);
    }

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(port_);
    if (::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        const std::string message = std::strerror(errno);
        ::close(fd);
        return fail(error, std::string("no se pudo hacer bind: ") + message);
    }
    if (::listen(fd, SOMAXCONN) != 0) {
        const std::string message = std::strerror(errno);
        ::close(fd);
        return fail(error, std::string("no se pudo escuchar: ") + message);
    }

    // El accept no debe bloquearse si stop() llega justo despues de poll(): el socket de
    // escucha es no bloqueante y los clientes aceptados se devuelven al modo bloqueante.
    const int listen_flags = ::fcntl(fd, F_GETFL, 0);
    if (listen_flags < 0 || ::fcntl(fd, F_SETFL, listen_flags | O_NONBLOCK) != 0) {
        const std::string message = std::strerror(errno);
        ::close(fd);
        return fail(error, std::string("no se pudo configurar el socket de escucha: ") + message);
    }

    sockaddr_in bound{};
    socklen_t bound_size = sizeof(bound);
    if (::getsockname(fd, reinterpret_cast<sockaddr*>(&bound), &bound_size) != 0) {
        const std::string message = std::strerror(errno);
        ::close(fd);
        return fail(error, std::string("no se pudo consultar el puerto: ") + message);
    }

    listen_fd_ = fd;
    bound_port_ = ntohs(bound.sin_port);
    stop_.store(false);
    return true;
}

void TCPServer::stop() {
    stop_.store(true);
    std::lock_guard<std::mutex> lock(clients_mutex_);
    for (int fd : clients_) {
        ::shutdown(fd, SHUT_RDWR);
    }
}

void TCPServer::serve() {
    if (listen_fd_ < 0) return;

    while (!stop_.load()) {
        // Une los hilos de clientes que ya se desconectaron para liberar sus recursos.
        reapFinished();
        pollfd descriptor{};
        descriptor.fd = listen_fd_;
        descriptor.events = POLLIN;
        const int ready = ::poll(&descriptor, 1, 100);
        if (ready < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (ready == 0) continue;
        if ((descriptor.revents & POLLIN) == 0) {
            if (descriptor.revents & (POLLERR | POLLHUP | POLLNVAL)) break;
            continue;
        }

        sockaddr_in peer{};
        socklen_t peer_size = sizeof(peer);
        const int client = ::accept(listen_fd_, reinterpret_cast<sockaddr*>(&peer), &peer_size);
        if (client < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            break;
        }
        const int client_flags = ::fcntl(client, F_GETFL, 0);
        if (client_flags >= 0) {
            ::fcntl(client, F_SETFL, client_flags & ~O_NONBLOCK);
        }
        {
            std::lock_guard<std::mutex> lock(clients_mutex_);
            clients_.insert(client);
        }
        if (stop_.load()) {
            ::shutdown(client, SHUT_RDWR);
        }
        std::lock_guard<std::mutex> lock(workers_mutex_);
        Worker& worker = workers_.emplace_back();
        worker.thread = std::thread(&TCPServer::handleClient, this, client, std::ref(worker.done));
    }

    const int listen_fd = listen_fd_;
    listen_fd_ = -1;
    if (listen_fd >= 0) ::close(listen_fd);

    joinAll();
}

void TCPServer::handleClient(int fd, std::atomic<bool>& done) {
    std::string session_db;  // estado de sesion: vive lo que vive la conexion
    while (!stop_.load()) {
        std::string sql;
        std::string error;
        if (!readRequest(fd, sql, error)) break;

        Response response;
        try {
            response = handler_(sql, session_db);
        } catch (const std::exception& e) {
            response.status = WireStatus::Internal;
            response.payload = std::string("linea 0, columna 0: fallo interno: ") + e.what();
        } catch (...) {
            response.status = WireStatus::Internal;
            response.payload = "linea 0, columna 0: fallo interno desconocido";
        }

        if (!writeResponse(fd, response, error)) break;
    }

    {
        std::lock_guard<std::mutex> lock(clients_mutex_);
        clients_.erase(fd);
    }
    ::close(fd);
    done.store(true);
}

}  // namespace sql
