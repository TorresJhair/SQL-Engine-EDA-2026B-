#include "semantic_analyzer/catalog.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace sql {

namespace {

std::string toLower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    const size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

}  // namespace

const char* dataTypeName(DataType t) {
    switch (t) {
        case DataType::Int:     return "INT";
        case DataType::Float:   return "FLOAT";
        case DataType::Varchar: return "VARCHAR";
        case DataType::Boolean: return "BOOLEAN";
        case DataType::Unknown: return "UNKNOWN";
    }
    return "UNKNOWN";
}

DataType dataTypeFromName(const std::string& name) {
    std::string upper;
    upper.reserve(name.size());
    for (char c : name) upper += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (upper == "INT") return DataType::Int;
    if (upper == "FLOAT") return DataType::Float;
    if (upper == "VARCHAR") return DataType::Varchar;
    if (upper == "BOOLEAN") return DataType::Boolean;
    return DataType::Unknown;
}

const Column* Table::find(const std::string& column) const {
    const auto it = by_name.find(toLower(column));
    return it == by_name.end() ? nullptr : &columns[static_cast<size_t>(it->second)];
}

const Column* Table::keyColumn() const {
    if (key_ordinal < 0 || static_cast<size_t>(key_ordinal) >= columns.size()) return nullptr;
    return &columns[static_cast<size_t>(key_ordinal)];
}

void Catalog::addColumn(const std::string& table, const std::string& column, DataType type,
                        bool pk) {
    const std::string table_key = toLower(table);
    Table& t = tables_[table_key];
    if (t.name.empty()) {
        t.name = table;
        t.heap_path = "data/" + table_key + ".db";
        t.index_path = "index/" + table_key + ".db";
    }
    const std::string column_key = toLower(column);
    if (t.by_name.count(column_key)) return;  // columna duplicada: se conserva la primera
    const int ordinal = static_cast<int>(t.columns.size());
    t.by_name[column_key] = ordinal;
    t.columns.push_back(Column{column, ordinal, type, pk});
    if (pk && t.key_ordinal < 0) t.key_ordinal = ordinal;
}

const Table* Catalog::find(const std::string& table) const {
    const auto it = tables_.find(toLower(table));
    return it == tables_.end() ? nullptr : &it->second;
}

std::vector<const Table*> Catalog::tables() const {
    std::vector<const Table*> out;
    out.reserve(tables_.size());
    for (const auto& entry : tables_) out.push_back(&entry.second);
    std::sort(out.begin(), out.end(), [](const Table* a, const Table* b) {
        return toLower(a->name) < toLower(b->name);
    });
    return out;
}

std::vector<std::string> Catalog::validate() const {
    std::vector<std::string> problems;
    for (const auto& entry : tables_) {
        const Table& t = entry.second;
        int pk_count = 0;
        for (const Column& c : t.columns) {
            if (c.pk) ++pk_count;
        }
        if (pk_count > 1) {
            problems.push_back("tabla '" + t.name + "': mas de una columna PK");
        }
        if (t.key_ordinal >= 0) {
            if (static_cast<size_t>(t.key_ordinal) >= t.columns.size()) {
                problems.push_back("tabla '" + t.name + "': key_ordinal fuera de rango");
            } else {
                const Column& k = t.columns[static_cast<size_t>(t.key_ordinal)];
                if (!k.pk) {
                    problems.push_back("tabla '" + t.name +
                                       "': key_ordinal no corresponde a una columna PK");
                } else if (k.type != DataType::Int) {
                    problems.push_back("tabla '" + t.name + "': la PK '" + k.name +
                                       "' debe ser INT para usar el indice");
                }
            }
        }
    }
    std::sort(problems.begin(), problems.end());
    return problems;
}

Catalog loadCsv(const std::string& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("No se pudo abrir el catalogo: " + path);

    Catalog catalog;
    std::string line;
    int lineno = 0;
    while (std::getline(file, line)) {
        ++lineno;
        const std::string row = trim(line);
        if (row.empty() || row[0] == '#') continue;

        std::stringstream ss(row);
        std::string table, column, type, pk;
        std::getline(ss, table, ',');
        std::getline(ss, column, ',');
        std::getline(ss, type, ',');
        std::getline(ss, pk, ',');
        table = trim(table);
        column = trim(column);
        type = trim(type);
        pk = trim(pk);
        if (table.empty() || column.empty() || type.empty()) {
            throw std::runtime_error("Fila invalida en el catalogo (linea " +
                                     std::to_string(lineno) + "): " + row);
        }
        const DataType dt = dataTypeFromName(type);
        if (dt == DataType::Unknown) {
            throw std::runtime_error("Tipo desconocido '" + type + "' en el catalogo (linea " +
                                     std::to_string(lineno) + ")");
        }
        const bool is_pk = (pk == "1" || pk == "true" || pk == "TRUE" || pk == "pk");
        catalog.addColumn(table, column, dt, is_pk);
    }
    const std::vector<std::string> problems = catalog.validate();
    if (!problems.empty()) {
        throw std::runtime_error("Catalogo inconsistente: " + problems.front());
    }
    return catalog;
}

void saveCsv(const Catalog& catalog, const std::string& path) {
    const std::string tmp = path + ".tmp";
    {
        std::ofstream file(tmp, std::ios::trunc);
        if (!file) throw std::runtime_error("No se pudo escribir el catalogo: " + tmp);
        file << "# Catalogo del sistema: tabla,columna,tipo[,pk]\n";
        for (const Table* t : catalog.tables()) {
            for (const Column& c : t->columns) {
                file << t->name << ',' << c.name << ',' << dataTypeName(c.type)
                     << (c.pk ? ",pk" : "") << '\n';
            }
        }
        file.flush();
        if (!file) throw std::runtime_error("No se pudo escribir el catalogo: " + tmp);
    }
    std::error_code error;
    std::filesystem::rename(tmp, path, error);
    if (error) {
        throw std::runtime_error("No se pudo reemplazar el catalogo " + path + ": " +
                                 error.message());
    }
}

Catalog defaultSchema() {
    Catalog c;
    c.addColumn("estudiantes", "id", DataType::Int, true);
    c.addColumn("estudiantes", "nombre", DataType::Varchar);
    c.addColumn("estudiantes", "edad", DataType::Int);
    c.addColumn("estudiantes", "promedio", DataType::Float);
    c.addColumn("estudiantes", "activo", DataType::Boolean);

    c.addColumn("cursos", "id", DataType::Int, true);
    c.addColumn("cursos", "titulo", DataType::Varchar);
    c.addColumn("cursos", "creditos", DataType::Int);

    c.addColumn("matriculas", "id", DataType::Int, true);
    c.addColumn("matriculas", "estudiante_id", DataType::Int);
    c.addColumn("matriculas", "curso_id", DataType::Int);
    c.addColumn("matriculas", "nota", DataType::Float);
    return c;
}

}  // namespace sql
