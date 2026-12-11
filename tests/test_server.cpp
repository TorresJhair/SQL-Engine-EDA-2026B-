#include "TreeInvariants.h"
#include "execution_engine/seeder.hpp"
#include "index/BTree.h"
#include "storage/HeapFile.h"
#include "network/query_service.hpp"
#include "network/tcp_client.hpp"
#include "network/tcp_server.hpp"
#include "semantic_analyzer/catalog.hpp"

#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {
int passed = 0;
int failed = 0;

#define CHECK(name, condition) do { \
    if (condition) { ++passed; std::cout << "[OK]   " << name << '\n'; } \
    else { ++failed; std::cout << "[FAIL] " << name << " (linea " << __LINE__ << ")\n"; } \
} while (false)

namespace fs = std::filesystem;

struct TempDir {
    fs::path path;

    TempDir() {
        static int counter = 0;
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() /
               ("eda_server_test_" + std::to_string(stamp) + "_" + std::to_string(++counter));
        fs::create_directories(path);
    }

    ~TempDir() {
        std::error_code error;
        fs::remove_all(path, error);
    }
};

std::string tablePart(const std::string& payload) {
    const std::size_t line = payload.find('\n');
    return line == std::string::npos ? std::string() : payload.substr(line + 1);
}

bool hasSummary(const std::string& payload) {
    return payload.find("filas=") == 0 &&
           payload.find(" tiempo_ms=") != std::string::npos;
}

std::string rowsPrefix(const std::string& payload) {
    const std::size_t time = payload.find(" tiempo_ms=");
    return time == std::string::npos ? std::string() : payload.substr(0, time);
}

bool roundTrip(sql::TCPClient& client, const std::string& sql, sql::Response& response,
               std::string& error) {
    return client.roundTrip(sql, response, error);
}

bool abruptClose(std::uint16_t port) {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    if (::inet_pton(AF_INET, "127.0.0.1", &address.sin_addr) != 1 ||
        ::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        ::close(fd);
        return false;
    }
    linger reset{};
    reset.l_onoff = 1;
    reset.l_linger = 0;
    ::setsockopt(fd, SOL_SOCKET, SO_LINGER, &reset, sizeof(reset));
    ::close(fd);
    return true;
}

}  // namespace

int main() {
    TempDir temp;
    const sql::Catalog catalog = sql::defaultSchema();

    sql::SeedOptions seed;
    seed.data_dir = temp.path.string();
    seed.rows = 30;
    seed.page_size = 256;
    const sql::SeedResult seeded = sql::seedDatabase(seed);
    CHECK("se pueblan 30 filas por tabla", seeded.ok);

    sql::QueryOptions options;
    options.data_dir = temp.path.string();
    options.page_size = 256;

    sql::DatabaseManager databases(temp.path.string(), catalog);
    {
        std::string open_error;
        sql::Database* root = databases.open("", open_error);
        CHECK("DatabaseManager abre la base raiz", root != nullptr && root->catalog.size() == 3);
        CHECK("DatabaseManager rechaza una base inexistente",
              databases.open("noexiste", open_error) == nullptr && !open_error.empty());
        CHECK("el lock de tabla es uno por tabla, sin distinguir mayusculas",
              root && &root->tableLock("Cursos") == &root->tableLock("cursos") &&
              &root->tableLock("cursos") != &root->tableLock("estudiantes"));
    }
    {
        // Lock justo: con un lector adentro y un escritor esperando, un lector nuevo NO
        // se adelanta al escritor.
        sql::TableLock lock;
        std::atomic<int> order{0};
        std::atomic<int> writer_at{0};
        std::atomic<int> late_reader_at{0};
        std::atomic<bool> writer_waiting{false};
        auto first = std::make_unique<sql::TableLock::ReadGuard>(lock);
        std::thread writer([&]() {
            writer_waiting.store(true);
            sql::TableLock::WriteGuard w(lock);
            writer_at.store(++order);
        });
        while (!writer_waiting.load()) std::this_thread::yield();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));  // el escritor ya espera
        std::thread late_reader([&]() {
            sql::TableLock::ReadGuard r(lock);
            late_reader_at.store(++order);
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        const bool nobody_entered = order.load() == 0;
        first.reset();  // sale el primer lector
        writer.join();
        late_reader.join();
        CHECK("lock justo: el lector nuevo espera detras del escritor",
              nobody_entered && writer_at.load() == 1 && late_reader_at.load() == 2);
    }
    auto handler = [&databases, options](const std::string& sql, std::string& session_db) {
        return sql::executeStatement(sql, databases, options, session_db);
    };
    auto reference = [&catalog, options](const std::string& sql) {
        return sql::executeQuery(sql, catalog, options);
    };

    sql::TCPServer server(0, handler);
    std::string error;
    CHECK("el servidor inicia en puerto efimero", server.start(error));
    CHECK("el puerto asignado es valido", server.boundPort() != 0);

    std::thread serving([&server]() { server.serve(); });
    const std::uint16_t port = server.boundPort();

    const std::vector<std::string> queries = {
        "SELECT * FROM estudiantes WHERE id = 7;",
        "SELECT id, nombre FROM estudiantes WHERE activo;",
        "SELECT titulo FROM cursos WHERE id = 3;",
        "SELECT id FROM matriculas WHERE id = 5;",
        "SELECT id FROM estudiantes WHERE id = 999;",
    };
    std::vector<sql::Response> expected;
    expected.reserve(queries.size());
    for (const std::string& query : queries) expected.push_back(reference(query));

    const std::string second_query = "SELECT id FROM cursos WHERE id = 1;";
    const sql::Response second_expected = reference(second_query);

    std::atomic<int> ready{0};
    std::atomic<bool> go{false};
    std::atomic<int> errors{0};
    std::vector<std::thread> clients;
    for (std::size_t i = 0; i < queries.size(); ++i) {
        clients.emplace_back([&, i]() {
            sql::TCPClient client;
            std::string connect_error;
            const bool connected = client.connectTo("127.0.0.1", port, connect_error);
            ready.fetch_add(1);
            while (!go.load()) std::this_thread::yield();
            if (!connected) {
                errors.fetch_add(1);
                return;
            }

            sql::Response response;
            std::string io_error;
            if (!roundTrip(client, queries[i], response, io_error) ||
                response.status != expected[i].status ||
                rowsPrefix(response.payload) != rowsPrefix(expected[i].payload) ||
                !hasSummary(response.payload) ||
                tablePart(response.payload) != tablePart(expected[i].payload)) {
                errors.fetch_add(1);
                return;
            }

            sql::Response second;
            if (!roundTrip(client, second_query, second, io_error) ||
                second.status != second_expected.status ||
                rowsPrefix(second.payload) != rowsPrefix(second_expected.payload) ||
                !hasSummary(second.payload) ||
                tablePart(second.payload) != tablePart(second_expected.payload)) {
                errors.fetch_add(1);
            }
        });
    }
    std::thread chaos([&]() {
        sql::TCPClient client;
        std::string chaos_error;
        const bool connected = client.connectTo("127.0.0.1", port, chaos_error);
        while (!go.load()) std::this_thread::yield();
        if (!connected) {
            errors.fetch_add(1);
            return;
        }

        sql::Response response;
        if (!roundTrip(client, "SELECT @ FROM estudiantes;", response, chaos_error) ||
            response.status != sql::WireStatus::Lexical) {
            errors.fetch_add(1);
            return;
        }
        if (!roundTrip(client, "SELECT id FROM estudiantes WHERE id = 1;", response,
                       chaos_error) ||
            response.status != sql::WireStatus::Ok ||
            rowsPrefix(response.payload) != "filas=1" || !hasSummary(response.payload)) {
            errors.fetch_add(1);
            return;
        }
        if (!roundTrip(client, "SELECT FROM estudiantes;", response, chaos_error) ||
            response.status != sql::WireStatus::Syntactic) {
            errors.fetch_add(1);
            return;
        }
        if (!roundTrip(client, "SELECT id FROM estudiantes WHERE id = 2;", response,
                       chaos_error) ||
            response.status != sql::WireStatus::Ok ||
            rowsPrefix(response.payload) != "filas=1" || !hasSummary(response.payload)) {
            errors.fetch_add(1);
            return;
        }
        if (!roundTrip(client, "SELECT nope FROM estudiantes;", response, chaos_error) ||
            response.status != sql::WireStatus::Semantic) {
            errors.fetch_add(1);
            return;
        }
        if (!roundTrip(client, "SELECT id FROM estudiantes WHERE id = 3;", response,
                       chaos_error) ||
            response.status != sql::WireStatus::Ok ||
            rowsPrefix(response.payload) != "filas=1" || !hasSummary(response.payload)) {
            errors.fetch_add(1);
        }
    });
    while (ready.load() < static_cast<int>(queries.size())) std::this_thread::yield();
    go.store(true);
    for (std::thread& client : clients) client.join();
    chaos.join();
    CHECK("5 clientes concurrentes con errores intercalados reciben su resultado",
          errors.load() == 0);

    {
        sql::TCPClient client;
        std::string connect_error;
        CHECK("conexion para errores", client.connectTo("127.0.0.1", port, connect_error));

        sql::Response lexical;
        CHECK("error lexico responde 1",
              roundTrip(client, "SELECT @ FROM estudiantes;", lexical, error) &&
                  lexical.status == sql::WireStatus::Lexical &&
                  lexical.payload.find("linea 1") != std::string::npos);

        sql::Response syntactic;
        CHECK("error sintactico responde 2",
              roundTrip(client, "SELECT FROM estudiantes;", syntactic, error) &&
                  syntactic.status == sql::WireStatus::Syntactic);

        sql::Response semantic;
        CHECK("error semantico responde 3",
              roundTrip(client, "SELECT nope FROM estudiantes;", semantic, error) &&
                  semantic.status == sql::WireStatus::Semantic);

        sql::Response valid;
        CHECK("la misma conexion sigue viva tras errores",
              roundTrip(client, "SELECT id FROM estudiantes WHERE id = 1;", valid, error) &&
                  valid.status == sql::WireStatus::Ok &&
                  valid.payload.find("filas=1 ") == 0);
    }

    {
        sql::TCPClient client;
        std::string connect_error;
        sql::Response zero;
        CHECK("consulta de cero filas responde OK",
              client.connectTo("127.0.0.1", port, connect_error) &&
                  roundTrip(client, "SELECT id FROM estudiantes WHERE id = 999;", zero,
                            error) &&
                  zero.status == sql::WireStatus::Ok &&
                  rowsPrefix(zero.payload) == "filas=0" && hasSummary(zero.payload));
    }

    CHECK("una desconexion abrupta no tumba el servidor", abruptClose(port));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    {
        sql::TCPClient client;
        std::string connect_error;
        sql::Response response;
        CHECK("el servidor sigue atendiendo tras la desconexion",
              client.connectTo("127.0.0.1", port, connect_error) &&
                  roundTrip(client, "SELECT id FROM estudiantes WHERE id = 2;", response, error) &&
                  response.status == sql::WireStatus::Ok &&
                  rowsPrefix(response.payload) == "filas=1" && hasSummary(response.payload));
    }

    // Los workers de clientes ya desconectados deben unirse sin esperar al apagado.
    for (int i = 0; i < 50 && server.workerCount() != 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    CHECK("los hilos de clientes desconectados se liberan", server.workerCount() == 0);

    sql::TCPClient idle;
    std::string idle_error;
    CHECK("conexion ociosa antes de apagar", idle.connectTo("127.0.0.1", port, idle_error));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    server.stop();
    if (serving.joinable()) serving.join();
    idle.close();

    // --- Escrituras concurrentes sobre la misma tabla ---
    {
        TempDir writes;
        sql::SeedOptions small = seed;
        small.data_dir = writes.path.string();
        small.rows = 10;
        CHECK("base para escrituras concurrentes", sql::seedDatabase(small).ok);
        sql::DatabaseManager shared(writes.path.string(), catalog);

        constexpr int kWriters = 4;
        constexpr int kPerWriter = 200;
        std::atomic<int> write_errors{0};
        std::atomic<bool> writing{true};
        std::vector<std::thread> workers;
        for (int w = 0; w < kWriters; ++w) {
            workers.emplace_back([&, w]() {
                std::string db;
                for (int i = 0; i < kPerWriter; ++i) {
                    const int id = 1000 + w * kPerWriter + i;
                    const sql::Response r = sql::executeStatement(
                        "INSERT INTO cursos VALUES (" + std::to_string(id) + ", 'C', 3);",
                        shared, options, db);
                    if (r.status != sql::WireStatus::Ok) write_errors.fetch_add(1);
                }
            });
        }
        std::thread reader([&]() {
            std::string db;
            while (writing.load()) {
                const sql::Response r =
                    sql::executeStatement("SELECT id FROM cursos;", shared, options, db);
                if (r.status != sql::WireStatus::Ok) write_errors.fetch_add(1);
            }
        });
        for (std::thread& t : workers) t.join();
        writing.store(false);
        reader.join();
        CHECK("4 escritores x 200 INSERT y un lector sin errores", write_errors.load() == 0);

        const fs::path base = writes.path;
        PageManager heap_pages;
        PageManager index_pages;
        BTree tree;
        const bool opened =
            PageManager::open((base / "data/cursos.db").string(), 256, heap_pages) == Status::Ok &&
            PageManager::open((base / "index/cursos.db").string(), 256, index_pages) == Status::Ok &&
            BTree::open(index_pages, tree) == Status::Ok;
        const std::size_t expected_rows = 10 + kWriters * kPerWriter;
        CHECK("heap e indice quedan con las 810 filas",
              opened && HeapFile(heap_pages).recordCount() == expected_rows &&
              tree.size() == expected_rows);
        std::string db;
        const sql::Response last =
            sql::executeStatement("SELECT id FROM cursos WHERE id = 1799;", shared, options, db);
        CHECK("la ultima fila insertada se lee por indice",
              last.status == sql::WireStatus::Ok && rowsPrefix(last.payload) == "filas=1");
    }

    // --- Concurrencia mixta: INSERT + DELETE (por PK y por scan) + SELECT a la vez ---
    {
        TempDir mixed;
        sql::SeedOptions base_seed = seed;
        base_seed.data_dir = mixed.path.string();
        base_seed.rows = 1000;
        CHECK("base para concurrencia mixta", sql::seedDatabase(base_seed).ok);
        sql::DatabaseManager shared(mixed.path.string(), catalog);

        std::atomic<int> failures{0};
        std::atomic<bool> running{true};
        auto ok = [&](const std::string& sql) {
            std::string db;
            const sql::Response r = sql::executeStatement(sql, shared, options, db);
            if (r.status != sql::WireStatus::Ok) failures.fetch_add(1);
        };
        std::vector<std::thread> workers;
        for (int w = 0; w < 2; ++w) {  // 2 escritores: 150 claves nuevas cada uno
            workers.emplace_back([&, w]() {
                for (int i = 0; i < 150; ++i) {
                    ok("INSERT INTO cursos VALUES (" + std::to_string(5000 + w * 150 + i) +
                       ", 'N', 4);");
                }
            });
        }
        for (int w = 0; w < 2; ++w) {  // 2 borradores por PK: ids 1-250 y 251-500
            workers.emplace_back([&, w]() {
                for (int id = 1 + w * 250; id <= (w + 1) * 250; ++id) {
                    ok("DELETE FROM cursos WHERE id = " + std::to_string(id) + ";");
                }
            });
        }
        workers.emplace_back([&]() {  // borrado por full scan, cruzado con los de PK
            for (int i = 0; i < 3; ++i) ok("DELETE FROM cursos WHERE creditos = 3;");
        });
        std::vector<std::thread> readers;
        for (int r = 0; r < 2; ++r) {
            readers.emplace_back([&, r]() {
                int k = 0;
                while (running.load()) {
                    ok(r == 0 ? "SELECT * FROM cursos WHERE id = " + std::to_string(++k % 1000 + 1) + ";"
                              : std::string("SELECT id FROM cursos WHERE creditos > 1;"));
                }
            });
        }
        for (std::thread& t : workers) t.join();
        running.store(false);
        for (std::thread& t : readers) t.join();
        CHECK("INSERT, DELETE y SELECT concurrentes sin errores", failures.load() == 0);

        // Esperado: 1000 sembradas - ids 1..500 - las de 501..1000 con creditos 3 + 300 nuevas.
        // El seeder pone creditos = 1 + (id-1) % 6, asi que creditos 3 <=> (id-1) % 6 == 2.
        std::size_t expected = 300;
        for (int id = 501; id <= 1000; ++id) {
            if ((id - 1) % 6 != 2) ++expected;
        }
        PageManager heap_pages;
        PageManager index_pages;
        BTree tree;
        const fs::path base = mixed.path;
        const bool opened =
            PageManager::open((base / "data/cursos.db").string(), 256, heap_pages) == Status::Ok &&
            PageManager::open((base / "index/cursos.db").string(), 256, index_pages) == Status::Ok &&
            BTree::open(index_pages, tree) == Status::Ok;
        std::string db;
        const sql::Response all = sql::executeStatement("SELECT id FROM cursos;", shared, options, db);
        CHECK("heap, indice y SELECT coinciden con el conteo esperado",
              opened && HeapFile(heap_pages).recordCount() == expected &&
              tree.size() == expected &&
              rowsPrefix(all.payload) == "filas=" + std::to_string(expected));
        CHECK("el indice sigue cumpliendo sus invariantes (borrado perezoso)",
              opened && checkInvariants(tree, true).ok);
        bool consistent = true;  // cada clave del indice resuelve a su fila del heap
        for (int id : {501, 503, 999, 1000, 5000, 5299}) {
            const sql::Response r = sql::executeStatement(
                "SELECT id FROM cursos WHERE id = " + std::to_string(id) + ";", shared, options, db);
            const bool should_exist = id >= 5000 || (id - 1) % 6 != 2;
            consistent = consistent && r.status == sql::WireStatus::Ok &&
                         rowsPrefix(r.payload) == (should_exist ? "filas=1" : "filas=0");
        }
        CHECK("busquedas por indice consistentes tras la carga mixta", consistent);
    }

    // --- CREATE DATABASE / USE / CREATE TABLE, y persistencia tras reiniciar ---
    {
        TempDir root;
        auto exec = [&](sql::DatabaseManager& m, const std::string& sql, std::string& db) {
            return sql::executeStatement(sql, m, options, db);
        };
        {
            sql::DatabaseManager manager(root.path.string(), sql::Catalog{});
            std::string db;
            CHECK("CREATE DATABASE", exec(manager, "CREATE DATABASE escuela;", db).status ==
                                         sql::WireStatus::Ok);
            CHECK("CREATE DATABASE repetida falla",
                  exec(manager, "CREATE DATABASE escuela;", db).status == sql::WireStatus::Execution);
            CHECK("USE de base inexistente falla y no cambia la sesion",
                  exec(manager, "USE nada;", db).status == sql::WireStatus::Execution && db.empty());
            CHECK("USE cambia la base de la sesion",
                  exec(manager, "USE escuela;", db).status == sql::WireStatus::Ok && db == "escuela");
            CHECK("CREATE TABLE con PK",
                  exec(manager, "CREATE TABLE alumnos (id INT PRIMARY KEY, nombre VARCHAR, nota FLOAT);",
                       db).status == sql::WireStatus::Ok);
            CHECK("el indice nace con la hoja raiz vacia",
                  fs::exists(root.path / "escuela/index/alumnos.db") &&
                  fs::exists(root.path / "escuela/data/alumnos.db"));
            CHECK("CREATE TABLE repetida es error semantico",
                  exec(manager, "CREATE TABLE alumnos (id INT);", db).status ==
                      sql::WireStatus::Semantic);
            CHECK("CREATE TABLE sin PK",
                  exec(manager, "CREATE TABLE notas (alumno INT, valor FLOAT);", db).status ==
                      sql::WireStatus::Ok);
            CHECK("INSERT en tabla nueva", exec(manager, "INSERT INTO alumnos VALUES (1, 'Ana', 17.5);",
                                                db).status == sql::WireStatus::Ok);
            CHECK("INSERT en tabla sin PK", exec(manager, "INSERT INTO notas VALUES (1, 18);",
                                                 db).status == sql::WireStatus::Ok);
            std::string root_db;
            CHECK("la base raiz no ve las tablas de escuela",
                  exec(manager, "SELECT * FROM alumnos;", root_db).status == sql::WireStatus::Semantic);
        }
        // Un DatabaseManager nuevo equivale a reiniciar el servidor.
        sql::DatabaseManager restarted(root.path.string(), sql::Catalog{});
        std::string db;
        exec(restarted, "USE escuela;", db);
        const sql::Response row = exec(restarted, "SELECT nombre FROM alumnos WHERE id = 1;", db);
        CHECK("tras reiniciar, la tabla y la fila siguen",
              row.status == sql::WireStatus::Ok && rowsPrefix(row.payload) == "filas=1" &&
              row.payload.find("Ana") != std::string::npos);
        const sql::Response notes = exec(restarted, "SELECT * FROM notas;", db);
        CHECK("tras reiniciar, la tabla sin PK tambien",
              notes.status == sql::WireStatus::Ok && rowsPrefix(notes.payload) == "filas=1");
    }

    std::cout << "Resumen: " << passed << " OK, " << failed << " FAIL\n";
    return failed == 0 ? 0 : 1;
}
