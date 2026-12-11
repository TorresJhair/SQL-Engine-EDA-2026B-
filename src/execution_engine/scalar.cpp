#include "execution_engine/scalar.hpp"

#include <cstdint>
#include <limits>
#include <utility>

namespace sql {
namespace {

const char* kindName(ValueKind kind) {
    switch (kind) {
        case ValueKind::Int:     return "INT";
        case ValueKind::Float:   return "FLOAT";
        case ValueKind::VarChar: return "VARCHAR";
        case ValueKind::Bool:    return "BOOLEAN";
    }
    return "DESCONOCIDO";
}

bool fail(std::string& error, const std::string& message) {
    error = message;
    return false;
}

}  // namespace

Scalar Scalar::integer(int64_t v) {
    Scalar s;
    s.type = DataType::Int;
    s.value = v;
    return s;
}

Scalar Scalar::floating(double v) {
    Scalar s;
    s.type = DataType::Float;
    s.value = v;
    return s;
}

Scalar Scalar::text(std::string v) {
    Scalar s;
    s.type = DataType::Varchar;
    s.value = std::move(v);
    return s;
}

Scalar Scalar::boolean(bool v) {
    Scalar s;
    s.type = DataType::Boolean;
    s.value = v;
    return s;
}

bool fromValue(const Value& value, DataType expected, Scalar& out, std::string& error) {
    switch (expected) {
        case DataType::Int:
            if (value.kind() != ValueKind::Int) {
                return fail(error, std::string("se esperaba INT y se obtuvo ") +
                                        kindName(value.kind()));
            }
            out = Scalar::integer(value.asInt());
            return true;
        case DataType::Float:
            if (value.kind() != ValueKind::Float) {
                return fail(error, std::string("se esperaba FLOAT y se obtuvo ") +
                                        kindName(value.kind()));
            }
            out = Scalar::floating(value.asFloat());
            return true;
        case DataType::Varchar:
            if (value.kind() != ValueKind::VarChar) {
                return fail(error, std::string("se esperaba VARCHAR y se obtuvo ") +
                                        kindName(value.kind()));
            }
            out = Scalar::text(value.asVarChar());
            return true;
        case DataType::Boolean:
            if (value.kind() != ValueKind::Bool) {
                return fail(error, std::string("se esperaba BOOLEAN y se obtuvo ") +
                                        kindName(value.kind()));
            }
            out = Scalar::boolean(value.asBool());
            return true;
        case DataType::Unknown:
            break;
    }
    return fail(error, "tipo de destino desconocido");
}

bool toValue(const Scalar& scalar, DataType column, Value& out, std::string& error) {
    if (scalar.type == DataType::Int && column == DataType::Int) {
        const int64_t v = std::get<int64_t>(scalar.value);
        if (v < std::numeric_limits<int32_t>::min() || v > std::numeric_limits<int32_t>::max()) {
            return fail(error, "el entero " + std::to_string(v) + " no cabe en INT de 32 bits");
        }
        out = Value(static_cast<int32_t>(v));
        return true;
    }
    if (scalar.type == DataType::Int && column == DataType::Float) {
        out = Value(static_cast<double>(std::get<int64_t>(scalar.value)));
        return true;
    }
    if (scalar.type != column) {
        return fail(error, std::string("se esperaba ") + dataTypeName(column) + " y llego " +
                               dataTypeName(scalar.type));
    }
    switch (column) {
        case DataType::Float:   out = Value(std::get<double>(scalar.value)); return true;
        case DataType::Varchar: out = Value(std::get<std::string>(scalar.value)); return true;
        case DataType::Boolean: out = Value(std::get<bool>(scalar.value)); return true;
        default:                return fail(error, "tipo de columna no soportado");
    }
}

}  // namespace sql
