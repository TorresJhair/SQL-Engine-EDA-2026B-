#include "execution_engine/formatter.hpp"

#include <algorithm>
#include <iomanip>
#include <sstream>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace sql {
namespace {

std::string scalarText(const Scalar& scalar) {
    std::ostringstream out;
    switch (scalar.type) {
        case DataType::Int:
            out << std::get<int64_t>(scalar.value);
            break;
        case DataType::Float:
            out << std::setprecision(15) << std::get<double>(scalar.value);
            break;
        case DataType::Varchar:
            out << std::get<std::string>(scalar.value);
            break;
        case DataType::Boolean:
            out << (std::get<bool>(scalar.value) ? "true" : "false");
            break;
        case DataType::Unknown:
            out << "?";
            break;
    }
    return out.str();
}

std::string repeat(char c, size_t count) {
    return std::string(count, c);
}

std::string join(const std::vector<std::string>& cells, const std::string& separator) {
    std::string out;
    for (size_t i = 0; i < cells.size(); ++i) {
        if (i != 0) out += separator;
        out += cells[i];
    }
    return out;
}

std::string pad(const std::string& text, size_t width) {
    std::ostringstream out;
    out << std::left << std::setw(static_cast<int>(width)) << text;
    return out.str();
}

}  // namespace

std::string formatTable(const QueryResult& result) {
    if (!result.ok) return "";

    std::vector<std::string> headers;
    headers.reserve(result.columns.size());
    for (const ProjItem& column : result.columns) headers.push_back(column.name);

    std::vector<std::vector<std::string>> rows;
    rows.reserve(result.rows.size());
    for (const auto& row : result.rows) {
        std::vector<std::string> cells;
        cells.reserve(row.size());
        for (const Scalar& value : row) cells.push_back(scalarText(value));
        rows.push_back(std::move(cells));
    }

    std::vector<size_t> widths(headers.size(), 0);
    for (size_t i = 0; i < headers.size(); ++i) widths[i] = headers[i].size();
    for (const auto& row : rows) {
        for (size_t i = 0; i < row.size() && i < widths.size(); ++i) {
            widths[i] = std::max(widths[i], row[i].size());
        }
    }

    std::ostringstream out;
    for (size_t i = 0; i < headers.size(); ++i) headers[i] = pad(headers[i], widths[i]);
    out << join(headers, " | ") << '\n';
    std::vector<std::string> rule;
    rule.reserve(widths.size());
    for (size_t width : widths) rule.push_back(repeat('-', width));
    out << join(rule, "-+-") << '\n';

    for (const auto& row : rows) {
        std::vector<std::string> cells;
        cells.reserve(widths.size());
        for (size_t i = 0; i < widths.size(); ++i) {
            cells.push_back(pad(i < row.size() ? row[i] : std::string{}, widths[i]));
        }
        out << join(cells, " | ") << '\n';
    }
    return out.str();
}

std::string formatResult(const QueryResult& result) {
    if (!result.ok) {
        return std::string("ERROR [") + errorStageName(result.stage) + "] " +
               result.error + '\n';
    }

    std::ostringstream out;
    out << formatTable(result);
    out << "filas=" << result.row_count << '\n';
    out << std::fixed << std::setprecision(3);
    out << "tiempo=" << result.exec_ms << " ms\n";
    return out.str();
}

}  // namespace sql
