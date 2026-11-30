#pragma once

#include "execution_engine/scalar.hpp"
#include "semantic_analyzer/ast.hpp"

#include <string>

namespace sql {

// Convierte un nodo literal del AST a Scalar. Los enteros se leen como int64 y los
// flotantes con strtod (notacion cientifica incluida). No acepta columnas ni expresiones.
bool parseLiteral(const AstNode& node, Scalar& out, std::string& error);

}  // namespace sql
