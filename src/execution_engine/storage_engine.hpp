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
    bool open(std::string& error);

    bool hasIndex() const { return index_ != nullptr; }
    const Table& table() const { return table_; }

    bool scanAll(std::vector<Tuple>& out, std::string& error);
    bool scanByKey(int32_t key, std::vector<Tuple>& out, std::string& error);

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
