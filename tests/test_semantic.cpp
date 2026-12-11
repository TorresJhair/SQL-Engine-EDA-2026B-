#include "lexer/lexer.hpp"
#include "parser_ll1/parser.hpp"
#include "semantic_analyzer/ast_builder.hpp"
#include "semantic_analyzer/pipeline.hpp"
#include "semantic_analyzer/semantic.hpp"

#include <iostream>
#include <string>

namespace {
int passed = 0;
int failed = 0;

#define CHECK(name, condition) do { \
    if (condition) { ++passed; std::cout << "[OK]   " << name << '\n'; } \
    else { ++failed; std::cout << "[FAIL] " << name << " (linea " << __LINE__ << ")\n"; } \
} while (false)

sql::SemResult run(const std::string& src, const sql::Catalog& cat) {
    const sql::LexResult lexed = sql::Lexer(src).tokenize();
    sql::Parser parser(lexed);
    const sql::ParseResult parsed = parser.parse();
    return sql::analyze(sql::buildAst(parsed, parser.grammar()), cat);
}
}  // namespace

int main() {
    using sql::DataType;
    const sql::Catalog cat = sql::defaultSchema();

    // --- Consultas semanticamente validas ---
    {
        const auto r = run("SELECT nombre, edad FROM estudiantes;", cat);
        CHECK("proyeccion especifica valida", r.ok && r.diagnostics.empty());
        CHECK("tipos de proyeccion inferidos",
              r.stmt.projection[0].type == DataType::Varchar &&
              r.stmt.projection[1].type == DataType::Int);
    }
    {
        const auto r = run("SELECT * FROM estudiantes;", cat);
        CHECK("SELECT * valido y expandido a 5 columnas",
              r.ok && r.stmt.projection.size() == 5);
        CHECK("expansion en orden ordinal con tipos",
              r.stmt.projection[0].name == "id" && r.stmt.projection[0].type == DataType::Int &&
              r.stmt.projection[0].ordinal == 0 &&
              r.stmt.projection[4].name == "activo" &&
              r.stmt.projection[4].type == DataType::Boolean &&
              r.stmt.projection[4].ordinal == 4);
    }
    {
        const auto r = run("SELECT Nombre, EDAD FROM Estudiantes WHERE EDAD > 18;", cat);
        CHECK("resolucion case-insensitive valida", r.ok);
        CHECK("tabla canonica en el AST", r.stmt.table == "estudiantes");
        CHECK("proyeccion canonica con ordinales",
              r.stmt.projection[0].name == "nombre" && r.stmt.projection[0].ordinal == 1 &&
              r.stmt.projection[1].name == "edad" && r.stmt.projection[1].ordinal == 2);
        CHECK("columna del WHERE decorada con ordinal",
              r.stmt.where && r.stmt.where->left && r.stmt.where->left->ordinal == 2);
    }
    {
        const auto r = run("SELECT nombre FROM estudiantes WHERE edad > 18 AND promedio >= 3.5;", cat);
        CHECK("WHERE compuesto valido (comparaciones + AND)", r.ok);
        CHECK("la raiz del WHERE infiere BOOLEAN", r.stmt.where->type == DataType::Boolean);
    }
    {
        const auto r = run("SELECT id FROM estudiantes WHERE activo;", cat);
        CHECK("WHERE con columna BOOLEAN sola es valido", r.ok);
    }
    {
        const auto r = run("SELECT * FROM estudiantes WHERE activo = TRUE;", cat);
        CHECK("comparacion con TRUE valida", r.ok);
        CHECK("TRUE infiere BOOLEAN", r.stmt.where && r.stmt.where->right &&
              r.stmt.where->right->kind == sql::AstNode::Kind::BoolLit &&
              r.stmt.where->right->type == DataType::Boolean);
    }
    {
        const auto r = run("SELECT id FROM estudiantes WHERE FALSE;", cat);
        CHECK("WHERE con FALSE sola es valido", r.ok);
    }
    {
        const auto r = run("SELECT id FROM estudiantes WHERE TRUE AND activo;", cat);
        CHECK("TRUE combinado con columna booleana", r.ok);
    }
    {
        const auto r = run("SELECT id FROM estudiantes WHERE TRUE = 1;", cat);
        CHECK("BOOLEAN = INT rechazado", !r.ok);
    }
    {
        const auto r = run("SELECT id FROM estudiantes WHERE TRUE + 1;", cat);
        CHECK("BOOLEAN en aritmetica rechazado", !r.ok);
    }
    {
        const auto r = run("SELECT id FROM estudiantes WHERE (edad = 1 OR edad = 2) AND activo;", cat);
        CHECK("WHERE con parentesis logicos valido", r.ok);
    }

    // --- Error: entidad inexistente ---
    {
        const auto r = run("SELECT id FROM profesores;", cat);
        CHECK("tabla inexistente rechazada con posicion",
              !r.ok && !r.diagnostics.empty() && !r.diagnostics.front().warning &&
              r.diagnostics.front().line == 1 && r.diagnostics.front().column >= 1);
    }
    {
        const auto r = run("SELECT telefono FROM estudiantes;", cat);
        CHECK("columna inexistente en proyeccion rechazada", !r.ok);
    }
    {
        const auto r = run("SELECT id FROM estudiantes WHERE sueldo > 10;", cat);
        CHECK("columna inexistente en WHERE rechazada", !r.ok);
    }

    // --- Error: incompatibilidad de tipos ---
    {
        const auto r = run("SELECT id FROM estudiantes WHERE nombre > 100;", cat);
        CHECK("VARCHAR > INT rechazado", !r.ok);
    }
    {
        const auto r = run("SELECT id FROM estudiantes WHERE edad = 'veinte';", cat);
        CHECK("INT = VARCHAR rechazado", !r.ok);
    }
    {
        const auto r = run("SELECT id FROM estudiantes WHERE edad AND activo;", cat);
        CHECK("operando no booleano de AND rechazado", !r.ok);
    }
    {
        const auto r = run("SELECT id FROM estudiantes WHERE edad + 1;", cat);
        CHECK("WHERE no booleano (expresion aritmetica) rechazado", !r.ok);
    }
    {
        // Promocion numerica INT/FLOAT permitida.
        const auto r = run("SELECT id FROM estudiantes WHERE edad >= promedio;", cat);
        CHECK("comparacion INT vs FLOAT permitida (promocion)", r.ok);
    }

    // --- Duplicados (advertencia, no invalida) ---
    {
        const auto r = run("SELECT id, id FROM estudiantes;", cat);
        bool has_warning = false;
        for (const auto& d : r.diagnostics) if (d.warning) has_warning = true;
        CHECK("columna repetida: advierte pero sigue valida", r.ok && has_warning);
    }
    {
        const auto r = run("SELECT id, ID FROM estudiantes;", cat);
        bool has_warning = false;
        for (const auto& d : r.diagnostics) if (d.warning) has_warning = true;
        CHECK("duplicado case-insensitive advertido", r.ok && has_warning);
    }

    // --- Sentencias DML / DDL (compileStatement) ---
    {
        using K = sql::Statement::Kind;
        const auto ok = [&](const std::string& src) { return sql::compileStatement(src, cat).ok; };
        const auto r = sql::compileStatement("INSERT INTO cursos VALUES (1, 'EDA', 4);", cat);
        CHECK("INSERT valido", r.ok && r.stmt.kind == K::Insert &&
              r.stmt.insert.values.size() == 3 && r.stmt.insert.table == "cursos");
        CHECK("INSERT: INT se promueve a FLOAT",
              ok("INSERT INTO matriculas VALUES (1, 2, 3, 15);"));
        CHECK("INSERT: negativo y expresion constante",
              ok("INSERT INTO cursos VALUES (-1, 'x', 2 * 3);"));
        CHECK("INSERT: tabla inexistente", !ok("INSERT INTO profes VALUES (1);"));
        CHECK("INSERT: faltan valores", !ok("INSERT INTO cursos VALUES (1, 'EDA');"));
        CHECK("INSERT: sobran valores", !ok("INSERT INTO cursos VALUES (1, 'EDA', 4, 5);"));
        CHECK("INSERT: tipo incompatible", !ok("INSERT INTO cursos VALUES ('uno', 'EDA', 4);"));
        CHECK("INSERT: FLOAT no entra en INT", !ok("INSERT INTO cursos VALUES (1.5, 'EDA', 4);"));
        CHECK("INSERT: columna en VALUES rechazada",
              !ok("INSERT INTO cursos VALUES (id, 'EDA', 4);"));

        const auto c = sql::compileStatement(
            "CREATE TABLE alumnos (id INT PRIMARY KEY, nombre varchar, nota FLOAT);", cat);
        CHECK("CREATE TABLE valido con tipos resueltos",
              c.ok && c.stmt.kind == K::CreateTable && c.stmt.create_table.columns.size() == 3 &&
              c.stmt.create_table.columns[0].pk &&
              c.stmt.create_table.columns[1].type == DataType::Varchar);
        CHECK("CREATE TABLE: tabla existente", !ok("CREATE TABLE cursos (id INT);"));
        CHECK("CREATE TABLE: columna repetida", !ok("CREATE TABLE x (a INT, A INT);"));
        CHECK("CREATE TABLE: tipo desconocido", !ok("CREATE TABLE x (a BLOB);"));
        CHECK("CREATE TABLE: PK no INT", !ok("CREATE TABLE x (a VARCHAR PRIMARY KEY);"));
        CHECK("CREATE TABLE: dos PK",
              !ok("CREATE TABLE x (a INT PRIMARY KEY, b INT PRIMARY KEY);"));

        const auto db = sql::compileStatement("CREATE DATABASE escuela;", cat);
        CHECK("CREATE DATABASE", db.ok && db.stmt.kind == K::CreateDatabase &&
              db.stmt.name == "escuela");
        const auto use = sql::compileStatement("USE escuela;", cat);
        CHECK("USE", use.ok && use.stmt.kind == K::Use && use.stmt.name == "escuela");
        const auto del = sql::compileStatement("DELETE FROM CURSOS WHERE id = 3;", cat);
        CHECK("DELETE valido, tabla canonica y WHERE decorado",
              del.ok && del.stmt.kind == K::Delete && del.stmt.del.table == "cursos" &&
              del.stmt.del.where && del.stmt.del.where->type == DataType::Boolean &&
              del.stmt.del.where->left->ordinal == 0);
        const auto all = sql::compileStatement("DELETE FROM cursos;", cat);
        CHECK("DELETE sin WHERE", all.ok && all.stmt.del.where == nullptr);
        CHECK("DELETE: tabla inexistente", !ok("DELETE FROM profes;"));
        CHECK("DELETE: columna inexistente", !ok("DELETE FROM cursos WHERE nope = 1;"));
        CHECK("DELETE: WHERE no BOOLEAN", !ok("DELETE FROM cursos WHERE creditos + 1;"));
        CHECK("DELETE: tipos incompatibles", !ok("DELETE FROM cursos WHERE titulo > 3;"));
        CHECK("compileSelect rechaza un INSERT",
              !sql::compileSelect("INSERT INTO cursos VALUES (1, 'EDA', 4);", cat).ok);
        CHECK("compileSelect sigue aceptando SELECT",
              sql::compileSelect("SELECT * FROM cursos;", cat).ok);
    }

    std::cout << "Resumen: " << passed << " OK, " << failed << " FAIL\n";
    return failed == 0 ? 0 : 1;
}
