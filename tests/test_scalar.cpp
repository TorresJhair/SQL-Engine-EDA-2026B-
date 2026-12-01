#include "execution_engine/scalar.hpp"

#include <iostream>
#include <string>

namespace {
int passed = 0;
int failed = 0;

#define CHECK(name, condition) do { \
    if (condition) { ++passed; std::cout << "[OK]   " << name << '\n'; } \
    else { ++failed; std::cout << "[FAIL] " << name << " (linea " << __LINE__ << ")\n"; } \
} while (false)

}  // namespace

int main() {
    using sql::DataType;
    using sql::Scalar;

    const Scalar i = Scalar::integer(42);
    CHECK("integer guarda tipo y valor",
          i.type == DataType::Int && std::get<int64_t>(i.value) == 42);

    const Scalar f = Scalar::floating(3.5);
    CHECK("floating guarda tipo y valor",
          f.type == DataType::Float && std::get<double>(f.value) == 3.5);

    const Scalar s = Scalar::text("hola");
    CHECK("text guarda tipo y valor",
          s.type == DataType::Varchar && std::get<std::string>(s.value) == "hola");

    const Scalar b = Scalar::boolean(true);
    CHECK("boolean guarda tipo y valor",
          b.type == DataType::Boolean && std::get<bool>(b.value));

    {
        Scalar out;
        std::string error;
        CHECK("fromValue INT correcto",
              sql::fromValue(Value(int32_t{7}), DataType::Int, out, error) &&
              out.type == DataType::Int && std::get<int64_t>(out.value) == 7);
        CHECK("fromValue INT sin error", error.empty());
    }
    {
        Scalar out;
        std::string error;
        CHECK("fromValue FLOAT correcto",
              sql::fromValue(Value(2.5), DataType::Float, out, error) &&
              out.type == DataType::Float && std::get<double>(out.value) == 2.5);
    }
    {
        Scalar out;
        std::string error;
        CHECK("fromValue VARCHAR correcto",
              sql::fromValue(Value(std::string("abc")), DataType::Varchar, out, error) &&
              out.type == DataType::Varchar && std::get<std::string>(out.value) == "abc");
    }
    {
        Scalar out;
        std::string error;
        CHECK("fromValue BOOLEAN correcto",
              sql::fromValue(Value(true), DataType::Boolean, out, error) &&
              out.type == DataType::Boolean && std::get<bool>(out.value));
    }
    {
        Scalar out;
        std::string error;
        CHECK("fromValue rechaza INT cuando espera FLOAT",
              !sql::fromValue(Value(int32_t{1}), DataType::Float, out, error));
        CHECK("fromValue reporta el tipo observado",
              error.find("INT") != std::string::npos);
    }
    {
        Scalar out;
        std::string error;
        CHECK("fromValue rechaza VARCHAR cuando espera BOOLEAN",
              !sql::fromValue(Value(std::string("x")), DataType::Boolean, out, error));
    }
    {
        Scalar out;
        std::string error;
        CHECK("fromValue rechaza tipo desconocido",
              !sql::fromValue(Value(int32_t{1}), DataType::Unknown, out, error));
    }

    std::cout << "Resumen: " << passed << " OK, " << failed << " FAIL\n";
    return failed == 0 ? 0 : 1;
}
