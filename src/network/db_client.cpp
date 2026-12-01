#include "network/tcp_client.hpp"

#include <cerrno>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <poll.h>
#include <string>
#include <unistd.h>

namespace {

volatile std::sig_atomic_t g_interrupted = 0;

void onSignal(int) { g_interrupted = 1; }

void usage(const char* program) {
    std::cout << "uso: " << program
              << " [--host <host>] [--port <n>]\n"
                 "  --host  direccion del servidor (default: 127.0.0.1)\n"
                 "  --port  puerto TCP (default: 5432)\n"
                 "Escribe una consulta terminada en ';'. Ctrl+D o Ctrl+C para salir.\n";
}

bool parsePort(const char* text, std::uint16_t& out) {
    if (text == nullptr || *text == '\0') return false;
    unsigned long long value = 0;
    const char* end = text + std::strlen(text);
    const std::from_chars_result parsed = std::from_chars(text, end, value);
    if (parsed.ec != std::errc() || parsed.ptr != end || value > 65535) return false;
    out = static_cast<std::uint16_t>(value);
    return true;
}

bool hasNonSpace(const std::string& text) {
    return text.find_first_not_of(" \t\r\n") != std::string::npos;
}

class StdinReader {
public:
    bool readLine(std::string& line) {
        while (true) {
            if (g_interrupted != 0) return false;
            const std::size_t newline = buffer_.find('\n');
            if (newline != std::string::npos) {
                line.assign(buffer_, 0, newline);
                buffer_.erase(0, newline + 1);
                return true;
            }
            if (eof_) {
                if (buffer_.empty()) return false;
                line.swap(buffer_);
                return true;
            }

            pollfd descriptor{};
            descriptor.fd = STDIN_FILENO;
            descriptor.events = POLLIN;
            const int ready = ::poll(&descriptor, 1, 100);
            if (ready < 0) {
                if (errno == EINTR) continue;
                return false;
            }
            if (ready == 0) continue;
            if ((descriptor.revents & (POLLERR | POLLNVAL)) != 0) return false;

            char chunk[4096];
            const ssize_t received = ::read(STDIN_FILENO, chunk, sizeof(chunk));
            if (received > 0) {
                buffer_.append(chunk, static_cast<std::size_t>(received));
            } else if (received == 0) {
                eof_ = true;
            } else if (errno != EINTR) {
                return false;
            }
        }
    }

private:
    std::string buffer_;
    bool eof_ = false;
};

std::size_t findTerminator(const std::string& text) {
    bool in_single = false;
    bool in_double = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\'' && !in_double) {
            in_single = !in_single;
        } else if (c == '"' && !in_single) {
            in_double = !in_double;
        } else if (c == ';' && !in_single && !in_double) {
            return i;
        }
    }
    return std::string::npos;
}

bool sendAndPrint(sql::TCPClient& client, const std::string& sql) {
    const auto start = std::chrono::steady_clock::now();
    sql::Response response;
    std::string error;
    if (!client.roundTrip(sql, response, error, &g_interrupted)) {
        if (g_interrupted != 0) return true;
        std::cerr << "[ERROR] " << error << "\n";
        return false;
    }
    const auto end = std::chrono::steady_clock::now();
    const double rtt_ms =
        std::chrono::duration<double, std::milli>(end - start).count();

    if (response.status == sql::WireStatus::Ok) {
        std::cout << response.payload;
        if (response.payload.empty() || response.payload.back() != '\n') std::cout << '\n';
    } else {
        std::cout << "ERROR [" << sql::statusName(response.status) << "] "
                  << response.payload << '\n';
    }
    std::cout << "[cliente] RTT=" << std::fixed << std::setprecision(3) << rtt_ms
              << " ms\n";
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    std::string host = "127.0.0.1";
    std::uint16_t port = 5432;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            usage(argv[0]);
            return 0;
        }
        if (arg == "--host" || arg == "--port") {
            if (i + 1 >= argc) {
                std::cerr << "[ERROR] falta el valor de " << arg << "\n";
                return 2;
            }
            const char* value = argv[++i];
            if (arg == "--host") {
                host = value;
            } else if (!parsePort(value, port)) {
                std::cerr << "[ERROR] puerto invalido: " << value << "\n";
                return 2;
            }
            continue;
        }
        std::cerr << "[ERROR] argumento desconocido: " << arg << "\n";
        usage(argv[0]);
        return 2;
    }

    struct sigaction action {};
    action.sa_handler = onSignal;
    sigemptyset(&action.sa_mask);
    action.sa_flags = 0;
    sigaction(SIGINT, &action, nullptr);

    sql::TCPClient client;
    std::string error;
    if (!client.connectTo(host, port, error)) {
        std::cerr << "[ERROR] " << error << "\n";
        return 1;
    }
    std::cout << "Conectado a " << host << ":" << port
              << ". Escribe una consulta terminada en ';'.\n";

    std::string pending;
    StdinReader reader;
    while (g_interrupted == 0) {
        std::cout << (pending.empty() ? "sql> " : "...> ") << std::flush;
        std::string line;
        if (!reader.readLine(line)) break;
        if (g_interrupted != 0) break;
        if (!line.empty() && line.back() == '\r') line.pop_back();

        pending += line;
        pending += '\n';

        while (true) {
            const std::size_t terminator = findTerminator(pending);
            if (terminator == std::string::npos) break;
            const std::string sql = pending.substr(0, terminator + 1);
            pending.erase(0, terminator + 1);
            if (!hasNonSpace(sql)) continue;
            if (!sendAndPrint(client, sql)) return 1;
        }
        if (!hasNonSpace(pending)) pending.clear();
    }

    if (g_interrupted == 0 && hasNonSpace(pending)) {
        std::cerr << "[AVISO] consulta incompleta sin ';', no se envio\n";
    }
    client.close();
    return 0;
}
