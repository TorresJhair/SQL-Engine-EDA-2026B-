#pragma once

#include "execution_engine/executor.hpp"

#include <string>

namespace sql {

// Texto de respuesta para el cliente/servidor. Incluye encabezados, filas alineadas,
// `filas=<n>` y `tiempo=<ms>`. Si la consulta fallo, devuelve una linea ERROR.
std::string formatResult(const QueryResult& result);

}  // namespace sql
