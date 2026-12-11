#pragma once

#include "lexer/token.hpp"
#include "semantic_analyzer/catalog.hpp"

#include <memory>
#include <string>
#include <vector>

namespace sql {

// Nodo del Arbol de Sintaxis Abstracta para expresiones y condiciones del WHERE.
// Queda "decorado" por el analizador semantico con el tipo inferido (campo type) y, si es
// una columna resuelta, con su ordinal en la tabla (campo ordinal).
// En Binary, op distingue aritmetico (+ - * /), comparacion (= <> < > <= >=) y
// logico (AND, OR). Unary representa la negacion unaria (-) sobre left.
struct AstNode {
    enum class Kind { Column, IntLit, FloatLit, StringLit, BoolLit, Unary, Binary };

    Kind kind;
    std::string lexeme;                 // nombre de columna o texto del literal
    TokenType op = TokenType::END_OF_FILE;
    DataType type = DataType::Unknown;  // decoracion: tipo inferido
    int ordinal = -1;                   // decoracion: ordinal de la columna resuelta
    int line = 1;
    int column = 1;
    std::shared_ptr<AstNode> left;
    std::shared_ptr<AstNode> right;
};

// Item de la lista de proyeccion. Tras el analisis, type y ordinal quedan resueltos y, si
// vino de `SELECT *`, star_expanded es true.
struct ProjItem {
    std::string name;
    int line = 1;
    int column = 1;
    DataType type = DataType::Unknown;
    bool star_expanded = false;
    int ordinal = -1;                    // decoracion: ordinal en la tabla
};

// Raiz del AST de una sentencia SELECT.
struct SelectStmt {
    bool select_all = false;             // true antes de expandir `*`
    std::vector<ProjItem> projection;    // tras el analisis, `*` queda expandido aqui
    std::string table;
    int table_line = 1;
    int table_column = 1;
    std::shared_ptr<AstNode> where;      // nulo si no hay clausula WHERE
};

// INSERT INTO tabla VALUES (v1, ..., vn); cada valor es una expresion constante. Tras el
// analisis, cada nodo queda decorado con su tipo y hay un valor por columna, en orden.
struct InsertStmt {
    std::string table;
    int table_line = 1;
    int table_column = 1;
    std::vector<std::shared_ptr<AstNode>> values;
};

// DELETE FROM tabla [WHERE condicion]; where nulo = borrar todas las filas.
struct DeleteStmt {
    std::string table;
    int table_line = 1;
    int table_column = 1;
    std::shared_ptr<AstNode> where;
};

// Columna declarada en CREATE TABLE. `type_name` es el texto tal como se escribio; el
// semantico lo resuelve en `type`.
struct ColumnDef {
    std::string name;
    std::string type_name;
    DataType type = DataType::Unknown;
    bool pk = false;
    int line = 1;
    int column = 1;
};

struct CreateTableStmt {
    std::string table;
    int table_line = 1;
    int table_column = 1;
    std::vector<ColumnDef> columns;
};

// Raiz del AST de cualquier sentencia. Solo el campo que corresponde a `kind` es valido;
// `name` es la base de datos de CREATE DATABASE y de USE.
struct Statement {
    enum class Kind { Select, Insert, CreateTable, CreateDatabase, Use, Delete };

    Kind kind = Kind::Select;
    SelectStmt select;
    InsertStmt insert;
    DeleteStmt del;  // `delete` es palabra reservada de C++
    CreateTableStmt create_table;
    std::string name;
    int name_line = 1;
    int name_column = 1;
};

}  // namespace sql
