#include "execution_engine/evaluator.hpp"

#include "execution_engine/literal.hpp"

#include <cstdint>
#include <limits>
#include <string>
#include <variant>

namespace sql {
namespace {

EvalResult error(const std::string& message) {
    EvalResult r;
    r.error = message;
    return r;
}

EvalResult result(const Scalar& value) {
    EvalResult r;
    r.ok = true;
    r.value = value;
    return r;
}

bool isNumeric(DataType type) {
    return type == DataType::Int || type == DataType::Float;
}

int64_t asInt(const Scalar& scalar) {
    return std::get<int64_t>(scalar.value);
}

double asDouble(const Scalar& scalar) {
    return scalar.type == DataType::Int ? static_cast<double>(std::get<int64_t>(scalar.value))
                                        : std::get<double>(scalar.value);
}

bool requireBoolean(const Scalar& scalar, const char* op, EvalResult& out) {
    if (scalar.type != DataType::Boolean) {
        out = error(std::string("el operando de ") + op + " debe ser BOOLEAN, es " +
                    dataTypeName(scalar.type));
        return false;
    }
    return true;
}

EvalResult evalUnary(const AstNode& node, const Tuple& tuple) {
    const EvalResult operand = ExpressionEvaluator{}.evaluate(*node.left, tuple);
    if (!operand.ok) return operand;

    if (operand.value.type == DataType::Int) {
        int64_t value = 0;
        if (__builtin_sub_overflow(int64_t{0}, asInt(operand.value), &value)) {
            return error("desborde aritmetico en la negacion unaria");
        }
        return result(Scalar::integer(value));
    }
    if (operand.value.type == DataType::Float) {
        return result(Scalar::floating(-asDouble(operand.value)));
    }
    return error(std::string("el operando de '-' unario debe ser numerico, es ") +
                 dataTypeName(operand.value.type));
}

EvalResult evalArithmetic(TokenType op, const Scalar& left, const Scalar& right) {
    if (!isNumeric(left.type) || !isNumeric(right.type)) {
        return error(std::string("los operandos aritmeticos deben ser numericos, son ") +
                     dataTypeName(left.type) + " y " + dataTypeName(right.type));
    }

    if (left.type == DataType::Float || right.type == DataType::Float) {
        const double l = asDouble(left);
        const double r = asDouble(right);
        switch (op) {
            case TokenType::PLUS:  return result(Scalar::floating(l + r));
            case TokenType::MINUS: return result(Scalar::floating(l - r));
            case TokenType::STAR:  return result(Scalar::floating(l * r));
            case TokenType::SLASH:
                if (r == 0.0) return error("division por cero");
                return result(Scalar::floating(l / r));
            default:
                return error("operador aritmetico desconocido");
        }
    }

    const int64_t l = asInt(left);
    const int64_t r = asInt(right);
    int64_t value = 0;
    switch (op) {
        case TokenType::PLUS:
            if (__builtin_add_overflow(l, r, &value)) return error("desborde en la suma");
            return result(Scalar::integer(value));
        case TokenType::MINUS:
            if (__builtin_sub_overflow(l, r, &value)) return error("desborde en la resta");
            return result(Scalar::integer(value));
        case TokenType::STAR:
            if (__builtin_mul_overflow(l, r, &value)) return error("desborde en el producto");
            return result(Scalar::integer(value));
        case TokenType::SLASH:
            if (r == 0) return error("division por cero");
            if (l == std::numeric_limits<int64_t>::min() && r == -1) {
                return error("desborde en la division");
            }
            return result(Scalar::integer(l / r));
        default:
            return error("operador aritmetico desconocido");
    }
}

EvalResult evalEquality(TokenType op, const Scalar& left, const Scalar& right) {
    bool equal = false;
    if (isNumeric(left.type) && isNumeric(right.type)) {
        if (left.type == DataType::Float || right.type == DataType::Float) {
            equal = asDouble(left) == asDouble(right);
        } else {
            equal = asInt(left) == asInt(right);
        }
    } else if (left.type == DataType::Varchar && right.type == DataType::Varchar) {
        equal = std::get<std::string>(left.value) == std::get<std::string>(right.value);
    } else if (left.type == DataType::Boolean && right.type == DataType::Boolean) {
        equal = std::get<bool>(left.value) == std::get<bool>(right.value);
    } else {
        return error(std::string("no se pueden comparar ") + dataTypeName(left.type) +
                     " y " + dataTypeName(right.type));
    }
    return result(Scalar::boolean(op == TokenType::EQUAL ? equal : !equal));
}

EvalResult evalOrdering(TokenType op, const Scalar& left, const Scalar& right) {
    if (!isNumeric(left.type) || !isNumeric(right.type)) {
        return error(std::string("el orden solo se define entre numeros, no entre ") +
                     dataTypeName(left.type) + " y " + dataTypeName(right.type));
    }

    bool value = false;
    if (left.type == DataType::Float || right.type == DataType::Float) {
        const double l = asDouble(left);
        const double r = asDouble(right);
        switch (op) {
            case TokenType::LESS:          value = l < r; break;
            case TokenType::GREATER:       value = l > r; break;
            case TokenType::LESS_EQUAL:    value = l <= r; break;
            case TokenType::GREATER_EQUAL: value = l >= r; break;
            default: return error("operador de orden desconocido");
        }
    } else {
        const int64_t l = asInt(left);
        const int64_t r = asInt(right);
        switch (op) {
            case TokenType::LESS:          value = l < r; break;
            case TokenType::GREATER:       value = l > r; break;
            case TokenType::LESS_EQUAL:    value = l <= r; break;
            case TokenType::GREATER_EQUAL: value = l >= r; break;
            default: return error("operador de orden desconocido");
        }
    }
    return result(Scalar::boolean(value));
}

EvalResult evalBinary(const AstNode& node, const Tuple& tuple) {
    const EvalResult left = ExpressionEvaluator{}.evaluate(*node.left, tuple);
    if (!left.ok) return left;

    if (node.op == TokenType::KEYWORD_AND || node.op == TokenType::KEYWORD_OR) {
        EvalResult bad;
        if (!requireBoolean(left.value, node.op == TokenType::KEYWORD_AND ? "AND" : "OR",
                            bad)) {
            return bad;
        }
        const bool l = std::get<bool>(left.value.value);
        if (node.op == TokenType::KEYWORD_AND && !l) return result(Scalar::boolean(false));
        if (node.op == TokenType::KEYWORD_OR && l) return result(Scalar::boolean(true));

        const EvalResult right = ExpressionEvaluator{}.evaluate(*node.right, tuple);
        if (!right.ok) return right;
        if (!requireBoolean(right.value, node.op == TokenType::KEYWORD_AND ? "AND" : "OR",
                            bad)) {
            return bad;
        }
        return result(Scalar::boolean(std::get<bool>(right.value.value)));
    }

    const EvalResult right = ExpressionEvaluator{}.evaluate(*node.right, tuple);
    if (!right.ok) return right;

    switch (node.op) {
        case TokenType::PLUS:
        case TokenType::MINUS:
        case TokenType::STAR:
        case TokenType::SLASH:
            return evalArithmetic(node.op, left.value, right.value);
        case TokenType::EQUAL:
        case TokenType::NOT_EQUAL:
            return evalEquality(node.op, left.value, right.value);
        case TokenType::LESS:
        case TokenType::GREATER:
        case TokenType::LESS_EQUAL:
        case TokenType::GREATER_EQUAL:
            return evalOrdering(node.op, left.value, right.value);
        default:
            return error("operador binario desconocido");
    }
}

}  // namespace

EvalResult ExpressionEvaluator::evaluate(const AstNode& node, const Tuple& tuple) const {
    switch (node.kind) {
        case AstNode::Kind::Column: {
            if (node.ordinal < 0) return error("columna sin ordinal resuelto");
            if (static_cast<size_t>(node.ordinal) >= tuple.fieldCount()) {
                return error("ordinal de columna fuera de la tupla");
            }
            Scalar scalar;
            std::string why;
            if (!fromValue(tuple.at(static_cast<size_t>(node.ordinal)), node.type, scalar,
                           why)) {
                return error("columna " + node.lexeme + ": " + why);
            }
            return result(scalar);
        }
        case AstNode::Kind::IntLit:
        case AstNode::Kind::FloatLit:
        case AstNode::Kind::StringLit:
        case AstNode::Kind::BoolLit: {
            Scalar scalar;
            std::string why;
            if (!parseLiteral(node, scalar, why)) return error(why);
            return result(scalar);
        }
        case AstNode::Kind::Unary:
            return evalUnary(node, tuple);
        case AstNode::Kind::Binary:
            return evalBinary(node, tuple);
    }
    return error("nodo de expresion desconocido");
}

}  // namespace sql
