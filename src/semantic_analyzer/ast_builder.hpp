#pragma once

#include "parser_ll1/grammar.hpp"
#include "parser_ll1/parser.hpp"
#include "semantic_analyzer/ast.hpp"

namespace sql {

// Construye el AST (Traduccion Dirigida por la Sintaxis) a partir de la derivacion por
// la izquierda que dejo el parser LL(1) en `result` (ids de produccion + tokens
// emparejados). Precondicion: result.ok() (la consulta es sintacticamente valida).
// Acepta tanto una derivacion que arranca en sentencia -> consulta como una que arranca en
// consulta. Precondicion adicional: la sentencia es un SELECT.
SelectStmt buildAst(const ParseResult& result, const Grammar& grammar);

// Igual que buildAst, pero para cualquier sentencia (SELECT, INSERT, CREATE, USE).
Statement buildStatement(const ParseResult& result, const Grammar& grammar);

}  // namespace sql
