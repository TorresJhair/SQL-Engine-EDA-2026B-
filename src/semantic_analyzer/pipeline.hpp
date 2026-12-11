#pragma once

#include "semantic_analyzer/ast.hpp"
#include "semantic_analyzer/catalog.hpp"

#include <string>
#include <vector>

namespace sql {

// Etapa que produjo un diagnostico. `Execution` no lo genera compileSelect(); lo usan
// el ejecutor y la red para reportar fallos de datos o de evaluacion.
enum class ErrorStage { Lexical, Syntactic, Semantic, Execution };

struct CompileDiagnostic {
    ErrorStage stage = ErrorStage::Semantic;
    std::string message;
    int line = 1;
    int column = 1;
    bool warning = false;
};

struct CompileResult {
    bool ok = false;
    SelectStmt stmt;  // AST decorado; solo es ejecutable si ok == true
    std::vector<CompileDiagnostic> diagnostics;
};

struct StatementCompileResult {
    bool ok = false;
    Statement stmt;  // AST decorado; solo es ejecutable si ok == true
    std::vector<CompileDiagnostic> diagnostics;
};

// Compila cualquier sentencia (SELECT, INSERT, CREATE TABLE/DATABASE, USE) con las mismas
// tres etapas que compileSelect.
StatementCompileResult compileStatement(const std::string& sql, const Catalog& catalog);

// Compila una sentencia SELECT: lexico -> sintactico LL(1) -> semantico. Otra sentencia
// valida se rechaza con un error semantico. No imprime, no
// termina el proceso y no construye AST si falla una etapa previa. Las advertencias no
// invalidan la consulta.
CompileResult compileSelect(const std::string& sql, const Catalog& catalog);

// Nombre estable de la etapa para mensajes y respuestas ERROR.
const char* errorStageName(ErrorStage stage);

}  // namespace sql
