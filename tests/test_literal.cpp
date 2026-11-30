#include "execution_engine/literal.hpp"

#include <iostream>
#include <string>

namespace {
int passed = 0;
int failed = 0;

#define CHECK(name, condition) do { \
    if (condition) { ++passed; std::cout << "[OK]   " << name << '\n'; } \
    else { ++failed; std::cout << "[FAIL] " << name << " (linea " << __LINE__ << ")\n"; } \
} while (false)

sql::AstNode node(sql::AstNode::Kind kind, const std::string& lexeme) {
    sql::AstNode n;
    n.kind = kind;
    n.lexeme = lexeme;
    return n;
}

bool parses(const sql::AstNode& n, sql::Scalar& out) {
    std::string error;
    return sql::parseLiteral(n, out, error);
}

}  // namespace

int main() {
    using sql::AstNode;
    using sql::DataType;
    using sql::Scalar;

    {
        Scalar out;
        CHECK("entero simple",
              parses(node(AstNode::Kind::IntLit, "42"), out) &&
              out.type == DataType::Int && std::get<int64_t>(out.value) == 42);
    }
    {
        Scalar out;
        CHECK("entero grande dentro de int64",
              parses(node(AstNode::Kind::IntLit, "9223372036854775807"), out) &&
              std::get<int64_t>(out.value) == 9223372036854775807LL);
    }
    {
        Scalar out;
        CHECK("entero fuera de int64 falla",
              !parses(node(AstNode::Kind::IntLit, "9223372036854775808"), out));
    }
    {
        Scalar out;
        CHECK("flotante con punto",
              parses(node(AstNode::Kind::FloatLit, "3.5"), out) &&
              out.type == DataType::Float && std::get<double>(out.value) == 3.5);
    }
    {
        Scalar out;
        CHECK("flotante con notacion cientifica",
              parses(node(AstNode::Kind::FloatLit, "1.5e3"), out) &&
              std::get<double>(out.value) == 1500.0);
    }
    {
        Scalar out;
        CHECK("flotante fuera de rango falla",
              !parses(node(AstNode::Kind::FloatLit, "1e999"), out));
    }
    {
        Scalar out;
        CHECK("cadena directa sin comillas",
              parses(node(AstNode::Kind::StringLit, "O'Brien"), out) &&
              out.type == DataType::Varchar &&
              std::get<std::string>(out.value) == "O'Brien");
    }
    {
        Scalar out;
        CHECK("booleano TRUE en mayusculas",
              parses(node(AstNode::Kind::BoolLit, "TRUE"), out) &&
              out.type == DataType::Boolean && std::get<bool>(out.value));
    }
    {
        Scalar out;
        CHECK("booleano false en minusculas",
              parses(node(AstNode::Kind::BoolLit, "false"), out) &&
              out.type == DataType::Boolean && !std::get<bool>(out.value));
    }
    {
        Scalar out;
        CHECK("booleano invalido falla",
              !parses(node(AstNode::Kind::BoolLit, "yes"), out));
    }
    {
        Scalar out;
        CHECK("columna no es literal",
              !parses(node(AstNode::Kind::Column, "edad"), out));
    }

    std::cout << "Resumen: " << passed << " OK, " << failed << " FAIL\n";
    return failed == 0 ? 0 : 1;
}
