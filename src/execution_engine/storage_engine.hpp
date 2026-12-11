#pragma once

#include "index/BTree.h"
#include "semantic_analyzer/catalog.hpp"
#include "storage/HeapFile.h"
#include "storage/PageManager.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace sql {

// Abre el heap de una tabla y, si es valido, su indice. Se construye por consulta/sesion:
// PageManager no es thread-safe y el B+ tree guarda un puntero a su PageManager.
class TableScanner {
public:
    TableScanner(Table table, std::string data_dir, std::size_t page_size);
    TableScanner(const TableScanner&) = delete;
    TableScanner& operator=(const TableScanner&) = delete;

    // Abre el heap (obligatorio) y el indice (opcional). Un indice ausente, ilegible o
    // vacio no es un error: hasIndex() queda false y se usa scanAll().
    bool open(std::string& error) { return open(error, false); }
    // for_write: ademas abre (o crea vacio) el indice de una tabla con PK aunque no tenga
    // claves, para que insert() lo mantenga. Lo usa INSERT.
    bool open(std::string& error, bool for_write);

    bool hasIndex() const { return index_ != nullptr; }
    const Table& table() const { return table_; }

    // `rids`, si no es nulo, recibe el RowID de cada tupla, en el mismo orden (lo usa DELETE).
    bool scanAll(std::vector<Tuple>& out, std::string& error,
                 std::vector<RowID>* rids = nullptr);
    bool scanByKey(int32_t key, std::vector<Tuple>& out, std::string& error,
                   std::vector<RowID>* rids = nullptr);

    // Inserta en el heap y, si la tabla tiene PK, en el B+ tree. Rechaza una PK
    // duplicada sin escribir nada. Requiere open(error, true) y el lock exclusivo de la tabla.
    bool insert(const Tuple& tuple, std::string& error);

    // Borra filas ya localizadas: (clave PK, RowID); la clave se ignora si no hay PK.
    // Primero el indice y despues el heap. Requiere open(error, true) y el lock exclusivo.
    bool remove(const std::vector<std::pair<int32_t, RowID>>& victims, std::string& error);

private:
    std::string resolve(const std::string& relative) const;

    Table table_;
    std::string data_dir_;
    std::size_t page_size_;
    PageManager heap_pages_;
    PageManager index_pages_;
    std::unique_ptr<HeapFile> heap_;
    std::unique_ptr<BTree> index_;
};

}  // namespace sql
