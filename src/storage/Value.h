// src/storage/Value.h                         [P1]
#pragma once

#include "common/Types.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>
#include <vector>

// Formato en bytes: [tag: u8][len: u16][datos: len], little-endian.
// tag 0 = INT (len 4) - tag 1 = VARCHAR (len arbitrario, sin terminador)
// tag 2 = FLOAT (len 8, IEEE-754 double) - tag 3 = BOOL (len 1, 0 o 1)
class Value {
public:
    Value(int32_t v);
    Value(double v);
    Value(bool v);
    Value(std::string v);
    // Evita que un literal de cadena ("hola") caiga en el constructor de bool por la
    // conversion implicita const char* -> bool, que es PEOR que la conversion a std::string.
    Value(const char* v);

    // Un entero de cualquier ancho (size_t, unsigned, long, ...) se guarda como INT. Sin
    // esto, Value(0u) o Value(size_t) seria AMBIGUO entre int32_t, double y bool. bool se
    // excluye para que Value(true) siga siendo Bool.
    template <typename T,
              typename = std::enable_if_t<std::is_integral_v<T> &&
                                          !std::is_same_v<std::remove_cv_t<T>, bool>>>
    Value(T v) : kind_(ValueKind::Int), int_(static_cast<int32_t>(v)) {}

    // Un puntero nulo no es ni INT ni VARCHAR: mejor un error de compilacion que elegir
    // bool por conversion implicita.
    Value(std::nullptr_t) = delete;

    ValueKind          kind() const;
    int32_t            asInt() const;            // assert kind == Int
    double             asFloat() const;          // assert kind == Float
    bool               asBool() const;           // assert kind == Bool
    const std::string& asVarChar() const;         // assert kind == VarChar
    size_t             serializedSize() const;    // 3 + len
    void               serializeTo(std::vector<uint8_t>& out) const;

    // Mismo estilo que Tuple::deserialize: recibe el fin del buffer y avanza p.
    // Si el len declarado se pasa de `end`, devuelve Status::Corrupt.
    static Status      deserialize(const uint8_t*& p, const uint8_t* end, Value& out);

private:
    ValueKind    kind_ = ValueKind::Int;
    int32_t      int_ = 0;
    double       float_ = 0.0;
    bool         bool_ = false;
    std::string  str_;
};
