#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace sql {

struct SeedOptions {
    std::string data_dir = ".";
    std::size_t rows = 1000;
    std::size_t page_size = 4096;
    std::string schema_path;
    bool reset = false;
};

struct SeedTableReport {
    std::string table;
    std::size_t rows = 0;
    bool indexed = false;
    std::string key_column;
};

struct SeedResult {
    bool ok = false;
    std::string error;
    std::size_t rows_per_table = 0;
    std::vector<SeedTableReport> tables;
    std::string manifest_path;
};

// Puebla todas las tablas del catalogo (por defecto, el esquema de 3 tablas) y
// construye un B+ tree por cada tabla con PK. No imprime ni termina el proceso.
SeedResult seedDatabase(const SeedOptions& options);

}  // namespace sql
