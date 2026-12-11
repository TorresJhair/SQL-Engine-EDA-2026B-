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

bool TableScanner::open(std::string& error, bool for_write) {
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
    if (for_write && table_.key_ordinal >= 0) {
        // Crear un indice vacio sobre un heap con filas lo dejaria inconsistente.
        if (!std::filesystem::exists(index_path, ec) && heap_->recordCount() > 0) {
            return fail(error, "la tabla '" + table_.name + "' no tiene indice: " + index_path);
        }
        if (PageManager::open(index_path, page_size_, index_pages_) != Status::Ok) {
            return fail(error, "no se pudo abrir el indice de '" + table_.name + "'");
        }
        BTree tree;
        if (BTree::open(index_pages_, tree) != Status::Ok) {
            return fail(error, "el indice de '" + table_.name + "' esta corrupto");
        }
        index_ = std::make_unique<BTree>(std::move(tree));
        return true;
    }
    if (!std::filesystem::exists(index_path, ec)) return true;

    if (PageManager::open(index_path, page_size_, index_pages_) != Status::Ok) {
        return true;  // indice ilegible: se degrada a full scan
    }

    BTree tree;
    if (BTree::open(index_pages_, tree) != Status::Ok) return true;
    // Un indice que nunca se cargo (hoja raiz sin claves) sobre un heap con filas no sirve:
    // se degrada a full scan. Se mira solo la raiz: size() recorreria TODAS las hojas en
    // cada consulta, y con millones de filas eso anula el indice.
    if (heap_->recordCount() > 0 && tree.height() == 1 &&
        tree.readNode(tree.rootPageID()).keyCount() == 0) {
        return true;
    }

    index_ = std::make_unique<BTree>(std::move(tree));
    return true;
}

bool TableScanner::scanAll(std::vector<Tuple>& out, std::string& error,
                           std::vector<RowID>* rids) {
    if (!heap_) return fail(error, "el heap de la tabla no esta abierto");
    out.clear();
    if (rids) rids->clear();
    HeapFile::Scan scan = heap_->scan();
    Tuple tuple;
    RowID rid{};
    while (scan.next(tuple, rid)) {
        out.push_back(tuple);
        if (rids) rids->push_back(rid);
    }
    return true;
}

bool TableScanner::scanByKey(int32_t key, std::vector<Tuple>& out, std::string& error,
                             std::vector<RowID>* rids) {
    if (!heap_) return fail(error, "el heap de la tabla no esta abierto");
    if (!index_) return fail(error, "la tabla '" + table_.name + "' no tiene indice valido");

    out.clear();
    if (rids) rids->clear();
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
        if (rids) rids->push_back(rid);
    }
    return true;
}

bool TableScanner::insert(const Tuple& tuple, std::string& error) {
    if (!heap_) return fail(error, "el heap de la tabla no esta abierto");
    const bool keyed = table_.key_ordinal >= 0;
    if (keyed && !index_) return fail(error, "la tabla '" + table_.name + "' no tiene indice");

    int32_t key = 0;
    if (keyed) {
        key = tuple.at(static_cast<std::size_t>(table_.key_ordinal)).asInt();
        if (!index_->search(key).empty()) {
            return fail(error, "clave duplicada " + std::to_string(key) + " en '" +
                                   table_.name + "'");
        }
    }

    RowID rid{};
    if (heap_->insert(tuple, rid) != Status::Ok) {
        return fail(error, "no se pudo insertar la fila en el heap de '" + table_.name + "'");
    }
    heap_->flush();  // persiste record_count en el FileMeta
    // shortcut: sin WAL, si el indice falla aqui la fila queda en el heap sin indexar;
    // para atomicidad real haria falta un log de escritura anticipada (WAL).
    if (keyed && index_->insert(key, rid) != Status::Ok) {
        return fail(error, "la fila se guardo pero no se pudo indexar en '" + table_.name + "'");
    }
    return true;
}

bool TableScanner::remove(const std::vector<std::pair<int32_t, RowID>>& victims,
                          std::string& error) {
    if (!heap_) return fail(error, "el heap de la tabla no esta abierto");
    if (victims.empty()) return true;
    const bool keyed = table_.key_ordinal >= 0;
    if (keyed && !index_) return fail(error, "la tabla '" + table_.name + "' no tiene indice");

    // Orden indice -> heap. shortcut: sin WAL, una caida a mitad deja filas sin indexar;
    // el orden inverso seria peor: una entrada del indice apuntando a un slot liberado,
    // que un INSERT posterior podria reutilizar para OTRA fila.
    std::vector<RowID> rids;
    rids.reserve(victims.size());
    for (const auto& victim : victims) {
        if (keyed && index_->erase(victim.first, victim.second) != Status::Ok) {
            return fail(error, "el indice de '" + table_.name + "' no tenia la clave " +
                                   std::to_string(victim.first));
        }
        rids.push_back(victim.second);
    }
    if (heap_->erase(std::move(rids)) != Status::Ok) {
        return fail(error, "no se pudieron borrar las filas del heap de '" + table_.name + "'");
    }
    return true;
}

}  // namespace sql
