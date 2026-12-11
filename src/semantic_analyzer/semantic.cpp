#include "semantic_analyzer/semantic.hpp"

#include <algorithm>
#include <cctype>
#include <unordered_set>

namespace sql {
namespace {

bool isNumeric(DataType t) { return t == DataType::Int || t == DataType::Float; }

// Simbolo legible de un operador para los mensajes y la impresion del AST.
const char* opSymbol(TokenType op) {
    switch (op) {
        case TokenType::PLUS:          return "+";
        case TokenType::MINUS:         return "-";
        case TokenType::STAR:          return "*";
        case TokenType::SLASH:         return "/";
        case TokenType::EQUAL:         return "=";
        case TokenType::NOT_EQUAL:     return "<>";
        case TokenType::LESS:          return "<";
        case TokenType::GREATER:       return ">";
        case TokenType::LESS_EQUAL:    return "<=";
        case TokenType::GREATER_EQUAL: return ">=";
        case TokenType::KEYWORD_AND:   return "AND";
        case TokenType::KEYWORD_OR:    return "OR";
        default:                       return "?";
    }
}

bool isArithmetic(TokenType op) {
    return op == TokenType::PLUS || op == TokenType::MINUS ||
           op == TokenType::STAR || op == TokenType::SLASH;
}
bool isEquality(TokenType op) {
    return op == TokenType::EQUAL || op == TokenType::NOT_EQUAL;
}
bool isOrdering(TokenType op) {
    return op == TokenType::LESS || op == TokenType::GREATER ||
           op == TokenType::LESS_EQUAL || op == TokenType::GREATER_EQUAL;
}

class Analyzer {
public:
    Analyzer(const Table& table, std::vector<SemDiag>& diags) : table_(table), diags_(diags) {}

    // Verifica tipos de un nodo del WHERE, lo decora con su tipo inferido y lo devuelve.
    // Unknown significa "ya se reporto un error aqui": no se encadenan mas errores.
    DataType check(const std::shared_ptr<AstNode>& node) {
        if (!node) return DataType::Unknown;
        DataType result = DataType::Unknown;
        switch (node->kind) {
            case AstNode::Kind::IntLit:    result = DataType::Int; break;
            case AstNode::Kind::FloatLit:  result = DataType::Float; break;
            case AstNode::Kind::StringLit: result = DataType::Varchar; break;
            case AstNode::Kind::BoolLit:   result = DataType::Boolean; break;
            case AstNode::Kind::Column: {
                const Column* col = table_.find(node->lexeme);
                if (!col) {
                    error(node, "la columna '" + node->lexeme + "' no pertenece a la tabla '" +
                                    table_.name + "'");
                } else {
                    result = col->type;
                    node->ordinal = col->ordinal;
                }
                break;
            }
            case AstNode::Kind::Unary: {  // negacion unaria
                const DataType t = check(node->left);
                if (t == DataType::Unknown) break;
                if (!isNumeric(t)) {
                    error(node, "el operando de '-' unario debe ser numerico, es " +
                                    std::string(dataTypeName(t)));
                } else {
                    result = t;
                }
                break;
            }
            case AstNode::Kind::Binary:
                result = checkBinary(node);
                break;
        }
        node->type = result;
        return result;
    }

private:
    const Table& table_;
    std::vector<SemDiag>& diags_;

    void error(const std::shared_ptr<AstNode>& at, const std::string& msg) {
        diags_.push_back({msg, at->line, at->column, false});
    }

    DataType checkBinary(const std::shared_ptr<AstNode>& node) {
        const DataType l = check(node->left);
        const DataType r = check(node->right);
        const TokenType op = node->op;
        if (l == DataType::Unknown || r == DataType::Unknown) return DataType::Unknown;

        if (isArithmetic(op)) {
            if (isNumeric(l) && isNumeric(r)) {
                return (l == DataType::Float || r == DataType::Float) ? DataType::Float
                                                                      : DataType::Int;
            }
            error(node, std::string("los operandos de '") + opSymbol(op) +
                            "' deben ser numericos, son " + dataTypeName(l) + " y " +
                            dataTypeName(r));
            return DataType::Unknown;
        }
        if (isEquality(op)) {
            const bool ok = (isNumeric(l) && isNumeric(r)) || (l == r);  // num-num, o tipos iguales
            if (!ok) {
                error(node, std::string("no se puede comparar ") + dataTypeName(l) + " con " +
                                dataTypeName(r) + " usando '" + opSymbol(op) + "'");
                return DataType::Unknown;
            }
            return DataType::Boolean;
        }
        if (isOrdering(op)) {
            if (isNumeric(l) && isNumeric(r)) return DataType::Boolean;
            error(node, std::string("el orden '") + opSymbol(op) +
                            "' requiere operandos numericos, son " + dataTypeName(l) + " y " +
                            dataTypeName(r));
            return DataType::Unknown;
        }
        // Logicos AND / OR.
        if (l == DataType::Boolean && r == DataType::Boolean) return DataType::Boolean;
        error(node, std::string("los operandos de '") + opSymbol(op) +
                        "' deben ser BOOLEAN, son " + dataTypeName(l) + " y " + dataTypeName(r));
        return DataType::Unknown;
    }
};

void printNode(const std::shared_ptr<AstNode>& node, int indent, std::ostream& out) {
    if (!node) return;
    for (int i = 0; i < indent; ++i) out << "  ";
    switch (node->kind) {
        case AstNode::Kind::Column:    out << "Column " << node->lexeme; break;
        case AstNode::Kind::IntLit:    out << "IntLit " << node->lexeme; break;
        case AstNode::Kind::FloatLit:  out << "FloatLit " << node->lexeme; break;
        case AstNode::Kind::StringLit: out << "StringLit " << node->lexeme; break;
        case AstNode::Kind::BoolLit:   out << "BoolLit " << node->lexeme; break;
        case AstNode::Kind::Unary:     out << "Unary -"; break;
        case AstNode::Kind::Binary:    out << "Binary " << opSymbol(node->op); break;
    }
    out << " [" << dataTypeName(node->type);
    if (node->kind == AstNode::Kind::Column && node->ordinal >= 0) {
        out << ", #" << node->ordinal;
    }
    out << "]\n";
    printNode(node->left, indent + 1, out);
    printNode(node->right, indent + 1, out);
}

}  // namespace

SemResult analyze(SelectStmt stmt, const Catalog& catalog) {
    SemResult result;

    // 1. Existencia de la tabla (FROM).
    const Table* table = catalog.find(stmt.table);
    if (!table) {
        result.diagnostics.push_back({"la tabla '" + stmt.table + "' no existe en el catalogo",
                                      stmt.table_line, stmt.table_column, false});
        result.stmt = std::move(stmt);
        result.ok = false;
        return result;
    }
    stmt.table = table->name;  // nombre canonico tras resolver sin distinguir mayusculas

    // 2. Proyeccion: expansion de `*` o resolucion de columnas + duplicados.
    if (stmt.select_all) {
        stmt.projection.clear();
        for (const Column& c : table->columns) {
            stmt.projection.push_back(
                {c.name, stmt.table_line, stmt.table_column, c.type, true, c.ordinal});
        }
    } else {
        std::unordered_set<std::string> seen;
        for (ProjItem& item : stmt.projection) {
            const Column* col = table->find(item.name);
            if (!col) {
                result.diagnostics.push_back({"la columna '" + item.name +
                                                  "' no pertenece a la tabla '" + table->name + "'",
                                              item.line, item.column, false});
                continue;
            }
            item.name = col->name;  // nombre canonico
            item.type = col->type;
            item.ordinal = col->ordinal;
            if (!seen.insert(item.name).second) {
                result.diagnostics.push_back({"columna '" + item.name +
                                                  "' repetida en la proyeccion",
                                              item.line, item.column, true});  // advertencia
            }
        }
    }

    // 3. WHERE: verificacion de tipos; la condicion completa debe ser BOOLEAN.
    if (stmt.where) {
        Analyzer analyzer(*table, result.diagnostics);
        const DataType t = analyzer.check(stmt.where);
        if (t != DataType::Boolean && t != DataType::Unknown) {
            result.diagnostics.push_back({"la condicion WHERE debe ser BOOLEAN, es " +
                                              std::string(dataTypeName(t)),
                                          stmt.where->line, stmt.where->column, false});
        }
    }

    bool has_error = false;
    for (const SemDiag& d : result.diagnostics) {
        if (!d.warning) has_error = true;
    }
    result.ok = !has_error;
    result.stmt = std::move(stmt);
    return result;
}

namespace {

bool hasColumnRef(const std::shared_ptr<AstNode>& node) {
    if (!node) return false;
    return node->kind == AstNode::Kind::Column || hasColumnRef(node->left) ||
           hasColumnRef(node->right);
}

bool hasError(const std::vector<SemDiag>& diags) {
    return std::any_of(diags.begin(), diags.end(), [](const SemDiag& d) { return !d.warning; });
}

void analyzeInsert(InsertStmt& stmt, const Catalog& catalog, std::vector<SemDiag>& diags) {
    const Table* table = catalog.find(stmt.table);
    if (!table) {
        diags.push_back({"la tabla '" + stmt.table + "' no existe en el catalogo",
                         stmt.table_line, stmt.table_column, false});
        return;
    }
    stmt.table = table->name;
    if (stmt.values.size() != table->columns.size()) {
        diags.push_back({"la tabla '" + table->name + "' tiene " +
                             std::to_string(table->columns.size()) + " columnas y se dieron " +
                             std::to_string(stmt.values.size()) + " valores",
                         stmt.table_line, stmt.table_column, false});
        return;
    }
    Analyzer analyzer(*table, diags);
    for (std::size_t i = 0; i < stmt.values.size(); ++i) {
        const std::shared_ptr<AstNode>& value = stmt.values[i];
        const Column& column = table->columns[i];
        if (hasColumnRef(value)) {
            diags.push_back({"VALUES solo admite constantes (columna '" + column.name + "')",
                             value->line, value->column, false});
            continue;
        }
        const DataType t = analyzer.check(value);
        if (t == DataType::Unknown) continue;  // ya reportado
        const bool ok = t == column.type ||
                        (column.type == DataType::Float && t == DataType::Int);
        if (!ok) {
            diags.push_back({"la columna '" + column.name + "' es " +
                                 dataTypeName(column.type) + " y el valor es " +
                                 dataTypeName(t),
                             value->line, value->column, false});
        }
    }
}

void analyzeCreateTable(CreateTableStmt& stmt, const Catalog& catalog,
                        std::vector<SemDiag>& diags) {
    if (catalog.find(stmt.table)) {
        diags.push_back({"la tabla '" + stmt.table + "' ya existe", stmt.table_line,
                         stmt.table_column, false});
        return;
    }
    std::unordered_set<std::string> seen;
    int pk_count = 0;
    for (ColumnDef& def : stmt.columns) {
        std::string lower = def.name;
        for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (!seen.insert(lower).second) {
            diags.push_back({"columna '" + def.name + "' repetida", def.line, def.column, false});
        }
        def.type = dataTypeFromName(def.type_name);
        if (def.type == DataType::Unknown) {
            diags.push_back({"tipo desconocido '" + def.type_name +
                                 "' (use INT, FLOAT, VARCHAR o BOOLEAN)",
                             def.line, def.column, false});
        }
        if (def.pk) {
            ++pk_count;
            if (def.type != DataType::Int && def.type != DataType::Unknown) {
                diags.push_back({"la PK '" + def.name + "' debe ser INT para usar el indice",
                                 def.line, def.column, false});
            }
        }
    }
    if (pk_count > 1) {
        diags.push_back({"la tabla '" + stmt.table + "' tiene mas de una PRIMARY KEY",
                         stmt.table_line, stmt.table_column, false});
    }
}

}  // namespace

StatementResult analyzeStatement(Statement stmt, const Catalog& catalog) {
    StatementResult result;
    switch (stmt.kind) {
        case Statement::Kind::Select: {
            SemResult sem = analyze(std::move(stmt.select), catalog);
            stmt.select = std::move(sem.stmt);
            result.diagnostics = std::move(sem.diagnostics);
            break;
        }
        case Statement::Kind::Insert:
            analyzeInsert(stmt.insert, catalog, result.diagnostics);
            break;
        case Statement::Kind::CreateTable:
            analyzeCreateTable(stmt.create_table, catalog, result.diagnostics);
            break;
        case Statement::Kind::Delete: {
            // Mismas reglas que el WHERE de un SELECT: se analiza como `SELECT * FROM t WHERE`.
            SelectStmt as_select;
            as_select.select_all = true;
            as_select.table = stmt.del.table;
            as_select.table_line = stmt.del.table_line;
            as_select.table_column = stmt.del.table_column;
            as_select.where = stmt.del.where;
            SemResult sem = analyze(std::move(as_select), catalog);
            stmt.del.table = sem.stmt.table;  // nombre canonico
            stmt.del.where = std::move(sem.stmt.where);
            result.diagnostics = std::move(sem.diagnostics);
            break;
        }
        case Statement::Kind::CreateDatabase:
        case Statement::Kind::Use:
            break;
    }
    result.ok = !hasError(result.diagnostics);
    result.stmt = std::move(stmt);
    return result;
}

void printDecoratedAst(const SelectStmt& stmt, std::ostream& out) {
    out << "SelectStmt\n";
    out << "  proyeccion" << (stmt.select_all ? " (SELECT * expandido)" : "") << ":\n";
    for (const ProjItem& item : stmt.projection) {
        out << "    " << item.name << " [" << dataTypeName(item.type) << ", #" << item.ordinal
            << "]\n";
    }
    out << "  from: " << stmt.table << "\n";
    if (stmt.where) {
        out << "  where:\n";
        printNode(stmt.where, 2, out);
    } else {
        out << "  where: (ninguno)\n";
    }
}

}  // namespace sql
