#pragma once

#include "execution_engine/executor.hpp"
#include "network/protocol.hpp"
#include "semantic_analyzer/catalog.hpp"

#include <string>

namespace sql {

// Compila y ejecuta una sentencia en el hilo que llama. El catalogo es inmutable y se
// comparte; QueryExecutor crea su propio TableScanner/PageManager por consulta.
Response executeQuery(const std::string& sql, const Catalog& catalog,
                      const QueryOptions& options);

// Payload OK: primera linea `filas=<n> tiempo_ms=<t>`, luego la tabla tabulada.
std::string formatOkPayload(const QueryResult& result);

// Payload ERROR: `linea L, columna C: mensaje`. Los errores de ejecucion usan 0,0.
std::string formatErrorPayload(int line, int column, const std::string& message);

}  // namespace sql
