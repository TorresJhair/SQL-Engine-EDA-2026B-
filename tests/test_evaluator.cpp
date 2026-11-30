#include "execution_engine/evaluator.hpp"

#include <cstdint>
#include <initializer_list>
#include <iostream>
#include <memory>
#include <string>

namespace {
int passed = 0;
int failed = 0;

#define CHECK(name, condition) do { \
    if (condition) { ++passed; std::cout << "[OK]   " << name << '\n'; } \
    else { ++failed; std::cout << "[FAIL] " << name << " (linea " << __LINE__ << ")\n"; } \
} while (false)

using NodePtr = std::shared_ptr<sql::AstNode>;

NodePtr node(sql::AstNode::Kind kind, const std::string& lexeme = "") {
    auto n = std::make_shared<sql::AstNode>();
    n->kind = kind;
    n->lexeme = lexeme;
    return n;
}

NodePtr col(int ordinal, sql::DataType type, const std::string& name = "c") {
    auto n = node(sql::AstNode::Kind::Column, name);
    n->ordinal = ordinal;
    n->type = type;
    return n;
}

NodePtr intLit(const char* text) { return node(sql::AstNode::Kind::IntLit, text); }
NodePtr floatLit(const char* text) { return node(sql::AstNode::Kind::FloatLit, text); }
NodePtr strLit(const char* text) { return node(sql::AstNode::Kind::StringLit, text); }
NodePtr boolLit(const char* text) { return node(sql::AstNode::Kind::BoolLit, text); }

NodePtr binary(sql::TokenType op, NodePtr left, NodePtr right) {
    auto n = node(sql::AstNode::Kind::Binary);
    n->op = op;
    n->left = std::move(left);
    n->right = std::move(right);
    return n;
}

NodePtr unary(NodePtr operand) {
    auto n = node(sql::AstNode::Kind::Unary);
    n->op = sql::TokenType::MINUS;
    n->left = std::move(operand);
    return n;
}

Tuple makeTuple(std::initializer_list<Value> values) {
    Tuple t;
    for (const Value& v : values) t.append(v);
    return t;
}

bool evalOk(const NodePtr& n, const Tuple& t, sql::Scalar& out) {
    const sql::EvalResult r = sql::ExpressionEvaluator{}.evaluate(*n, t);
    if (!r.ok) return false;
    out = r.value;
    return true;
}

bool evalFails(const NodePtr& n, const Tuple& t) {
    return !sql::ExpressionEvaluator{}.evaluate(*n, t).ok;
}

bool boolValue(const NodePtr& n, const Tuple& t, bool expected) {
    sql::Scalar out;
    return evalOk(n, t, out) && out.type == sql::DataType::Boolean &&
           std::get<bool>(out.value) == expected;
}

}  // namespace

int main() {
    using sql::DataType;
    const Tuple tuple = makeTuple({Value(int32_t{7}), Value(std::string("ana")),
                                   Value(2.5), Value(true)});

    {
        sql::Scalar out;
        CHECK("columna INT lee el ordinal",
              evalOk(col(0, DataType::Int, "id"), tuple, out) &&
              out.type == DataType::Int && std::get<int64_t>(out.value) == 7);
        CHECK("columna VARCHAR lee el ordinal",
              evalOk(col(1, DataType::Varchar, "nombre"), tuple, out) &&
              std::get<std::string>(out.value) == "ana");
        CHECK("columna FLOAT lee el ordinal",
              evalOk(col(2, DataType::Float, "promedio"), tuple, out) &&
              std::get<double>(out.value) == 2.5);
        CHECK("columna BOOLEAN lee el ordinal",
              evalOk(col(3, DataType::Boolean, "activo"), tuple, out) &&
              std::get<bool>(out.value));
    }
    CHECK("columna fuera de rango falla", evalFails(col(9, DataType::Int), tuple));
    CHECK("columna sin ordinal falla", evalFails(col(-1, DataType::Int), tuple));

    {
        sql::Scalar out;
        const NodePtr expr = binary(sql::TokenType::PLUS, intLit("2"),
                                    binary(sql::TokenType::STAR, intLit("3"), intLit("4")));
        CHECK("aritmetica INT con precedencia",
              evalOk(expr, tuple, out) && std::get<int64_t>(out.value) == 14);
    }
    {
        sql::Scalar out;
        const NodePtr expr = binary(sql::TokenType::PLUS, intLit("2"), floatLit("0.5"));
        CHECK("aritmetica promueve a FLOAT",
              evalOk(expr, tuple, out) && out.type == DataType::Float &&
              std::get<double>(out.value) == 2.5);
    }
    CHECK("division entera por cero falla",
          evalFails(binary(sql::TokenType::SLASH, intLit("1"), intLit("0")), tuple));
    CHECK("division flotante por cero falla",
          evalFails(binary(sql::TokenType::SLASH, floatLit("1.0"), floatLit("0.0")), tuple));
    CHECK("desborde de suma INT falla",
          evalFails(binary(sql::TokenType::PLUS, intLit("9223372036854775807"), intLit("1")),
                    tuple));
    CHECK("desborde de producto INT falla",
          evalFails(binary(sql::TokenType::STAR, intLit("9223372036854775807"), intLit("2")),
                    tuple));

    {
        sql::Scalar out;
        CHECK("negacion unaria INT",
              evalOk(unary(intLit("5")), tuple, out) &&
              std::get<int64_t>(out.value) == -5);
    }

    CHECK("igualdad INT", boolValue(binary(sql::TokenType::EQUAL, intLit("7"), intLit("7")),
                                    tuple, true));
    CHECK("desigualdad VARCHAR",
          boolValue(binary(sql::TokenType::NOT_EQUAL, strLit("ana"), strLit("bea")), tuple,
                    true));
    CHECK("igualdad BOOLEAN",
          boolValue(binary(sql::TokenType::EQUAL, boolLit("TRUE"), boolLit("true")), tuple,
                    true));
    CHECK("orden INT", boolValue(binary(sql::TokenType::LESS, intLit("2"), intLit("10")),
                                 tuple, true));
    CHECK("orden INT conserva precision de int64",
          boolValue(binary(sql::TokenType::GREATER, intLit("9007199254740993"),
                           intLit("9007199254740992")),
                    tuple, true));
    CHECK("orden FLOAT",
          boolValue(binary(sql::TokenType::GREATER_EQUAL, floatLit("2.5"), intLit("2")),
                    tuple, true));
    CHECK("comparar INT con VARCHAR falla",
          evalFails(binary(sql::TokenType::EQUAL, intLit("1"), strLit("1")), tuple));
    CHECK("orden BOOLEAN falla",
          evalFails(binary(sql::TokenType::LESS, boolLit("FALSE"), boolLit("TRUE")), tuple));

    CHECK("AND con cortocircuito evita dividir por cero",
          boolValue(binary(sql::TokenType::KEYWORD_AND, boolLit("FALSE"),
                           binary(sql::TokenType::EQUAL,
                                  binary(sql::TokenType::SLASH, intLit("1"), intLit("0")),
                                  intLit("1"))),
                    tuple, false));
    CHECK("OR con cortocircuito evita dividir por cero",
          boolValue(binary(sql::TokenType::KEYWORD_OR, boolLit("TRUE"),
                           binary(sql::TokenType::EQUAL,
                                  binary(sql::TokenType::SLASH, intLit("1"), intLit("0")),
                                  intLit("1"))),
                    tuple, true));
    CHECK("AND evalúa el lado derecho cuando hace falta",
          boolValue(binary(sql::TokenType::KEYWORD_AND, boolLit("TRUE"),
                           binary(sql::TokenType::GREATER, intLit("3"), intLit("2"))),
                    tuple, true));
    CHECK("AND exige BOOLEAN",
          evalFails(binary(sql::TokenType::KEYWORD_AND, intLit("1"), boolLit("TRUE")), tuple));

    std::cout << "Resumen: " << passed << " OK, " << failed << " FAIL\n";
    return failed == 0 ? 0 : 1;
}
