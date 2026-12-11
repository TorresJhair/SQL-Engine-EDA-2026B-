#include "semantic_analyzer/pipeline.hpp"

#include "lexer/lexer.hpp"
#include "parser_ll1/parser.hpp"
#include "semantic_analyzer/ast_builder.hpp"
#include "semantic_analyzer/semantic.hpp"

#include <utility>

namespace sql {

const char* errorStageName(ErrorStage stage) {
    switch (stage) {
        case ErrorStage::Lexical:   return "lexico";
        case ErrorStage::Syntactic: return "sintactico";
        case ErrorStage::Semantic:  return "semantico";
        case ErrorStage::Execution: return "ejecucion";
    }
    return "desconocido";
}

StatementCompileResult compileStatement(const std::string& sql, const Catalog& catalog) {
    StatementCompileResult result;

    // 1. Lexico.
    const LexResult lexed = Lexer(sql).tokenize();
    if (!lexed.ok()) {
        for (const auto& e : lexed.errors) {
            result.diagnostics.push_back(
                {ErrorStage::Lexical, e.message, e.line, e.column, false});
        }
        return result;
    }

    // 2. Sintactico (LL(1)). Sin AST ni semantica si no acepta.
    Parser parser(lexed);
    const ParseResult parsed = parser.parse();
    if (!parsed.ok()) {
        for (const auto& e : parsed.errors) {
            result.diagnostics.push_back(
                {ErrorStage::Syntactic, e.message, e.line, e.column, false});
        }
        return result;
    }

    // 3. Semantico: construir AST y validar contra el catalogo.
    StatementResult sem = analyzeStatement(buildStatement(parsed, parser.grammar()), catalog);
    for (const auto& d : sem.diagnostics) {
        result.diagnostics.push_back(
            {ErrorStage::Semantic, d.message, d.line, d.column, d.warning});
    }
    result.stmt = std::move(sem.stmt);
    result.ok = sem.ok;
    return result;
}

CompileResult compileSelect(const std::string& sql, const Catalog& catalog) {
    StatementCompileResult compiled = compileStatement(sql, catalog);
    CompileResult result;
    result.diagnostics = std::move(compiled.diagnostics);
    if (compiled.ok && compiled.stmt.kind != Statement::Kind::Select) {
        result.diagnostics.push_back(
            {ErrorStage::Semantic, "se esperaba una sentencia SELECT", 1, 1, false});
        return result;
    }
    result.stmt = std::move(compiled.stmt.select);
    result.ok = compiled.ok;
    return result;
}

}  // namespace sql
