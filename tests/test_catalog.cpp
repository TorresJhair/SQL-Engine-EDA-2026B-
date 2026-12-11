#include "semantic_analyzer/catalog.hpp"

#include <cstdio>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
int passed = 0;
int failed = 0;

#define CHECK(name, condition) do { \
    if (condition) { ++passed; std::cout << "[OK]   " << name << '\n'; } \
    else { ++failed; std::cout << "[FAIL] " << name << " (linea " << __LINE__ << ")\n"; } \
} while (false)
}  // namespace

int main() {
    using sql::DataType;

    // Esquema en memoria.
    const sql::Catalog c = sql::defaultSchema();
    CHECK("3 tablas en el esquema por defecto", c.size() == 3);

    const std::vector<const sql::Table*> tables = c.tables();
    CHECK("tables() devuelve las 3 tablas en orden determinista",
          tables.size() == 3 && tables[0]->name == "cursos" &&
          tables[1]->name == "estudiantes" && tables[2]->name == "matriculas");

    const sql::Table* est = c.find("estudiantes");
    CHECK("tabla estudiantes existe", est != nullptr);
    CHECK("tabla inexistente da nullptr", c.find("profesores") == nullptr);

    if (est) {
        CHECK("estudiantes tiene 5 columnas", est->columns.size() == 5);
        const sql::Column* edad = est->find("edad");
        CHECK("columna edad es INT", edad && edad->type == DataType::Int);
        const sql::Column* promedio = est->find("promedio");
        CHECK("columna promedio es FLOAT", promedio && promedio->type == DataType::Float);
        const sql::Column* activo = est->find("activo");
        CHECK("columna activo es BOOLEAN", activo && activo->type == DataType::Boolean);
        CHECK("id es PK en ordinal 0", est->columns[0].name == "id" &&
              est->columns[0].pk && est->columns[0].ordinal == 0);
        CHECK("orden ordinal preservado (nombre en 1)", est->columns[1].name == "nombre");
        CHECK("columna inexistente da nullptr", est->find("telefono") == nullptr);
        CHECK("rutas fisicas derivadas", est->heap_path == "data/estudiantes.db" &&
              est->index_path == "index/estudiantes.db");
        CHECK("PK define key_ordinal y keyColumn", est->key_ordinal == 0 &&
              est->keyColumn() && est->keyColumn()->name == "id");
        CHECK("tabla case-insensitive", c.find("ESTUDIANTES") == est &&
              c.find("Estudiantes") == est);
        CHECK("columna case-insensitive", est->find("EDAD") &&
              est->find("EDAD")->ordinal == 2 && est->find("Edad") == est->find("edad"));
        CHECK("esquema por defecto consistente", c.validate().empty());
    }

    {
        const sql::CatalogManager alias = sql::defaultSchema();
        CHECK("alias CatalogManager disponible", alias.size() == 3);
    }

    {
        sql::Catalog c2;
        c2.addColumn("t", "nombre", DataType::Varchar);
        c2.addColumn("t", "id", DataType::Int, true);
        const sql::Table* t = c2.find("T");
        CHECK("PK no primera define key_ordinal", t && t->key_ordinal == 1 &&
              t->keyColumn() && t->keyColumn()->name == "id");
        CHECK("rutas fisicas derivadas en minusculas", t &&
              t->heap_path == "data/t.db" && t->index_path == "index/t.db");
        CHECK("esquema con PK no primera es valido", c2.validate().empty());
    }
    {
        sql::Catalog c3;
        c3.addColumn("sin_pk", "a", DataType::Int);
        const sql::Table* t = c3.find("sin_pk");
        CHECK("tabla sin PK no tiene indice", t && t->key_ordinal == -1 &&
              t->keyColumn() == nullptr && c3.validate().empty());
    }
    {
        sql::Catalog c4;
        c4.addColumn("doble", "a", DataType::Int, true);
        c4.addColumn("doble", "b", DataType::Int, true);
        CHECK("dos PK hacen inconsistente el esquema", !c4.validate().empty());
    }

    // Carga desde CSV temporal.
    const std::string path = "catalog_test_tmp.csv";
    {
        std::ofstream f(path);
        f << "# comentario\n\n";
        f << "Ventas,ID,INT,pk\n";
        f << "Ventas,Monto,FLOAT\n";
        f << "Ventas,Cliente,VARCHAR\n";
    }
    const sql::Catalog csv = sql::loadCsv(path);
    const sql::Table* ventas = csv.find("ventas");
    CHECK("CSV: tabla ventas cargada", ventas != nullptr);
    if (ventas) {
        CHECK("CSV: 3 columnas", ventas->columns.size() == 3);
        CHECK("CSV: monto es FLOAT", ventas->find("monto") &&
              ventas->find("monto")->type == DataType::Float);
        CHECK("CSV: id es PK", ventas->find("id") && ventas->find("id")->pk);
        CHECK("CSV: resolucion case-insensitive", csv.find("VENTAS") == ventas &&
              ventas->find("MONTO") != nullptr);
        CHECK("CSV: nombre canonico preservado", ventas->name == "Ventas" &&
              ventas->columns[0].name == "ID");
        CHECK("CSV: key_ordinal y ruta heap", ventas->key_ordinal == 0 &&
              ventas->heap_path == "data/ventas.db");
        CHECK("CSV: esquema consistente", csv.validate().empty());
    }
    std::remove(path.c_str());

    {
        const std::string bad = "catalog_bad_tmp.csv";
        {
            std::ofstream f(bad);
            f << "t,nombre,VARCHAR,pk\n";
        }
        bool threw = false;
        try {
            (void)sql::loadCsv(bad);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        CHECK("CSV: PK no INT rechazada", threw);
        std::remove(bad.c_str());
    }

    {
        // saveCsv -> loadCsv conserva tablas, columnas, tipos y PK.
        const std::string saved = "catalog_save_tmp.csv";
        sql::saveCsv(sql::defaultSchema(), saved);
        const sql::Catalog back = sql::loadCsv(saved);
        const sql::Table* t = back.find("estudiantes");
        CHECK("saveCsv: 3 tablas al recargar", back.size() == 3);
        CHECK("saveCsv: columnas, tipos y PK preservados", t && t->columns.size() == 5 &&
              t->key_ordinal == 0 && t->columns[3].type == DataType::Float &&
              t->columns[4].type == DataType::Boolean);
        CHECK("saveCsv: no deja el temporal", !std::ifstream(saved + ".tmp").good());
        std::remove(saved.c_str());

        sql::saveCsv(sql::Catalog{}, saved);
        CHECK("saveCsv: catalogo vacio se recarga vacio", sql::loadCsv(saved).size() == 0);
        std::remove(saved.c_str());
    }

    // Tipo desde nombre (case-insensitive).
    CHECK("dataTypeFromName varchar", sql::dataTypeFromName("varchar") == DataType::Varchar);
    CHECK("dataTypeFromName desconocido", sql::dataTypeFromName("blob") == DataType::Unknown);

    std::cout << "Resumen: " << passed << " OK, " << failed << " FAIL\n";
    return failed == 0 ? 0 : 1;
}
