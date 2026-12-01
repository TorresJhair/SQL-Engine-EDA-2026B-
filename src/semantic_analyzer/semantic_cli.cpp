#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

#include "semantic_analyzer/pipeline.hpp"
#include "semantic_analyzer/semantic.hpp"

namespace {

void printUsage(std::ostream& out, const char* prog) {
    out << "Uso: " << prog << " [--schema catalogo.csv] [consulta.sql]\n"
           "  Sin archivo de consulta, lee el SQL de stdin.\n"
           "  --schema  carga el catalogo desde un CSV (tabla,columna,tipo[,pk]);\n"
           "            sin el, usa el esquema de prueba en memoria (3 tablas).\n";
}

}  // namespace

int main(int argc, char* argv[]) {
    std::string schema_path;
    std::string query_path;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") { printUsage(std::cout, argv[0]); return 0; }
        if (arg == "--schema") {
            if (i + 1 >= argc) { std::cerr << "Falta la ruta para --schema\n"; return 2; }
            schema_path = argv[++i];
            continue;
        }
        if (!arg.empty() && arg[0] == '-') {
            std::cerr << "Opcion desconocida: " << arg << '\n';
            printUsage(std::cerr, argv[0]);
            return 2;
        }
        if (!query_path.empty()) { printUsage(std::cerr, argv[0]); return 2; }
        query_path = arg;
    }

    // Catalogo: CSV o esquema por defecto en memoria.
    sql::Catalog catalog;
    try {
        catalog = schema_path.empty() ? sql::defaultSchema() : sql::loadCsv(schema_path);
    } catch (const std::exception& e) {
        std::cerr << "No se pudo cargar el catalogo: " << e.what() << '\n';
        return 2;
    }

    // Consulta: archivo o stdin.
    std::string input;
    if (!query_path.empty()) {
        std::ifstream file(query_path);
        if (!file) { std::cerr << "No se pudo abrir: " << query_path << '\n'; return 2; }
        input.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    } else {
        input.assign(std::istreambuf_iterator<char>(std::cin), std::istreambuf_iterator<char>());
    }

    const sql::CompileResult compiled = sql::compileSelect(input, catalog);

    for (const auto& d : compiled.diagnostics) {
        const char* label = "[ERROR SEMANTICO] ";
        if (d.warning) {
            label = "[ADVERTENCIA SEMANTICA] ";
        } else if (d.stage == sql::ErrorStage::Lexical) {
            label = "[ERROR LEXICO] ";
        } else if (d.stage == sql::ErrorStage::Syntactic) {
            label = "[ERROR SINTACTICO] ";
        } else if (d.stage == sql::ErrorStage::Execution) {
            label = "[ERROR DE EJECUCION] ";
        }
        std::cerr << label << "linea " << d.line << ", columna " << d.column << ": "
                  << d.message << '\n';
    }

    if (!compiled.ok) {
        sql::ErrorStage stage = sql::ErrorStage::Semantic;
        for (const auto& d : compiled.diagnostics) {
            if (!d.warning) { stage = d.stage; break; }
        }
        const char* name = "semantica";
        if (stage == sql::ErrorStage::Lexical) name = "lexico";
        else if (stage == sql::ErrorStage::Syntactic) name = "sintaxis";
        else if (stage == sql::ErrorStage::Execution) name = "ejecucion";
        std::cout << "CONSULTA RECHAZADA (" << name << ").\n";
        return 1;
    }

    std::cout << "CONSULTA ACEPTADA. AST decorado:\n\n";
    sql::printDecoratedAst(compiled.stmt, std::cout);
    return 0;
}
