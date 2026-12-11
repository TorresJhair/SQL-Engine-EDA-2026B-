#pragma once

#include <string>
#include <unordered_map>
#include <vector>

namespace sql {

// Tipos de dato que soporta el catalogo (Lab 6).
enum class DataType { Int, Float, Varchar, Boolean, Unknown };

const char* dataTypeName(DataType t);
// Convierte "INT"/"FLOAT"/"VARCHAR"/"BOOLEAN" (sin importar mayusculas) a DataType.
DataType dataTypeFromName(const std::string& name);

struct Column {
    std::string name;             // nombre canonico (como se registro)
    int ordinal = 0;              // posicion ordinal dentro de la tabla (0-based)
    DataType type = DataType::Unknown;
    bool pk = false;
};

struct Table {
    std::string name;
    // Rutas fisicas RELATIVAS; el StorageEngine las resuelve contra --data-dir.
    std::string heap_path;        // data/<tabla>.db
    std::string index_path;       // index/<tabla>.db
    int key_ordinal = -1;         // columna INT que cubre el B+ tree; -1 = sin indice
    std::vector<Column> columns;  // en orden ordinal
    std::unordered_map<std::string, int> by_name;  // nombre en minusculas -> indice

    // Busqueda case-insensitive: "Nombre", "nombre" y "NOMBRE" dan la misma columna.
    const Column* find(const std::string& column) const;
    // Columna clave del indice, o nullptr si la tabla no tiene clave.
    const Column* keyColumn() const;
};

// Tabla de Simbolos / Catalogo del sistema: metadatos de tablas y columnas.
// Consulta O(1) promedio por tabla (unordered_map) y por columna dentro de la tabla.
// Tanto los nombres de tabla como los de columna se resuelven sin distinguir mayusculas.
class Catalog {
public:
    // Agrega una columna a una tabla (la crea si no existe). El ordinal es el orden
    // de insercion. Ignora duplicados de columna (se queda con la primera). La primera
    // columna marcada pk queda como key_ordinal.
    void addColumn(const std::string& table, const std::string& column, DataType type,
                   bool pk = false);

    // Busqueda case-insensitive de tabla.
    const Table* find(const std::string& table) const;
    size_t size() const { return tables_.size(); }

    // Tablas en orden determinista (nombre en minusculas). El orden no depende del
    // unordered_map interno; lo usan el poblador y los informes.
    std::vector<const Table*> tables() const;

    // Consistencia del esquema: como mucho una PK por tabla y, si hay indice, que
    // key_ordinal apunte a una PK INT. Devuelve un mensaje por problema (vacio = valido).
    std::vector<std::string> validate() const;

private:
    std::unordered_map<std::string, Table> tables_;  // clave: nombre en minusculas
};

// Nombre que usa el enunciado del trabajo final; es el mismo tipo.
using CatalogManager = Catalog;

// Carga un catalogo desde un CSV con filas `tabla,columna,tipo[,pk]`. Lineas vacias y
// las que empiezan con '#' se ignoran; `pk` es 1/true si la columna es llave primaria.
// Lanza std::runtime_error si el archivo no abre, una fila esta mal formada o el
// esquema resultante es inconsistente (ver validate()).
Catalog loadCsv(const std::string& path);

// Guarda el catalogo en el mismo formato que lee loadCsv, para que el esquema sobreviva
// a un reinicio. Escribe a `path.tmp` y lo renombra: un corte a mitad no trunca el
// catalogo anterior. Lanza std::runtime_error si no puede escribir.
void saveCsv(const Catalog& catalog, const std::string& path);

// Esquema de prueba en memoria (3 tablas con tipos variados), usado por los tests y por
// el CLI cuando no se pasa --schema.
Catalog defaultSchema();

}  // namespace sql
