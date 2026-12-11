#pragma once
#include <string>

namespace sql {

enum class TokenType {
    // Palabras reservadas
    KEYWORD_SELECT, KEYWORD_FROM, KEYWORD_WHERE, KEYWORD_AND, KEYWORD_OR,
    KEYWORD_TRUE, KEYWORD_FALSE,
    // DML / DDL: INSERT, CREATE TABLE / DATABASE y USE
    KEYWORD_INSERT, KEYWORD_INTO, KEYWORD_VALUES, KEYWORD_CREATE, KEYWORD_TABLE,
    KEYWORD_DATABASE, KEYWORD_USE, KEYWORD_PRIMARY, KEYWORD_KEY, KEYWORD_DELETE,
    // Identificadores y literales
    IDENTIFIER, INTEGER_LITERAL, DECIMAL_LITERAL, STRING_LITERAL,
    // Operadores relacionales
    EQUAL, NOT_EQUAL, LESS, GREATER, LESS_EQUAL, GREATER_EQUAL,
    // Operadores aritmeticos
    PLUS, MINUS, SLASH,
    // Puntuación y extensiones
    COMMA, SEMICOLON, STAR, LPAREN, RPAREN,
    // Fin de entrada
    END_OF_FILE
};

struct Token {
    TokenType   type;
    std::string lexeme;  // texto reconocido
    int         line;    // donde comienza el token
    int         column;  // donde comienza el token
};

const char* tokenTypeName(TokenType t);

}  // namespace sql
