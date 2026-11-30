#include "execution_engine/literal.hpp"

#include <cerrno>
#include <charconv>
#include <cstdlib>
#include <string>

namespace sql {
namespace {

bool fail(std::string& error, const std::string& message) {
    error = message;
    return false;
}

char upper(char c) {
    return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
}

bool equalsIgnoreCase(const std::string& a, const char* b) {
    size_t i = 0;
    for (; i < a.size() && b[i] != '\0'; ++i) {
        if (upper(a[i]) != upper(b[i])) return false;
    }
    return i == a.size() && b[i] == '\0';
}

}  // namespace

bool parseLiteral(const AstNode& node, Scalar& out, std::string& error) {
    switch (node.kind) {
        case AstNode::Kind::IntLit: {
            int64_t value = 0;
            const char* begin = node.lexeme.data();
            const char* end = begin + node.lexeme.size();
            const auto [ptr, ec] = std::from_chars(begin, end, value);
            if (ec == std::errc::result_out_of_range) {
                return fail(error, "literal entero fuera de rango: " + node.lexeme);
            }
            if (ec != std::errc{} || ptr != end) {
                return fail(error, "literal entero invalido: " + node.lexeme);
            }
            out = Scalar::integer(value);
            return true;
        }
        case AstNode::Kind::FloatLit: {
            errno = 0;
            char* end = nullptr;
            const double value = std::strtod(node.lexeme.c_str(), &end);
            if (end != node.lexeme.c_str() + node.lexeme.size()) {
                return fail(error, "literal flotante invalido: " + node.lexeme);
            }
            if (errno == ERANGE) {
                return fail(error, "literal flotante fuera de rango: " + node.lexeme);
            }
            out = Scalar::floating(value);
            return true;
        }
        case AstNode::Kind::StringLit:
            out = Scalar::text(node.lexeme);
            return true;
        case AstNode::Kind::BoolLit:
            if (equalsIgnoreCase(node.lexeme, "TRUE")) {
                out = Scalar::boolean(true);
                return true;
            }
            if (equalsIgnoreCase(node.lexeme, "FALSE")) {
                out = Scalar::boolean(false);
                return true;
            }
            return fail(error, "literal booleano invalido: " + node.lexeme);
        default:
            return fail(error, "se esperaba un literal");
    }
}

}  // namespace sql
