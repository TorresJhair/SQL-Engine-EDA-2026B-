#include "execution_engine/seeder.hpp"

#include "index/BTree.h"
#include "semantic_analyzer/catalog.hpp"
#include "storage/HeapFile.h"
#include "storage/PageManager.h"
#include "storage/Tuple.h"
#include "storage/Value.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace sql {

namespace {

namespace fs = std::filesystem;

constexpr int kFormatVersion = 1;

SeedResult failure(std::string message) {
    SeedResult result;
    result.ok = false;
    result.error = std::move(message);
    return result;
}

const char* statusName(Status status) {
    switch (status) {
        case Status::Ok:                 return "Ok";
        case Status::PageFull:           return "PageFull";
        case Status::TupleTooLarge:      return "TupleTooLarge";
        case Status::NotFound:           return "NotFound";
        case Status::Corrupt:            return "Corrupt";
        case Status::NodeOverflow:       return "NodeOverflow";
        case Status::PreconditionFailed: return "PreconditionFailed";
    }
    return "desconocido";
}

std::string lowerCopy(std::string text) {
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

bool endsWithId(const std::string& name) {
    const std::string lower = lowerCopy(name);
    return lower.size() >= 3 && lower.compare(lower.size() - 3, 3, "_id") == 0;
}

Value generatedValue(const Table& table, const Column& column, std::size_t row,
                     std::size_t rows) {
    if (column.ordinal == table.key_ordinal) {
        return Value(static_cast<int32_t>(row + 1));
    }

    const std::string name = lowerCopy(column.name);
    switch (column.type) {
        case DataType::Int:
            if (name == "edad") return Value(static_cast<int32_t>(18 + row % 30));
            if (name == "creditos") return Value(static_cast<int32_t>(1 + row % 6));
            if (endsWithId(name)) return Value(static_cast<int32_t>(row % rows + 1));
            return Value(static_cast<int32_t>(row % 1000 + 1));
        case DataType::Float: {
            const double base = name == "nota" ? 5.0 : 10.0;
            return Value(base + static_cast<double>(row % 1000) / 100.0);
        }
        case DataType::Varchar: {
            std::string prefix = "v";
            if (name == "nombre") {
                prefix = "Est";
            } else if (name == "titulo") {
                prefix = "Curso";
            } else if (!name.empty()) {
                prefix = name.substr(0, std::min<std::size_t>(name.size(), 6));
            }
            return Value(prefix + std::to_string(row + 1));
        }
        case DataType::Boolean:
            return Value(row % 2 == 0);
        case DataType::Unknown:
            break;
    }
    throw std::runtime_error("tipo desconocido en la columna '" + column.name + "'");
}

Tuple generatedTuple(const Table& table, std::size_t row, std::size_t rows) {
    Tuple tuple;
    for (const Column& column : table.columns) {
        tuple.append(generatedValue(table, column, row, rows));
    }
    return tuple;
}

std::string checkExisting(const fs::path& path, const char* label) {
    std::error_code error;
    if (!fs::exists(path, error)) {
        return error ? "no se pudo inspeccionar " + path.string() + ": " + error.message()
                     : std::string();
    }
    if (!fs::is_directory(path, error)) {
        return error ? "no se pudo inspeccionar " + path.string() + ": " + error.message()
                     : std::string(label) + " no es un directorio: " + path.string();
    }
    if (!fs::is_empty(path, error)) {
        return error ? "no se pudo inspeccionar " + path.string() + ": " + error.message()
                     : "ya hay datos en " + path.string() + "; use --reset para reconstruir";
    }
    return std::string();
}

bool seedTable(const Table& table, const fs::path& base, const SeedOptions& options,
               SeedTableReport& report, std::string& error) {
    const fs::path heap_path = base / table.heap_path;
    PageManager heap_pages;
    Status status = PageManager::open(heap_path.string(), options.page_size, heap_pages);
    if (status != Status::Ok) {
        error = "no se pudo abrir el heap de '" + table.name + "' (" +
                std::string(statusName(status)) + "): " + heap_path.string();
        return false;
    }

    HeapFile heap(heap_pages);
    std::vector<std::pair<int32_t, RowID>> index_entries;
    if (table.key_ordinal >= 0) index_entries.reserve(options.rows);

    for (std::size_t row = 0; row < options.rows; ++row) {
        const Tuple tuple = generatedTuple(table, row, options.rows);
        RowID rid{};
        status = heap.insert(tuple, rid);
        if (status != Status::Ok) {
            error = "no se pudo insertar en '" + table.name + "' fila " +
                    std::to_string(row + 1) + " (" + statusName(status) + ")";
            return false;
        }
        if (table.key_ordinal >= 0) {
            index_entries.emplace_back(static_cast<int32_t>(row + 1), rid);
        }
    }
    heap.flush();

    if (heap.recordCount() != options.rows) {
        error = "conteo inconsistente en '" + table.name + "': " +
                std::to_string(heap.recordCount()) + " != " + std::to_string(options.rows);
        return false;
    }

    report.table = table.name;
    report.rows = options.rows;
    report.indexed = table.key_ordinal >= 0;

    if (table.key_ordinal >= 0) {
        const Column* key = table.keyColumn();
        if (key == nullptr) {
            error = "la tabla '" + table.name + "' no tiene columna clave";
            return false;
        }
        report.key_column = key->name;

        const fs::path index_path = base / table.index_path;
        PageManager index_pages;
        status = PageManager::open(index_path.string(), options.page_size, index_pages);
        if (status != Status::Ok) {
            error = "no se pudo abrir el indice de '" + table.name + "' (" +
                    std::string(statusName(status)) + "): " + index_path.string();
            return false;
        }

        std::sort(index_entries.begin(), index_entries.end(),
                  [](const auto& a, const auto& b) { return a.first < b.first; });

        BTree tree;
        status = BTree::open(index_pages, tree);
        if (status != Status::Ok) {
            error = "no se pudo abrir el B+ tree de '" + table.name + "' (" +
                    std::string(statusName(status)) + ")";
            return false;
        }
        status = tree.bulkLoad(index_entries);
        if (status != Status::Ok) {
            error = "no se pudo cargar el indice de '" + table.name + "' (" +
                    std::string(statusName(status)) + ")";
            return false;
        }
        if (tree.size() != options.rows) {
            error = "indice inconsistente en '" + table.name + "': " +
                    std::to_string(tree.size()) + " != " + std::to_string(options.rows);
            return false;
        }

        const int32_t probe = 1;
        const std::vector<RowID> found = tree.search(probe);
        if (found.empty()) {
            error = "busqueda de control fallida en '" + table.name + "' para la clave 1";
            return false;
        }
        Tuple tuple;
        if (heap.get(found.front(), tuple) != Status::Ok ||
            static_cast<std::size_t>(table.key_ordinal) >= tuple.fieldCount() ||
            tuple.at(static_cast<std::size_t>(table.key_ordinal)).kind() != ValueKind::Int ||
            tuple.at(static_cast<std::size_t>(table.key_ordinal)).asInt() != probe) {
            error = "la busqueda de control no recupero la fila esperada en '" + table.name + "'";
            return false;
        }
        index_pages.flush();
    }

    return true;
}

}  // namespace

SeedResult seedDatabase(const SeedOptions& options) {
    try {
        if (options.rows == 0) return failure("--rows debe ser mayor que 0");
        if (options.rows > static_cast<std::size_t>(std::numeric_limits<int32_t>::max())) {
            return failure("--rows no cabe en un INT de 32 bits");
        }
        if (options.page_size < 64) {
            return failure("--page-size debe ser al menos 64");
        }

        Catalog catalog;
        try {
            catalog = options.schema_path.empty() ? defaultSchema() : loadCsv(options.schema_path);
        } catch (const std::exception& e) {
            return failure(std::string("no se pudo cargar el esquema: ") + e.what());
        }

        const std::vector<std::string> problems = catalog.validate();
        if (!problems.empty()) {
            return failure("catalogo inconsistente: " + problems.front());
        }
        const std::vector<const Table*> tables = catalog.tables();
        if (tables.empty()) return failure("el catalogo no tiene tablas");

        const fs::path base =
            options.data_dir.empty() ? fs::path(".") : fs::path(options.data_dir);
        const fs::path data_path = base / "data";
        const fs::path index_path = base / "index";

        std::error_code error;
        if (options.reset) {
            fs::remove_all(data_path, error);
            if (error) return failure("no se pudo borrar " + data_path.string() + ": " + error.message());
            fs::remove_all(index_path, error);
            if (error) return failure("no se pudo borrar " + index_path.string() + ": " + error.message());
        } else {
            const std::string data_problem = checkExisting(data_path, "data");
            if (!data_problem.empty()) return failure(data_problem);
            const std::string index_problem = checkExisting(index_path, "index");
            if (!index_problem.empty()) return failure(index_problem);
        }

        fs::create_directories(data_path, error);
        if (error) return failure("no se pudo crear " + data_path.string() + ": " + error.message());
        fs::create_directories(index_path, error);
        if (error) return failure("no se pudo crear " + index_path.string() + ": " + error.message());

        SeedResult result;
        result.ok = true;
        result.rows_per_table = options.rows;
        for (const Table* table : tables) {
            SeedTableReport report;
            std::string table_error;
            if (!seedTable(*table, base, options, report, table_error)) {
                return failure(std::move(table_error));
            }
            result.tables.push_back(std::move(report));
        }

        // El esquema queda junto a los datos: el servidor lo recarga al reiniciar.
        saveCsv(catalog, (base / "catalog.csv").string());

        const fs::path manifest_path = data_path / "manifest.txt";
        std::ofstream manifest(manifest_path, std::ios::trunc);
        if (!manifest) {
            return failure("no se pudo escribir " + manifest_path.string());
        }
        manifest << "format_version=" << kFormatVersion << "\n"
                 << "page_size=" << options.page_size << "\n"
                 << "rows=" << options.rows << "\n"
                 << "tables=" << result.tables.size() << "\n";
        for (const SeedTableReport& report : result.tables) {
            manifest << "table=" << report.table << " rows=" << report.rows << " key="
                     << (report.indexed ? report.key_column : std::string("-")) << "\n";
        }
        manifest.flush();
        if (!manifest) {
            return failure("no se pudo escribir " + manifest_path.string());
        }
        result.manifest_path = manifest_path.string();
        return result;
    } catch (const std::exception& e) {
        return failure(e.what());
    }
}

}  // namespace sql
