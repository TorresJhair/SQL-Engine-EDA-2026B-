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

CompileResult compileSelect(const std::string& sql, const Catalog& catalog) {
    CompileResult result;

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
    SemResult sem = analyze(buildAst(parsed, parser.grammar()), catalog);
    for (const auto& d : sem.diagnostics) {
        result.diagnostics.push_back(
            {ErrorStage::Semantic, d.message, d.line, d.column, d.warning});
    }
    result.stmt = std::move(sem.stmt);
    result.ok = sem.ok;
    return result;
}

}  // namespace sql
