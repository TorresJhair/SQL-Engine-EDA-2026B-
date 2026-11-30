#pragma once

#include "execution_engine/scalar.hpp"
#include "semantic_analyzer/ast.hpp"
#include "storage/Tuple.h"

#include <string>

namespace sql {

struct EvalResult {
    bool ok = false;
    Scalar value;
    std::string error;
};

// Evaluador de expresiones del WHERE. Es stateless: recibe el AST ya decorado (ordinales
// y tipos) y la tupla actual. Nunca lanza por datos invalidos; devuelve ok=false.
class ExpressionEvaluator {
public:
    EvalResult evaluate(const AstNode& node, const Tuple& tuple) const;
};

}  // namespace sql
