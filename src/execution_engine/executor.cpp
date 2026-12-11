#include "execution_engine/executor.hpp"

#include "execution_engine/evaluator.hpp"
#include "execution_engine/literal.hpp"
#include "execution_engine/storage_engine.hpp"

#include <chrono>
#include <cstdint>
#include <exception>
#include <limits>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace sql {
namespace {

QueryResult executionError(const std::string& message) {
    QueryResult result;
    result.stage = ErrorStage::Execution;
    result.error = message;
    return result;
}

bool containsOr(const std::shared_ptr<AstNode>& node) {
    if (!node) return false;
    if (node->kind == AstNode::Kind::Binary && node->op == TokenType::KEYWORD_OR) {
        return true;
    }
    return containsOr(node->left) || containsOr(node->right);
}

bool int32Literal(const AstNode& node, int32_t& out) {
    if (node.kind != AstNode::Kind::IntLit) return false;
    Scalar scalar;
    std::string error;
    if (!parseLiteral(node, scalar, error) || scalar.type != DataType::Int) return false;
    const int64_t value = std::get<int64_t>(scalar.value);
    if (value < std::numeric_limits<int32_t>::min() ||
        value > std::numeric_limits<int32_t>::max()) {
        return false;
    }
    out = static_cast<int32_t>(value);
    return true;
}

bool findKeyPredicate(const std::shared_ptr<AstNode>& node, int key_ordinal, int32_t& key) {
    if (!node) return false;
    if (node->kind == AstNode::Kind::Binary) {
        if (node->op == TokenType::KEYWORD_AND) {
            return findKeyPredicate(node->left, key_ordinal, key) ||
                   findKeyPredicate(node->right, key_ordinal, key);
        }
        if (node->op == TokenType::EQUAL) {
            if (node->left && node->left->kind == AstNode::Kind::Column &&
                node->left->ordinal == key_ordinal && node->right) {
                return int32Literal(*node->right, key);
            }
            if (node->right && node->right->kind == AstNode::Kind::Column &&
                node->right->ordinal == key_ordinal && node->left) {
                return int32Literal(*node->left, key);
            }
        }
    }
    return false;
}

bool project(const Tuple& tuple, const std::vector<ProjItem>& projection,
             std::vector<Scalar>& row, std::string& error) {
    row.clear();
    row.reserve(projection.size());
    for (const ProjItem& item : projection) {
        if (item.ordinal < 0 || static_cast<size_t>(item.ordinal) >= tuple.fieldCount()) {
            error = "ordinal de proyeccion fuera de la tupla";
            return false;
        }
        Scalar scalar;
        if (!fromValue(tuple.at(static_cast<size_t>(item.ordinal)), item.type, scalar,
                       error)) {
            error = "columna " + item.name + ": " + error;
            return false;
        }
        row.push_back(std::move(scalar));
    }
    return true;
}

}  // namespace

QueryExecutor::QueryExecutor(QueryOptions options) : options_(std::move(options)) {}

QueryResult QueryExecutor::execute(const SelectStmt& stmt, const Catalog& catalog) const {
    const auto start = std::chrono::steady_clock::now();
    QueryResult result;
    result.stage = ErrorStage::Execution;

    try {
        const Table* table = catalog.find(stmt.table);
        if (!table) {
            result.stage = ErrorStage::Semantic;
            result.error = "la tabla '" + stmt.table + "' no existe en el catalogo";
            return result;
        }

        TableScanner scanner(*table, options_.data_dir, options_.page_size);
        std::string error;
        if (!scanner.open(error)) return executionError(error);

        result.columns = stmt.projection;

        std::vector<Tuple> tuples;
        bool used_index = false;
        bool scanned = false;
        if (options_.allow_index && scanner.hasIndex() && table->key_ordinal >= 0 &&
            !containsOr(stmt.where)) {
            int32_t key = 0;
            if (findKeyPredicate(stmt.where, table->key_ordinal, key)) {
                if (scanner.scanByKey(key, tuples, error)) {
                    used_index = true;
                    scanned = true;
                } else if (!options_.fallback_to_scan) {
                    return executionError(error);
                } else if (!scanner.scanAll(tuples, error)) {
                    return executionError(error);
                } else {
                    scanned = true;
                }
            }
        }

        if (!scanned) {
            if (!scanner.scanAll(tuples, error)) return executionError(error);
        }

        const ExpressionEvaluator evaluator;
        for (const Tuple& tuple : tuples) {
            if (stmt.where) {
                const EvalResult condition = evaluator.evaluate(*stmt.where, tuple);
                if (!condition.ok) return executionError(condition.error);
                if (condition.value.type != DataType::Boolean) {
                    return executionError("el WHERE no produjo un BOOLEAN");
                }
                if (!std::get<bool>(condition.value.value)) continue;
            }

            std::vector<Scalar> row;
            if (!project(tuple, stmt.projection, row, error)) return executionError(error);
            result.rows.push_back(std::move(row));
        }

        result.used_index = used_index;
        result.row_count = result.rows.size();
        result.ok = true;
    } catch (const std::exception& e) {
        result = executionError(std::string("fallo de ejecucion: ") + e.what());
    } catch (...) {
        result = executionError("fallo de ejecucion desconocido");
    }

    const auto end = std::chrono::steady_clock::now();
    result.exec_ms =
        std::chrono::duration<double, std::milli>(end - start).count();
    return result;
}

QueryResult QueryExecutor::executeInsert(const InsertStmt& stmt, const Catalog& catalog) const {
    const auto start = std::chrono::steady_clock::now();
    QueryResult result;
    try {
        const Table* table = catalog.find(stmt.table);
        if (!table) {
            result.stage = ErrorStage::Semantic;
            result.error = "la tabla '" + stmt.table + "' no existe en el catalogo";
            return result;
        }
        if (stmt.values.size() != table->columns.size()) {
            return executionError("cantidad de valores distinta a la de columnas");
        }

        const ExpressionEvaluator evaluator;
        const Tuple no_row;  // los valores son constantes: no leen columnas
        Tuple tuple;
        std::string error;
        for (std::size_t i = 0; i < stmt.values.size(); ++i) {
            const Column& column = table->columns[i];
            const EvalResult value = evaluator.evaluate(*stmt.values[i], no_row);
            if (!value.ok) return executionError("columna " + column.name + ": " + value.error);
            Value stored(int32_t{0});  // Value no tiene constructor por defecto
            if (!toValue(value.value, column.type, stored, error)) {
                return executionError("columna " + column.name + ": " + error);
            }
            tuple.append(stored);
        }

        TableScanner scanner(*table, options_.data_dir, options_.page_size);
        if (!scanner.open(error, true)) return executionError(error);
        if (!scanner.insert(tuple, error)) return executionError(error);

        result.row_count = 1;
        result.ok = true;
    } catch (const std::exception& e) {
        result = executionError(std::string("fallo de ejecucion: ") + e.what());
    }
    result.exec_ms = std::chrono::duration<double, std::milli>(
                         std::chrono::steady_clock::now() - start).count();
    return result;
}

}  // namespace sql
