#pragma once

#include "execution_engine/executor.hpp"

#include <string>

namespace sql {

// Solo encabezados y filas alineadas, sin el pie de filas/tiempo. Lo usa el protocolo
// para construir el payload OK con su propia cabecera `filas=... tiempo_ms=...`.
std::string formatTable(const QueryResult& result);

// Texto de respuesta completo para el CLI. Incluye encabezados, filas alineadas,
// `filas=<n>` y `tiempo=<ms>`. Si la consulta fallo, devuelve una linea ERROR.
std::string formatResult(const QueryResult& result);

}  // namespace sql
