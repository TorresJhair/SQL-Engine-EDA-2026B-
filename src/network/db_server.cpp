#include "execution_engine/storage_engine.hpp"
#include "network/query_service.hpp"
#include "network/tcp_server.hpp"
#include "semantic_analyzer/catalog.hpp"

#include <atomic>
#include <charconv>
#include <cstdint>
#include <chrono>
#include <csignal>
#include <cstring>
#include <exception>
#include <filesystem>
#include <iostream>
#include <poll.h>
#include <string>
#include <thread>
#include <unistd.h>

namespace {

volatile std::sig_atomic_t g_signal_write_fd = -1;

void onSignal(int) {
    const char byte = 1;
    const int fd = g_signal_write_fd;
    if (fd >= 0) {
        const ssize_t ignored = ::write(fd, &byte, 1);
        (void)ignored;
    }
}

void usage(const char* program) {
    std::cout << "uso: " << program
              << " [--port <n>] [--data-dir <dir>] [--page-size <n>] [--schema <csv>]\n"
                 "  --port       puerto TCP (default: 5432; 0 = efimero)\n"
                 "  --data-dir   directorio base de data/ e index/ (default: .)\n"
                 "  --page-size  tamano de pagina en bytes (default: 4096)\n"
                 "  --schema     catalogo CSV si la base no tiene catalog.csv (default: 3 tablas)\n";
}

bool parseSize(const char* text, std::size_t& out) {
    if (text == nullptr || *text == '\0') return false;
    unsigned long long value = 0;
    const char* end = text + std::strlen(text);
    const std::from_chars_result parsed = std::from_chars(text, end, value);
    if (parsed.ec != std::errc() || parsed.ptr != end) return false;
    out = static_cast<std::size_t>(value);
    return true;
}

bool parsePort(const char* text, std::uint16_t& out) {
    std::size_t value = 0;
    if (!parseSize(text, value) || value > 65535) return false;
    out = static_cast<std::uint16_t>(value);
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    std::uint16_t port = 5432;
    std::string data_dir = ".";
    std::size_t page_size = 4096;
    std::string schema_path;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            usage(argv[0]);
            return 0;
        }
        if (arg == "--port" || arg == "--data-dir" || arg == "--page-size" ||
            arg == "--schema") {
            if (i + 1 >= argc) {
                std::cerr << "[ERROR] falta el valor de " << arg << "\n";
                usage(argv[0]);
                return 2;
            }
            const char* value = argv[++i];
            if (arg == "--port") {
                if (!parsePort(value, port)) {
                    std::cerr << "[ERROR] puerto invalido: " << value << "\n";
                    return 2;
                }
            } else if (arg == "--data-dir") {
                data_dir = value;
            } else if (arg == "--schema") {
                schema_path = value;
            } else {
                if (!parseSize(value, page_size) || page_size == 0) {
                    std::cerr << "[ERROR] page-size invalido: " << value << "\n";
                    return 2;
                }
            }
            continue;
        }
        std::cerr << "[ERROR] argumento desconocido: " << arg << "\n";
        usage(argv[0]);
        return 2;
    }

    // El catalogo persistido en la base manda: es el que refleja las tablas creadas.
    // Si todavia no existe (base sembrada antes de esta version), se arma desde
    // --schema o el esquema por defecto y se guarda.
    const std::string catalog_path =
        (std::filesystem::path(data_dir) / "catalog.csv").string();
    sql::Catalog catalog;
    try {
        if (std::filesystem::exists(catalog_path)) {
            if (!schema_path.empty()) {
                std::cout << "[AVISO] se usa " << catalog_path << "; --schema se ignora\n";
            }
            catalog = sql::loadCsv(catalog_path);
        } else {
            catalog = schema_path.empty() ? sql::defaultSchema() : sql::loadCsv(schema_path);
            sql::saveCsv(catalog, catalog_path);
        }
    } catch (const std::exception& e) {
        std::cerr << "[ERROR] no se pudo cargar el catalogo: " << e.what() << "\n";
        return 1;
    }

    // Preflight: toda tabla necesita su heap; un indice ausente/invalido solo degrada a
    // scan, pero no impide arrancar. No se crea ningun archivo (TableScanner comprueba
    // la existencia antes de PageManager::open).
    for (const sql::Table* table : catalog.tables()) {
        sql::TableScanner scanner(*table, data_dir, page_size);
        std::string error;
        if (!scanner.open(error)) {
            std::cerr << "[ERROR] preflight de la tabla '" << table->name << "': " << error
                      << "\n";
            std::cerr << "        ejecuta db_seed --data-dir " << data_dir << " primero\n";
            return 1;
        }
        std::cout << "preflight " << table->name << ": heap ok";
        if (scanner.hasIndex()) {
            std::cout << ", indice ok\n";
        } else {
            std::cout << ", sin indice (se usara full scan)\n";
        }
    }

    const sql::QueryOptions query_options{data_dir, page_size, true, false};
    sql::DatabaseManager databases(data_dir, catalog);
    auto handler = [&databases, query_options](const std::string& sql, std::string& session_db) {
        return sql::executeStatement(sql, databases, query_options, session_db);
    };

    sql::TCPServer server(port, handler);
    std::string error;
    if (!server.start(error)) {
        std::cerr << "[ERROR] no se pudo iniciar el servidor: " << error << "\n";
        return 1;
    }

    std::cout << "db_server escuchando en 0.0.0.0:" << server.boundPort()
              << " (data-dir=" << data_dir << ", page-size=" << page_size << ")\n";
    std::cout << "Ctrl+C para detener\n" << std::flush;

    // Un hilo espera la senal por un pipe: el handler solo hace write(), que es
    // async-signal-safe, y el hilo llama a stop() sin tocar estructuras compartidas desde
    // el contexto de senal.
    int signal_pipe[2] = {-1, -1};
    if (::pipe(signal_pipe) == 0) {
        g_signal_write_fd = signal_pipe[1];
        struct sigaction action {};
        action.sa_handler = onSignal;
        sigemptyset(&action.sa_mask);
        action.sa_flags = 0;
        sigaction(SIGINT, &action, nullptr);
        sigaction(SIGTERM, &action, nullptr);
    } else {
        std::cerr << "[AVISO] no se pudo instalar el manejador de Ctrl+C\n";
    }

    std::atomic<bool> done{false};
    std::thread watcher;
    if (signal_pipe[0] >= 0) {
        watcher = std::thread([&server, &done, fd = signal_pipe[0]]() {
            pollfd descriptor{};
            descriptor.fd = fd;
            descriptor.events = POLLIN;
            while (!done.load()) {
                const int ready = ::poll(&descriptor, 1, 100);
                if (ready > 0 && (descriptor.revents & POLLIN) != 0) {
                    char byte = 0;
                    const ssize_t ignored = ::read(fd, &byte, 1);
                    (void)ignored;
                    server.stop();
                    return;
                }
            }
        });
    }

    server.serve();

    done.store(true);
    if (signal_pipe[1] >= 0) {
        const char byte = 1;
        const ssize_t ignored = ::write(signal_pipe[1], &byte, 1);
        (void)ignored;
    }
    if (watcher.joinable()) watcher.join();
    g_signal_write_fd = -1;
    if (signal_pipe[0] >= 0) ::close(signal_pipe[0]);
    if (signal_pipe[1] >= 0) ::close(signal_pipe[1]);

    std::cout << "db_server detenido\n";
    return 0;
}
