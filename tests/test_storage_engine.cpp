#include "execution_engine/storage_engine.hpp"

#include "execution_engine/seeder.hpp"
#include "semantic_analyzer/catalog.hpp"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <string>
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
               ("eda_storage_test_" + std::to_string(stamp) + "_" + std::to_string(++counter));
        fs::create_directories(path);
    }

    ~TempDir() {
        std::error_code error;
        fs::remove_all(path, error);
    }
};

int keyOf(const Tuple& tuple) {
    return tuple.fieldCount() == 0 ? -1 : tuple.at(0).asInt();
}

}  // namespace

int main() {
    TempDir temp;
    const sql::Catalog catalog = sql::defaultSchema();
    const sql::Table* table = catalog.find("estudiantes");
    CHECK("tabla estudiantes en el catalogo", table != nullptr);
    if (!table) return 1;

    sql::SeedOptions options;
    options.data_dir = temp.path.string();
    options.rows = 10;
    options.page_size = 256;
    const sql::SeedResult seeded = sql::seedDatabase(options);
    CHECK("seeder prepara el heap y el indice", seeded.ok);

    sql::TableScanner scanner(*table, temp.path.string(), 256);
    std::string error;
    CHECK("scanner abre heap e indice", scanner.open(error));
    CHECK("scanner detecta indice valido", scanner.hasIndex());

    std::vector<Tuple> all;
    CHECK("scanAll lee las 10 filas", scanner.scanAll(all, error) && all.size() == 10);
    CHECK("scanAll no reporta error", error.empty());

    std::vector<Tuple> by_key;
    CHECK("scanByKey(3) devuelve una fila",
          scanner.scanByKey(3, by_key, error) && by_key.size() == 1 &&
          keyOf(by_key[0]) == 3);
    CHECK("scanByKey inexistente devuelve cero filas",
          scanner.scanByKey(999, by_key, error) && by_key.empty());

    {
        std::vector<Tuple> all_again;
        scanner.scanAll(all_again, error);
        bool same = all_again.size() == all.size();
        for (size_t i = 0; same && i < all.size(); ++i) {
            same = all_again[i].fieldCount() == all[i].fieldCount() &&
                   keyOf(all_again[i]) == keyOf(all[i]);
        }
        CHECK("scanAll es estable entre llamadas", same);
    }

    const fs::path index_path = temp.path / table->index_path;
    std::error_code ec;
    fs::remove(index_path, ec);
    CHECK("se elimino el archivo de indice", !fs::exists(index_path));

    CHECK("reabrir el mismo scanner descarta el indice eliminado",
          scanner.open(error) && !scanner.hasIndex());
    std::vector<Tuple> reopened;
    CHECK("scanner reabierto sigue leyendo el heap",
          scanner.scanAll(reopened, error) && reopened.size() == 10);
    CHECK("scanner reabierto ya no usa el indice",
          !scanner.scanByKey(3, reopened, error));

    sql::TableScanner no_index(*table, temp.path.string(), 256);
    CHECK("scanner sin indice abre el heap", no_index.open(error));
    CHECK("scanner sin indice degrada a scan", !no_index.hasIndex());
    std::vector<Tuple> fallback;
    CHECK("scanAll funciona sin indice", no_index.scanAll(fallback, error) &&
                                          fallback.size() == 10);
    CHECK("scanByKey falla sin indice", !no_index.scanByKey(3, fallback, error));

    {
        fs::path missing = temp.path / "data" / "inexistente.db";
        sql::Table fake;
        fake.name = "inexistente";
        fake.heap_path = "data/inexistente.db";
        fake.index_path = "index/inexistente.db";
        sql::TableScanner broken(fake, temp.path.string(), 256);
        CHECK("scanner falla si falta el heap", !broken.open(error));
    }

    std::cout << "Resumen: " << passed << " OK, " << failed << " FAIL\n";
    return failed == 0 ? 0 : 1;
}
