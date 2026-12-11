#include "execution_engine/database_manager.hpp"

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

}  // namespace sql
