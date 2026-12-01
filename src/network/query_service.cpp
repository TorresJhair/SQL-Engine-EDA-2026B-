#include "network/query_service.hpp"

#include "execution_engine/formatter.hpp"
#include "semantic_analyzer/pipeline.hpp"

#include <iomanip>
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

}  // namespace

std::string formatOkPayload(const QueryResult& result) {
    std::ostringstream out;
    out << "filas=" << result.row_count << " tiempo_ms=" << std::fixed
        << std::setprecision(3) << result.exec_ms << '\n';
    out << formatTable(result);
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
        if (!compiled.ok) {
            const CompileDiagnostic* error = nullptr;
            for (const CompileDiagnostic& diagnostic : compiled.diagnostics) {
                if (!diagnostic.warning) {
                    error = &diagnostic;
                    break;
                }
            }
            if (error == nullptr) {
                return {WireStatus::Internal,
                        formatErrorPayload(0, 0, "error de compilacion sin diagnostico")};
            }
            return {statusFromStage(error->stage),
                    formatErrorPayload(error->line, error->column, error->message)};
        }

        const QueryResult result = QueryExecutor(options).execute(compiled.stmt, catalog);
        if (!result.ok) {
            return {statusFromStage(result.stage),
                    formatErrorPayload(0, 0, result.error)};
        }
        return {WireStatus::Ok, formatOkPayload(result)};
    } catch (const std::exception& e) {
        return {WireStatus::Internal,
                formatErrorPayload(0, 0, std::string("fallo interno: ") + e.what())};
    } catch (...) {
        return {WireStatus::Internal, formatErrorPayload(0, 0, "fallo interno desconocido")};
    }
}

}  // namespace sql
