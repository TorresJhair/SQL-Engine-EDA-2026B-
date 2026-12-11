#pragma once

#include "execution_engine/scalar.hpp"
#include "semantic_analyzer/ast.hpp"
#include "semantic_analyzer/catalog.hpp"
#include "semantic_analyzer/pipeline.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace sql {

struct QueryOptions {
    std::string data_dir = ".";
    std::size_t page_size = 4096;
    bool allow_index = true;
    // Si el indice devuelve un RowID invalido, se puede reintentar con full scan.
    bool fallback_to_scan = false;
};

struct QueryResult {
    bool ok = false;
    std::string error;
    ErrorStage stage = ErrorStage::Execution;
    std::vector<ProjItem> columns;
    std::vector<std::vector<Scalar>> rows;
    std::size_t row_count = 0;
    double exec_ms = 0.0;
    bool used_index = false;
};

// Ejecuta un SELECT ya compilado y decorado. No imprime: devuelve filas materializadas.
class QueryExecutor {
public:
    explicit QueryExecutor(QueryOptions options = {});

    QueryResult execute(const SelectStmt& stmt, const Catalog& catalog) const;

    // INSERT ya analizado: evalua los valores constantes y escribe heap + indice. El que
    // llama debe tener el lock exclusivo de la tabla. row_count = 1 si se inserto.
    QueryResult executeInsert(const InsertStmt& stmt, const Catalog& catalog) const;

    // DELETE ya analizado: mismo plan que SELECT (indice o full scan + filtro), junta las
    // victimas y las borra del indice y del heap. El que llama debe tener el lock
    // exclusivo de la tabla. row_count = filas borradas.
    QueryResult executeDelete(const DeleteStmt& stmt, const Catalog& catalog) const;

private:
    QueryOptions options_;
};

}  // namespace sql
