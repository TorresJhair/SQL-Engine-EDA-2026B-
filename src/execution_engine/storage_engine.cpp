#include "execution_engine/storage_engine.hpp"

#include <filesystem>
#include <system_error>
#include <utility>

namespace sql {
namespace {

bool fail(std::string& error, const std::string& message) {
    error = message;
    return false;
}

}  // namespace

TableScanner::TableScanner(Table table, std::string data_dir, std::size_t page_size)
    : table_(std::move(table)), data_dir_(std::move(data_dir)), page_size_(page_size) {}

std::string TableScanner::resolve(const std::string& relative) const {
    const std::filesystem::path base =
        data_dir_.empty() ? std::filesystem::path(".") : std::filesystem::path(data_dir_);
    return (base / relative).string();
}

bool TableScanner::open(std::string& error) {
    heap_.reset();
    index_.reset();

    const std::string heap_path = resolve(table_.heap_path);
    std::error_code ec;
    if (!std::filesystem::exists(heap_path, ec)) {
        return fail(error, "no existe el heap de la tabla '" + table_.name + "': " +
                               heap_path);
    }
    if (PageManager::open(heap_path, page_size_, heap_pages_) != Status::Ok) {
        return fail(error, "no se pudo abrir el heap de la tabla '" + table_.name + "': " +
                               heap_path);
    }
    heap_ = std::make_unique<HeapFile>(heap_pages_);

    const std::string index_path = resolve(table_.index_path);
    if (!std::filesystem::exists(index_path, ec)) return true;

    if (PageManager::open(index_path, page_size_, index_pages_) != Status::Ok) {
        return true;  // indice ilegible: se degrada a full scan
    }

    BTree tree;
    if (BTree::open(index_pages_, tree) != Status::Ok) return true;
    if (tree.size() == 0) return true;

    index_ = std::make_unique<BTree>(std::move(tree));
    return true;
}

bool TableScanner::scanAll(std::vector<Tuple>& out, std::string& error) {
    if (!heap_) return fail(error, "el heap de la tabla no esta abierto");
    out.clear();
    HeapFile::Scan scan = heap_->scan();
    Tuple tuple;
    RowID rid{};
    while (scan.next(tuple, rid)) out.push_back(tuple);
    return true;
}

bool TableScanner::scanByKey(int32_t key, std::vector<Tuple>& out, std::string& error) {
    if (!heap_) return fail(error, "el heap de la tabla no esta abierto");
    if (!index_) return fail(error, "la tabla '" + table_.name + "' no tiene indice valido");

    out.clear();
    std::vector<RowID> row_ids;
    try {
        row_ids = index_->search(key);
    } catch (const std::exception& e) {
        return fail(error, "fallo al buscar en el indice: " + std::string(e.what()));
    }

    for (const RowID& rid : row_ids) {
        Tuple tuple;
        const Status status = heap_->get(rid, tuple);
        if (status != Status::Ok) {
            return fail(error, "RowID del indice no apunta a una tupla valida");
        }
        out.push_back(std::move(tuple));
    }
    return true;
}

}  // namespace sql
