#pragma once

#include "semantic_analyzer/catalog.hpp"
#include "storage/Value.h"

#include <cstdint>
#include <string>
#include <variant>

namespace sql {

// Valor materializado durante la ejecucion. `type` dice cual de las alternativas es
// valida; no se usa un Scalar con type Unknown. Int se guarda en int64 para no perder
// precision al operar y detectar desbordes antes de volver a int32.
struct Scalar {
    DataType type = DataType::Unknown;
    std::variant<int64_t, double, std::string, bool> value = int64_t{0};

    static Scalar integer(int64_t v);
    static Scalar floating(double v);
    static Scalar text(std::string v);
    static Scalar boolean(bool v);
};

// Convierte un Value del heap al tipo esperado por el plan de ejecucion. Es estricto:
// si Value::kind() no coincide con `expected`, no convierte y devuelve false.
bool fromValue(const Value& value, DataType expected, Scalar& out, std::string& error);

}  // namespace sql
