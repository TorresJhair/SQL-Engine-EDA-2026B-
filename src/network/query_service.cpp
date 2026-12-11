#include "network/query_service.hpp"

#include "execution_engine/formatter.hpp"
#include "semantic_analyzer/pipeline.hpp"

#include <iomanip>
#include <mutex>
#include <shared_mutex>
#include <sstream>
#include <stdexcept>
#include <string>

namespace sql {
namespace {

std::string oneLine(std::string text) {
    for (char& c : text) {
        if (c == '\n' || c == '\r') c = ' ';
    }
    return text;
}

template <typename Diagnostics>
Response compileError(const Diagnostics& diagnostics) {
    for (const CompileDiagnostic& diagnostic : diagnostics) {
        if (!diagnostic.warning) {
            return {statusFromStage(diagnostic.stage),
                    formatErrorPayload(diagnostic.line, diagnostic.column, diagnostic.message)};
        }
    }
    return {WireStatus::Internal, formatErrorPayload(0, 0, "error de compilacion sin diagnostico")};
}

Response resultResponse(const QueryResult& result) {
    if (!result.ok) {
        return {statusFromStage(result.stage), formatErrorPayload(0, 0, result.error)};
    }
    return {WireStatus::Ok, formatOkPayload(result)};
}

// DDL y USE no devuelven filas: el payload es el mismo resumen con filas=0.
Response okSummary() {
    QueryResult done;
    done.ok = true;
    return {WireStatus::Ok, formatOkPayload(done)};
}

Response runStatement(const std::string& sql, DatabaseManager& databases,
                      QueryOptions options, std::string& session_db) {
    std::string error;
    Database* db = databases.open(session_db, error);
    if (db == nullptr) return {WireStatus::Execution, formatErrorPayload(0, 0, error)};
    options.data_dir = db->dir;

    std::shared_lock<std::shared_mutex> catalog_lock(db->catalog_mutex);
    const StatementCompileResult compiled = compileStatement(sql, db->catalog);
    if (!compiled.ok) return compileError(compiled.diagnostics);

    switch (compiled.stmt.kind) {
        case Statement::Kind::Select: {
            TableLock::ReadGuard table_lock(db->tableLock(compiled.stmt.select.table));
            return resultResponse(
                QueryExecutor(options).execute(compiled.stmt.select, db->catalog));
        }
        case Statement::Kind::Insert: {
            TableLock::WriteGuard table_lock(db->tableLock(compiled.stmt.insert.table));
            return resultResponse(
                QueryExecutor(options).executeInsert(compiled.stmt.insert, db->catalog));
        }
        case Statement::Kind::CreateTable: {
            // DDL: se suelta el lock compartido, se toma el exclusivo y se vuelve a
            // analizar, porque otro hilo pudo crear la misma tabla en el medio.
            catalog_lock.unlock();
            std::unique_lock<std::shared_mutex> ddl_lock(db->catalog_mutex);
            const StatementCompileResult again = compileStatement(sql, db->catalog);
            if (!again.ok) return compileError(again.diagnostics);
            if (!db->createTable(again.stmt.create_table, options.page_size, error)) {
                return {WireStatus::Execution, formatErrorPayload(0, 0, error)};
            }
            return okSummary();
        }
        case Statement::Kind::CreateDatabase:
            if (!databases.create(compiled.stmt.name, error)) {
                return {WireStatus::Execution, formatErrorPayload(0, 0, error)};
            }
            return okSummary();
        case Statement::Kind::Delete: {
            TableLock::WriteGuard table_lock(db->tableLock(compiled.stmt.del.table));
            return resultResponse(
                QueryExecutor(options).executeDelete(compiled.stmt.del, db->catalog));
        }
        case Statement::Kind::Use:
            if (databases.open(compiled.stmt.name, error) == nullptr) {
                return {WireStatus::Execution, formatErrorPayload(0, 0, error)};
            }
            session_db = compiled.stmt.name;
            return okSummary();
    }
    return {WireStatus::Internal, formatErrorPayload(0, 0, "sentencia desconocida")};
}

}  // namespace

std::string formatOkPayload(const QueryResult& result) {
    std::ostringstream out;
    out << "filas=" << result.row_count << " tiempo_ms=" << std::fixed
        << std::setprecision(3) << result.exec_ms << '\n';
    if (!result.columns.empty()) out << formatTable(result);  // DDL/INSERT: solo el resumen
    return out.str();
}

std::string formatErrorPayload(int line, int column, const std::string& message) {
    std::ostringstream out;
    out << "linea " << line << ", columna " << column << ": " << oneLine(message);
    return out.str();
}

Response executeQuery(const std::string& sql, const Catalog& catalog,
                      const QueryOptions& options) {
    try {
        const CompileResult compiled = compileSelect(sql, catalog);
        if (!compiled.ok) return compileError(compiled.diagnostics);
        return resultResponse(QueryExecutor(options).execute(compiled.stmt, catalog));
    } catch (const std::exception& e) {
        return {WireStatus::Internal,
                formatErrorPayload(0, 0, std::string("fallo interno: ") + e.what())};
    } catch (...) {
        return {WireStatus::Internal, formatErrorPayload(0, 0, "fallo interno desconocido")};
    }
}

Response executeStatement(const std::string& sql, DatabaseManager& databases,
                          const QueryOptions& options, std::string& session_db) {
    try {
        return runStatement(sql, databases, options, session_db);
    } catch (const std::exception& e) {
        return {WireStatus::Internal,
                formatErrorPayload(0, 0, std::string("fallo interno: ") + e.what())};
    } catch (...) {
        return {WireStatus::Internal, formatErrorPayload(0, 0, "fallo interno desconocido")};
    }
}

}  // namespace sql
