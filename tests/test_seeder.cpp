#include "execution_engine/seeder.hpp"

#include "index/BTree.h"
#include "semantic_analyzer/catalog.hpp"
#include "storage/HeapFile.h"
#include "storage/PageManager.h"
#include "storage/Tuple.h"

#include <cstdint>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

int passed = 0;
int failed = 0;

#define CHECK(name, condition) do { \
    if (condition) { ++passed; std::cout << "[OK]   " << name << '\n'; } \
    else { ++failed; std::cout << "[FAIL] " << name << " (linea " << __LINE__ << ")\n"; } \
} while (false)

struct TempDir {
    fs::path path;

    TempDir() {
        static int counter = 0;
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() /
               ("eda_seed_test_" + std::to_string(stamp) + "_" + std::to_string(++counter));
        fs::create_directories(path);
    }

    ~TempDir() {
        std::error_code error;
        fs::remove_all(path, error);
    }
};

std::string readFile(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input),
                       std::istreambuf_iterator<char>());
}

bool matchesType(sql::DataType type, ValueKind kind) {
    switch (type) {
        case sql::DataType::Int:     return kind == ValueKind::Int;
        case sql::DataType::Float:   return kind == ValueKind::Float;
        case sql::DataType::Varchar: return kind == ValueKind::VarChar;
        case sql::DataType::Boolean: return kind == ValueKind::Bool;
        case sql::DataType::Unknown: return false;
    }
    return false;
}

bool checkTable(const fs::path& base, const sql::Table& table, std::size_t rows,
                std::size_t page_size, std::string& why) {
    PageManager heap_pages;
    const fs::path heap_path = base / table.heap_path;
    if (PageManager::open(heap_path.string(), page_size, heap_pages) != Status::Ok) {
        why = "no se pudo abrir " + heap_path.string();
        return false;
    }

    HeapFile heap(heap_pages);
    if (heap.recordCount() != rows) {
        why = "recordCount " + std::to_string(heap.recordCount()) + " != " +
              std::to_string(rows);
        return false;
    }

    HeapFile::Scan scan = heap.scan();
    Tuple tuple;
    RowID rid{};
    std::size_t scanned = 0;
    std::vector<bool> keys(rows, false);
    while (scan.next(tuple, rid)) {
        ++scanned;
        if (tuple.fieldCount() != table.columns.size()) {
            why = "fieldCount inesperado";
            return false;
        }
        for (std::size_t i = 0; i < table.columns.size(); ++i) {
            if (!matchesType(table.columns[i].type, tuple.at(i).kind())) {
                why = "tipo inesperado en la columna " + table.columns[i].name;
                return false;
            }
        }
        if (table.key_ordinal >= 0) {
            const std::size_t key_index = static_cast<std::size_t>(table.key_ordinal);
            const int32_t key = tuple.at(key_index).asInt();
            if (key < 1 || static_cast<std::size_t>(key) > rows || keys[static_cast<std::size_t>(key - 1)]) {
                why = "clave duplicada o fuera de rango: " + std::to_string(key);
                return false;
            }
            keys[static_cast<std::size_t>(key - 1)] = true;
        }
    }
    if (scanned != rows) {
        why = "scan " + std::to_string(scanned) + " != " + std::to_string(rows);
        return false;
    }

    if (table.key_ordinal >= 0) {
        PageManager index_pages;
        const fs::path index_path = base / table.index_path;
        if (PageManager::open(index_path.string(), page_size, index_pages) != Status::Ok) {
            why = "no se pudo abrir " + index_path.string();
            return false;
        }
        BTree tree;
        if (BTree::open(index_pages, tree) != Status::Ok) {
            why = "BTree::open fallo";
            return false;
        }
        if (tree.size() != rows) {
            why = "BTree::size " + std::to_string(tree.size()) + " != " +
                  std::to_string(rows);
            return false;
        }
        const std::vector<RowID> found = tree.search(1);
        if (found.empty()) {
            why = "busqueda de la clave 1 vacia";
            return false;
        }
        Tuple row;
        if (heap.get(found.front(), row) != Status::Ok) {
            why = "RowID del indice no resuelve";
            return false;
        }
        const std::size_t key = static_cast<std::size_t>(table.key_ordinal);
        if (row.fieldCount() <= key || row.at(key).kind() != ValueKind::Int ||
            row.at(key).asInt() != 1) {
            why = "la clave recuperada no es 1";
            return false;
        }
    }
    return true;
}

bool checkCatalog(const fs::path& base, const sql::Catalog& catalog, std::size_t rows,
                  std::size_t page_size) {
    for (const sql::Table* table : catalog.tables()) {
        std::string why;
        if (!checkTable(base, *table, rows, page_size, why)) {
            std::cout << "    tabla " << table->name << ": " << why << '\n';
            return false;
        }
    }
    return true;
}

}  // namespace

int main() {
    using sql::SeedOptions;
    using sql::SeedResult;

    {
        TempDir dir;
        SeedOptions options;
        options.data_dir = dir.path.string();
        options.rows = 1000;
        options.page_size = 4096;

        const SeedResult result = sql::seedDatabase(options);
        CHECK("seed por defecto termina bien", result.ok);
        if (!result.ok) std::cout << "    " << result.error << '\n';
        CHECK("seed crea 3 tablas", result.tables.size() == 3);
        CHECK("seed reporta 1000 filas por tabla", result.rows_per_table == 1000);

        const fs::path manifest = dir.path / "data" / "manifest.txt";
        CHECK("manifest existe", fs::exists(manifest));
        const std::string text = readFile(manifest);
        CHECK("manifest registra page_size", text.find("page_size=4096") != std::string::npos);
        CHECK("manifest registra rows", text.find("rows=1000") != std::string::npos);
        CHECK("manifest registra las 3 tablas", text.find("table=estudiantes") != std::string::npos &&
              text.find("table=cursos") != std::string::npos &&
              text.find("table=matriculas") != std::string::npos);

        const sql::Catalog catalog = sql::defaultSchema();
        CHECK("heaps e indices validos", checkCatalog(dir.path, catalog, 1000, 4096));

        const SeedResult again = sql::seedDatabase(options);
        CHECK("sin --reset no duplica", !again.ok);
        CHECK("sin --reset explica el reset", again.error.find("--reset") != std::string::npos);
        CHECK("sin --reset conserva los datos", checkCatalog(dir.path, catalog, 1000, 4096));

        options.rows = 30;
        options.page_size = 256;
        options.reset = true;
        const SeedResult reset = sql::seedDatabase(options);
        CHECK("--reset reconstruye", reset.ok);
        CHECK("--reset usa el nuevo tamano", checkCatalog(dir.path, catalog, 30, 256));
    }

    {
        TempDir first;
        TempDir second;
        SeedOptions options;
        options.rows = 20;
        options.page_size = 256;

        options.data_dir = first.path.string();
        const SeedResult a = sql::seedDatabase(options);
        options.data_dir = second.path.string();
        const SeedResult b = sql::seedDatabase(options);
        CHECK("dos poblados deterministicos terminan bien", a.ok && b.ok);

        const sql::Catalog catalog = sql::defaultSchema();
        for (const sql::Table* table : catalog.tables()) {
            const std::string label = "tabla " + table->name + " identica entre corridas";
            CHECK(label, readFile(first.path / table->heap_path) ==
                             readFile(second.path / table->heap_path));
            CHECK("indice " + table->name + " identico entre corridas",
                  readFile(first.path / table->index_path) ==
                      readFile(second.path / table->index_path));
        }
    }

    {
        TempDir dir;
        const fs::path schema = dir.path / "schema.csv";
        {
            std::ofstream out(schema);
            out << "t,id,INT,pk\n"
                   "t,valor,FLOAT\n"
                   "t,activo,BOOLEAN\n"
                   "u,id,INT,pk\n"
                   "u,ref,INT\n";
        }

        SeedOptions options;
        options.data_dir = (dir.path / "db").string();
        options.schema_path = schema.string();
        options.rows = 10;
        options.page_size = 256;
        const SeedResult result = sql::seedDatabase(options);
        CHECK("--schema personalizado termina bien", result.ok);
        CHECK("--schema crea 2 tablas", result.tables.size() == 2);

        const sql::Catalog catalog = sql::loadCsv(schema.string());
        CHECK("--schema respeta el catalogo", checkCatalog(dir.path / "db", catalog, 10, 256));
    }

    std::cout << "\nResumen: " << passed << " OK, " << failed << " FAIL\n";
    return failed == 0 ? 0 : 1;
}
