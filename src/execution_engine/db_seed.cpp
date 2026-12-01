#include "execution_engine/seeder.hpp"

#include <charconv>
#include <cstring>
#include <iostream>
#include <string>

namespace {

void usage(const char* program) {
    std::cout << "uso: " << program
              << " [--data-dir <dir>] [--rows <n>] [--page-size <n>]"
                 " [--schema <csv>] [--reset]\n"
                 "  --data-dir   directorio base (default: .)\n"
                 "  --rows       filas por tabla (default: 1000)\n"
                 "  --page-size  tamano de pagina en bytes (default: 4096)\n"
                 "  --schema     catalogo CSV (default: esquema de 3 tablas)\n"
                 "  --reset      borra data/ e index/ antes de poblar\n";
}

bool parseSize(const char* text, std::size_t& out) {
    if (text == nullptr || *text == '\0') return false;
    unsigned long long value = 0;
    const char* end = text + std::strlen(text);
    const std::from_chars_result parsed = std::from_chars(text, end, value);
    if (parsed.ec != std::errc() || parsed.ptr != end) return false;
    out = static_cast<std::size_t>(value);
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    sql::SeedOptions options;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            usage(argv[0]);
            return 0;
        }
        if (arg == "--reset") {
            options.reset = true;
            continue;
        }
        if (arg == "--data-dir" || arg == "--rows" || arg == "--page-size" ||
            arg == "--schema") {
            if (i + 1 >= argc) {
                std::cerr << "[ERROR] falta el valor de " << arg << "\n";
                usage(argv[0]);
                return 2;
            }
            const char* value = argv[++i];
            if (arg == "--data-dir") {
                options.data_dir = value;
            } else if (arg == "--schema") {
                options.schema_path = value;
            } else {
                std::size_t parsed = 0;
                if (!parseSize(value, parsed)) {
                    std::cerr << "[ERROR] valor invalido para " << arg << ": " << value << "\n";
                    return 2;
                }
                if (arg == "--rows") {
                    options.rows = parsed;
                } else {
                    options.page_size = parsed;
                }
            }
            continue;
        }
        std::cerr << "[ERROR] argumento desconocido: " << arg << "\n";
        usage(argv[0]);
        return 2;
    }

    const sql::SeedResult result = sql::seedDatabase(options);
    if (!result.ok) {
        std::cerr << "[ERROR] " << result.error << "\n";
        return 1;
    }

    std::cout << "Poblado " << options.data_dir << ": " << result.tables.size()
              << " tablas x " << result.rows_per_table << " filas (page_size="
              << options.page_size << ")\n";
    for (const sql::SeedTableReport& table : result.tables) {
        std::cout << "  " << table.table << ": " << table.rows << " filas";
        if (table.indexed) {
            std::cout << ", indice por " << table.key_column;
        } else {
            std::cout << ", sin indice";
        }
        std::cout << "\n";
    }
    std::cout << "manifest: " << result.manifest_path << "\n";
    return 0;
}
