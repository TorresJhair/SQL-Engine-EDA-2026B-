#include "execution_engine/executor.hpp"

#include "execution_engine/formatter.hpp"
#include "execution_engine/seeder.hpp"
#include "semantic_analyzer/pipeline.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>
#include <variant>
#include <vector>

namespace {
int passed = 0;
int failed = 0;

#define CHECK(name, condition) do { \
    if (condition) { ++passed; std::cout << "[OK]   " << name << '\n'; } \
    else { ++failed; std::cout << "[FAIL] " << name << " (linea " << __LINE__ << ")\n"; } \
} while (false)

namespace fs = std::filesystem;

struct TempDir {
    fs::path path;

    TempDir() {
        static int counter = 0;
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() /
               ("eda_exec_test_" + std::to_string(stamp) + "_" + std::to_string(++counter));
        fs::create_directories(path);
    }

    ~TempDir() {
        std::error_code error;
        fs::remove_all(path, error);
    }
};

const sql::Scalar& at(const sql::QueryResult& r, size_t row, size_t col) {
    return r.rows.at(row).at(col);
}

bool intIs(const sql::Scalar& s, int64_t expected) {
    return s.type == sql::DataType::Int && std::get<int64_t>(s.value) == expected;
}

bool textIs(const sql::Scalar& s, const std::string& expected) {
    return s.type == sql::DataType::Varchar && std::get<std::string>(s.value) == expected;
}

bool boolIs(const sql::Scalar& s, bool expected) {
    return s.type == sql::DataType::Boolean && std::get<bool>(s.value) == expected;
}

bool sameRows(const sql::QueryResult& a, const sql::QueryResult& b) {
    if (a.rows.size() != b.rows.size()) return false;
    for (size_t i = 0; i < a.rows.size(); ++i) {
        if (a.rows[i].size() != b.rows[i].size()) return false;
        for (size_t j = 0; j < a.rows[i].size(); ++j) {
            const sql::Scalar& x = a.rows[i][j];
            const sql::Scalar& y = b.rows[i][j];
            if (x.type != y.type || x.value != y.value) return false;
        }
    }
    return true;
}

}  // namespace

int main() {
    TempDir temp;
    const sql::Catalog catalog = sql::defaultSchema();

    {
        const sql::CompileResult lexical =
            sql::compileSelect("SELECT @ FROM estudiantes;", catalog);
        CHECK("compileSelect reporta etapa lexica",
              !lexical.ok && !lexical.diagnostics.empty() &&
              lexical.diagnostics[0].stage == sql::ErrorStage::Lexical);
    }
    {
        const sql::CompileResult syntactic =
            sql::compileSelect("SELECT FROM estudiantes;", catalog);
        CHECK("compileSelect reporta etapa sintactica",
              !syntactic.ok && !syntactic.diagnostics.empty() &&
              syntactic.diagnostics[0].stage == sql::ErrorStage::Syntactic);
    }
    {
        const sql::CompileResult semantic =
            sql::compileSelect("SELECT nope FROM estudiantes;", catalog);
        CHECK("compileSelect reporta etapa semantica",
              !semantic.ok && !semantic.diagnostics.empty() &&
              semantic.diagnostics[0].stage == sql::ErrorStage::Semantic);
    }

    sql::SeedOptions seed;
    seed.data_dir = temp.path.string();
    seed.rows = 20;
    seed.page_size = 256;
    const sql::SeedResult seeded = sql::seedDatabase(seed);
    CHECK("seeder prepara 20 filas", seeded.ok);

    sql::QueryOptions options;
    options.data_dir = temp.path.string();
    options.page_size = 256;
    const sql::QueryExecutor executor(options);

    auto run = [&](const std::string& sql, const sql::QueryOptions& opts) {
        const sql::CompileResult compiled = sql::compileSelect(sql, catalog);
        if (!compiled.ok) {
            std::cerr << "consulta no compila: " << sql << '\n';
            for (const auto& d : compiled.diagnostics) {
                std::cerr << "  " << d.message << " (" << d.line << ":" << d.column << ")\n";
            }
            return sql::QueryResult{};
        }
        return sql::QueryExecutor(opts).execute(compiled.stmt, catalog);
    };
    auto run_default = [&](const std::string& sql) { return run(sql, options); };

    {
        const sql::QueryResult r =
            run_default("SELECT * FROM estudiantes WHERE id = 7;");
        CHECK("consulta por clave usa indice", r.ok && r.used_index);
        CHECK("consulta por clave devuelve una fila", r.row_count == 1);
        CHECK("proyeccion * conserva las 5 columnas", r.columns.size() == 5);
        CHECK("fila devuelta tiene la clave 7", intIs(at(r, 0, 0), 7));
        CHECK("fila devuelta tiene nombre Est7", textIs(at(r, 0, 1), "Est7"));
        CHECK("exec_ms no es negativo", r.exec_ms >= 0.0);

        const std::string text = sql::formatResult(r);
        CHECK("formato incluye encabezados", text.find("id") != std::string::npos &&
                                              text.find("nombre") != std::string::npos);
        CHECK("formato incluye la fila", text.find("Est7") != std::string::npos);
        CHECK("formato incluye filas y tiempo",
              text.find("filas=1") != std::string::npos &&
              text.find("tiempo=") != std::string::npos);
    }

    {
        // "Curso10" es mas ancho que el encabezado "titulo": la cabecera debe rellenarse.
        const sql::QueryResult r = run_default("SELECT titulo FROM cursos WHERE id = 10;");
        const std::string text = sql::formatTable(r);
        const std::size_t first = text.find('\n');
        const std::size_t second = text.find('\n', first + 1);
        CHECK("encabezado alineado con la regla",
              r.ok && first != std::string::npos && second != std::string::npos &&
                  first == second - first - 1);
    }

    {
        const sql::QueryResult r = run_default(
            "SELECT edad, nombre, edad FROM estudiantes WHERE id = 3;");
        CHECK("proyeccion con orden y duplicados", r.ok && r.row_count == 1 &&
                                                    r.columns.size() == 3);
        CHECK("edad de id 3", intIs(at(r, 0, 0), 20));
        CHECK("nombre de id 3", textIs(at(r, 0, 1), "Est3"));
        CHECK("duplicado de edad coincide", at(r, 0, 0).value == at(r, 0, 2).value);
    }

    {
        const sql::QueryResult r =
            run_default("SELECT id FROM estudiantes WHERE id = 7 OR id = 8;");
        CHECK("OR devuelve dos filas", r.ok && r.row_count == 2);
        CHECK("OR no usa indice", !r.used_index);
    }

    {
        const sql::QueryResult r =
            run_default("SELECT id FROM estudiantes WHERE id = 999;");
        CHECK("clave inexistente no es error", r.ok && r.row_count == 0);
        CHECK("clave inexistente usa indice", r.used_index);
    }

    {
        const sql::QueryResult r =
            run_default("SELECT id FROM estudiantes WHERE activo;");
        CHECK("predicado booleano directo", r.ok && r.row_count == 10);
        CHECK("predicado booleano no usa indice", !r.used_index);
    }

    {
        const sql::QueryResult r =
            run_default("SELECT id FROM estudiantes WHERE promedio > 5.0;");
        CHECK("comparacion FLOAT", r.ok && r.row_count == 20);
    }

    {
        const sql::QueryResult r =
            run_default("SELECT activo FROM estudiantes WHERE id = 1;");
        CHECK("proyeccion BOOLEAN", r.ok && r.row_count == 1 && boolIs(at(r, 0, 0), true));
    }

    {
        const sql::QueryResult r =
            run_default("SELECT id FROM estudiantes WHERE nombre = 'Est7';");
        CHECK("igualdad VARCHAR", r.ok && r.row_count == 1 && intIs(at(r, 0, 0), 7));
    }

    {
        const sql::QueryResult r =
            run_default("SELECT id FROM estudiantes WHERE edad > 20 AND id = 7;");
        CHECK("clave sargable en cualquier posicion del AND",
              r.ok && r.used_index && r.row_count == 1);
    }

    {
        const sql::QueryResult r = run_default(
            "SELECT id FROM estudiantes WHERE id = 7 AND (edad > 20 OR activo);");
        CHECK("OR en parentesis evita el indice", r.ok && !r.used_index && r.row_count == 1);
    }

    {
        const sql::QueryResult r =
            run_default("SELECT id FROM estudiantes WHERE id = 7 AND edad = 99;");
        CHECK("filtro posterior al indice descarta la fila",
              r.ok && r.used_index && r.row_count == 0);
    }

    {
        sql::QueryOptions scan_options = options;
        scan_options.allow_index = false;
        const sql::QueryResult indexed =
            run_default("SELECT id, nombre FROM estudiantes WHERE id = 7;");
        const sql::QueryResult scanned =
            run("SELECT id, nombre FROM estudiantes WHERE id = 7;", scan_options);
        CHECK("indice y scan dan las mismas filas",
              indexed.ok && scanned.ok && sameRows(indexed, scanned));
        CHECK("scan forzado no reporta indice", scanned.ok && !scanned.used_index);
    }

    {
        const sql::QueryResult r =
            run_default("SELECT id FROM estudiantes WHERE 1 / 0 = 1;");
        CHECK("division por cero es error de ejecucion",
              !r.ok && r.stage == sql::ErrorStage::Execution);
        CHECK("division por cero reporta el motivo",
              r.error.find("division por cero") != std::string::npos);
    }

    {
        const sql::QueryResult r = run_default(
            "SELECT id FROM estudiantes WHERE id = 9223372036854775807;");
        CHECK("literal fuera de int32 no usa indice ni rompe", r.ok && r.row_count == 0);
    }

    {
        const sql::QueryResult r = run_default("SELECT * FROM estudiantes;");
        CHECK("SELECT sin WHERE escanea todo", r.ok && r.row_count == 20);
        CHECK("SELECT sin WHERE no usa indice", !r.used_index);
    }

    {
        sql::QueryOptions missing = options;
        missing.data_dir = (temp.path / "vacio").string();
        const sql::QueryResult r =
            run("SELECT id FROM estudiantes WHERE id = 1;", missing);
        CHECK("heap ausente es error de ejecucion",
              !r.ok && r.stage == sql::ErrorStage::Execution);
        const std::string text = sql::formatResult(r);
        CHECK("formato de error incluye etapa y mensaje",
              text.find("ERROR [ejecucion]") != std::string::npos &&
              text.find("heap") != std::string::npos);
    }

    // --- INSERT ---
    {
        auto insert = [&](const std::string& sql) {
            const sql::StatementCompileResult compiled = sql::compileStatement(sql, catalog);
            if (!compiled.ok) return sql::QueryResult{};
            return executor.executeInsert(compiled.stmt.insert, catalog);
        };
        const sql::QueryResult ins =
            insert("INSERT INTO estudiantes VALUES (500, 'Nueva', 21, 15, TRUE);");
        CHECK("INSERT inserta una fila", ins.ok && ins.row_count == 1);

        const sql::QueryResult by_key = run_default("SELECT * FROM estudiantes WHERE id = 500;");
        CHECK("la fila insertada se encuentra por indice",
              by_key.ok && by_key.used_index && by_key.row_count == 1 &&
              textIs(at(by_key, 0, 1), "Nueva") &&
              at(by_key, 0, 3).type == sql::DataType::Float && boolIs(at(by_key, 0, 4), true));
        const sql::QueryResult scan = run_default("SELECT id FROM estudiantes WHERE edad = 21;");
        bool seen = false;
        for (size_t i = 0; scan.ok && i < scan.rows.size(); ++i) seen |= intIs(at(scan, i, 0), 500);
        CHECK("la fila insertada aparece en el full scan", seen);

        const sql::QueryResult dup =
            insert("INSERT INTO estudiantes VALUES (500, 'Otra', 30, 10, FALSE);");
        CHECK("PK duplicada se rechaza", !dup.ok && dup.error.find("duplicada") != std::string::npos);
        CHECK("la PK duplicada no escribio nada",
              run_default("SELECT * FROM estudiantes WHERE nombre = 'Otra';").row_count == 0);

        const sql::QueryResult big = insert("INSERT INTO cursos VALUES (3000000000, 'X', 1);");
        CHECK("INT fuera de rango se rechaza", !big.ok);

        // Persistencia: otro QueryExecutor reabre los archivos desde cero.
        const sql::QueryResult reopened = run(
            "SELECT nombre FROM estudiantes WHERE id = 500;", options);
        CHECK("la fila sigue al reabrir los archivos",
              reopened.ok && reopened.row_count == 1 && textIs(at(reopened, 0, 0), "Nueva"));
    }

    // --- DELETE ---
    {
        auto statement = [&](const std::string& sql) {
            return sql::compileStatement(sql, catalog);
        };
        auto del = [&](const std::string& sql) {
            const sql::StatementCompileResult compiled = statement(sql);
            if (!compiled.ok) return sql::QueryResult{};
            return executor.executeDelete(compiled.stmt.del, catalog);
        };
        auto count = [&](const std::string& sql) { return run_default(sql).row_count; };

        const sql::QueryResult by_key = del("DELETE FROM estudiantes WHERE id = 7;");
        CHECK("DELETE por PK usa el indice y borra 1", by_key.ok && by_key.used_index &&
              by_key.row_count == 1);
        CHECK("la fila borrada no esta por indice",
              count("SELECT * FROM estudiantes WHERE id = 7;") == 0);
        CHECK("la fila borrada no esta en el scan",
              count("SELECT * FROM estudiantes WHERE nombre = 'Est7';") == 0);
        CHECK("DELETE de una PK ya borrada borra 0",
              del("DELETE FROM estudiantes WHERE id = 7;").row_count == 0);

        const std::size_t before = count("SELECT id FROM estudiantes;");
        const std::size_t matching = count("SELECT id FROM estudiantes WHERE edad < 25;");
        const sql::QueryResult by_scan = del("DELETE FROM estudiantes WHERE edad < 25;");
        CHECK("DELETE por columna sin indice hace full scan", by_scan.ok &&
              !by_scan.used_index && by_scan.row_count == matching && matching > 0);
        CHECK("quedan las filas que no cumplian",
              count("SELECT id FROM estudiantes;") == before - matching &&
              count("SELECT id FROM estudiantes WHERE edad < 25;") == 0);
        CHECK("el indice tampoco tiene las borradas (id 1, edad 18)",
              count("SELECT id FROM estudiantes WHERE id = 1;") == 0);

        const sql::StatementCompileResult reinsert =
            statement("INSERT INTO estudiantes VALUES (7, 'Vuelve', 40, 12, TRUE);");
        CHECK("se puede reinsertar una PK borrada",
              reinsert.ok && executor.executeInsert(reinsert.stmt.insert, catalog).ok &&
              count("SELECT * FROM estudiantes WHERE id = 7;") == 1);

        const sql::QueryResult all = del("DELETE FROM cursos;");
        CHECK("DELETE sin WHERE vacia la tabla",
              all.ok && all.row_count == 20 && count("SELECT * FROM cursos;") == 0);
        CHECK("DELETE sobre tabla vacia borra 0", del("DELETE FROM cursos;").row_count == 0);

        // Persistencia: un QueryExecutor nuevo reabre los archivos.
        CHECK("el borrado persiste al reabrir",
              run("SELECT * FROM cursos;", options).row_count == 0 &&
              run("SELECT * FROM estudiantes WHERE edad < 25;", options).row_count == 0);
    }

    std::cout << "Resumen: " << passed << " OK, " << failed << " FAIL\n";
    return failed == 0 ? 0 : 1;
}
