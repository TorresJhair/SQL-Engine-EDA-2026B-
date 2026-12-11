#include "execution_engine/database_manager.hpp"

#include "index/BTree.h"
#include "storage/PageManager.h"

#include <cctype>
#include <exception>
#include <filesystem>
#include <utility>

namespace sql {
namespace {

std::string lower(std::string text) {
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

}  // namespace

std::shared_mutex& Database::tableMutex(const std::string& table) {
    std::lock_guard<std::mutex> lock(table_mutexes_guard_);
    std::unique_ptr<std::shared_mutex>& slot = table_mutexes_[lower(table)];
    if (!slot) slot = std::make_unique<std::shared_mutex>();
    return *slot;
}

bool Database::createTable(const CreateTableStmt& stmt, std::size_t page_size,
                           std::string& error) {
    if (catalog.find(stmt.table)) {
        error = "la tabla '" + stmt.table + "' ya existe";
        return false;
    }
    Catalog updated = catalog;
    for (const ColumnDef& def : stmt.columns) {
        updated.addColumn(stmt.table, def.name, def.type, def.pk);
    }
    const Table* table = updated.find(stmt.table);
    const std::vector<std::string> problems = updated.validate();
    if (table == nullptr || !problems.empty()) {
        error = problems.empty() ? "no se pudo registrar la tabla" : problems.front();
        return false;
    }

    namespace fs = std::filesystem;
    const fs::path base(dir);
    const fs::path heap_path = base / table->heap_path;
    const fs::path index_path = base / table->index_path;
    std::error_code ec;
    // Un archivo viejo con el mismo nombre traeria filas ajenas a la tabla nueva.
    if (fs::exists(heap_path, ec) || (table->key_ordinal >= 0 && fs::exists(index_path, ec))) {
        error = "ya hay archivos de datos para la tabla '" + stmt.table + "'";
        return false;
    }
    fs::create_directories(heap_path.parent_path(), ec);
    fs::create_directories(index_path.parent_path(), ec);

    try {
        PageManager heap_pages;
        if (PageManager::open(heap_path.string(), page_size, heap_pages) != Status::Ok) {
            error = "no se pudo crear el heap " + heap_path.string();
            return false;
        }
        if (table->key_ordinal >= 0) {
            PageManager index_pages;
            BTree tree;
            if (PageManager::open(index_path.string(), page_size, index_pages) != Status::Ok ||
                BTree::open(index_pages, tree) != Status::Ok) {
                error = "no se pudo crear el indice " + index_path.string();
                return false;
            }
        }
        saveCsv(updated, (base / "catalog.csv").string());
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
    catalog = std::move(updated);
    return true;
}

DatabaseManager::DatabaseManager(std::string root, Catalog root_catalog)
    : root_(root.empty() ? std::string(".") : std::move(root)) {
    auto db = std::make_unique<Database>();
    db->dir = root_;
    db->catalog = std::move(root_catalog);
    databases_.emplace("", std::move(db));
}

Database* DatabaseManager::open(const std::string& name, std::string& error) {
    const std::string key = lower(name);
    std::lock_guard<std::mutex> lock(databases_guard_);
    const auto it = databases_.find(key);
    if (it != databases_.end()) return it->second.get();

    const std::filesystem::path dir = std::filesystem::path(root_) / key;
    const std::filesystem::path catalog_path = dir / "catalog.csv";
    std::error_code ec;
    if (!std::filesystem::exists(catalog_path, ec)) {
        error = "la base de datos '" + name + "' no existe";
        return nullptr;
    }
    auto db = std::make_unique<Database>();
    db->dir = dir.string();
    try {
        db->catalog = loadCsv(catalog_path.string());
    } catch (const std::exception& e) {
        error = "no se pudo cargar la base '" + name + "': " + e.what();
        return nullptr;
    }
    Database* opened = db.get();
    databases_.emplace(key, std::move(db));
    return opened;
}

bool DatabaseManager::create(const std::string& name, std::string& error) {
    namespace fs = std::filesystem;
    const fs::path dir = fs::path(root_) / lower(name);
    std::lock_guard<std::mutex> lock(databases_guard_);
    std::error_code ec;
    if (fs::exists(dir, ec)) {
        error = "la base de datos '" + name + "' ya existe";
        return false;
    }
    fs::create_directories(dir / "data", ec);
    if (!ec) fs::create_directories(dir / "index", ec);
    if (ec) {
        error = "no se pudo crear " + dir.string() + ": " + ec.message();
        return false;
    }
    try {
        saveCsv(Catalog{}, (dir / "catalog.csv").string());
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
    return true;
}

}  // namespace sql
