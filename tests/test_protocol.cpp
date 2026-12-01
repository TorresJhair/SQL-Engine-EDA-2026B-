#include "network/protocol.hpp"

#include <cstdint>
#include <cstring>
#include <iostream>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <vector>

namespace {
int passed = 0;
int failed = 0;

#define CHECK(name, condition) do { \
    if (condition) { ++passed; std::cout << "[OK]   " << name << '\n'; } \
    else { ++failed; std::cout << "[FAIL] " << name << " (linea " << __LINE__ << ")\n"; } \
} while (false)

void putBe32(std::uint32_t value, std::uint8_t* out) {
    out[0] = static_cast<std::uint8_t>((value >> 24) & 0xFFu);
    out[1] = static_cast<std::uint8_t>((value >> 16) & 0xFFu);
    out[2] = static_cast<std::uint8_t>((value >> 8) & 0xFFu);
    out[3] = static_cast<std::uint8_t>(value & 0xFFu);
}

void setTimeout(int fd) {
    timeval timeout{};
    timeout.tv_sec = 2;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
}

bool writeBytes(int fd, const std::uint8_t* data, std::size_t size) {
    std::size_t done = 0;
    while (done < size) {
        const ssize_t sent = ::send(fd, data + done, size - done, MSG_NOSIGNAL);
        if (sent <= 0) return false;
        done += static_cast<std::size_t>(sent);
    }
    return true;
}

}  // namespace

int main() {
    {
        std::vector<std::uint8_t> frame;
        std::string error;
        CHECK("encodeRequest acepta SQL",
              sql::encodeRequestFrame("SELECT 1;", frame, error));
        CHECK("cabecera BE contiene el largo", frame.size() == 4 + 9 &&
                                                frame[0] == 0 && frame[1] == 0 &&
                                                frame[2] == 0 && frame[3] == 9);
        std::string decoded;
        CHECK("decodeRequest recupera SQL",
              sql::decodeRequestFrame(frame, decoded, error) && decoded == "SELECT 1;");
    }
    {
        std::vector<std::uint8_t> frame;
        std::string error;
        CHECK("encodeRequest rechaza vacio",
              !sql::encodeRequestFrame("", frame, error));
        const std::string too_long(sql::kMaxRequestBytes + 1, 'a');
        CHECK("encodeRequest rechaza mas de 1 MiB",
              !sql::encodeRequestFrame(too_long, frame, error));
    }
    {
        std::vector<std::uint8_t> frame(4, 0);
        std::string decoded;
        std::string error;
        CHECK("decodeRequest rechaza largo cero",
              !sql::decodeRequestFrame(frame, decoded, error));
        frame.resize(4 + 2);
        putBe32(3, frame.data());
        CHECK("decodeRequest rechaza cabecera que no coincide",
              !sql::decodeRequestFrame(frame, decoded, error));
    }
    {
        sql::Response response{sql::WireStatus::Ok, "filas=0 tiempo_ms=0.000\n"};
        std::vector<std::uint8_t> frame;
        std::string error;
        CHECK("encodeResponse conserva estado y payload",
              sql::encodeResponseFrame(response, frame, error) &&
                  frame[0] == static_cast<std::uint8_t>(sql::WireStatus::Ok));
        sql::Response decoded;
        CHECK("decodeResponse reconstruye estado y payload",
              sql::decodeResponseFrame(frame, decoded, error) &&
                  decoded.status == sql::WireStatus::Ok &&
                  decoded.payload == response.payload);
    }
    {
        std::vector<std::uint8_t> frame(5, 0);
        frame[0] = 9;
        sql::Response response;
        std::string error;
        CHECK("decodeResponse rechaza estado desconocido",
              !sql::decodeResponseFrame(frame, response, error));
    }
    {
        CHECK("stage lexico mapea a 1",
              sql::statusFromStage(sql::ErrorStage::Lexical) == sql::WireStatus::Lexical);
        CHECK("stage sintactico mapea a 2",
              sql::statusFromStage(sql::ErrorStage::Syntactic) == sql::WireStatus::Syntactic);
        CHECK("stage semantico mapea a 3",
              sql::statusFromStage(sql::ErrorStage::Semantic) == sql::WireStatus::Semantic);
        CHECK("stage ejecucion mapea a 4",
              sql::statusFromStage(sql::ErrorStage::Execution) == sql::WireStatus::Execution);
        CHECK("nombre de estado OK", std::string(sql::statusName(sql::WireStatus::Ok)) == "OK");
    }

    int fds[2] = {-1, -1};
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) {
        std::cerr << "no se pudo crear socketpair\n";
        return 1;
    }
    setTimeout(fds[0]);
    setTimeout(fds[1]);

    {
        std::vector<std::uint8_t> frame;
        std::string error;
        sql::encodeRequestFrame("SELECT id FROM estudiantes WHERE id = 5;", frame, error);
        CHECK("escritura fragmentada en dos trozos",
              writeBytes(fds[0], frame.data(), 2) &&
                  writeBytes(fds[0], frame.data() + 2, frame.size() - 2));
        std::string sql;
        CHECK("readRequest reconstruye la peticion fragmentada",
              sql::readRequest(fds[1], sql, error) &&
                  sql == "SELECT id FROM estudiantes WHERE id = 5;");
    }
    {
        std::vector<std::uint8_t> first;
        std::vector<std::uint8_t> second;
        std::string error;
        sql::encodeRequestFrame("SELECT 1;", first, error);
        sql::encodeRequestFrame("SELECT 2;", second, error);
        std::vector<std::uint8_t> joined = first;
        joined.insert(joined.end(), second.begin(), second.end());
        CHECK("dos peticiones en el mismo flujo", writeBytes(fds[0], joined.data(), joined.size()));
        std::string one;
        std::string two;
        CHECK("primera peticion del flujo",
              sql::readRequest(fds[1], one, error) && one == "SELECT 1;");
        CHECK("segunda peticion del flujo",
              sql::readRequest(fds[1], two, error) && two == "SELECT 2;");
    }
    {
        std::uint8_t zero[4] = {0, 0, 0, 0};
        CHECK("peticion de largo cero llega al socket", writeBytes(fds[0], zero, 4));
        std::string sql;
        std::string error;
        CHECK("readRequest rechaza largo cero",
              !sql::readRequest(fds[1], sql, error) && error.find("vacia") != std::string::npos);
    }
    {
        std::uint8_t too_long[4];
        putBe32(sql::kMaxRequestBytes + 1, too_long);
        CHECK("peticion demasiado larga llega al socket", writeBytes(fds[0], too_long, 4));
        std::string sql;
        std::string error;
        CHECK("readRequest rechaza mas de 1 MiB",
              !sql::readRequest(fds[1], sql, error) && error.find("1 MiB") != std::string::npos);
    }
    {
        sql::Response response{sql::WireStatus::Semantic, "linea 1, columna 8: columna invalida"};
        std::string error;
        CHECK("writeResponse escribe la trama",
              sql::writeResponse(fds[0], response, error));
        sql::Response decoded;
        CHECK("readResponse lee la trama",
              sql::readResponse(fds[1], decoded, error) &&
                  decoded.status == sql::WireStatus::Semantic &&
                  decoded.payload == response.payload);
    }

    ::close(fds[0]);
    ::close(fds[1]);

    std::cout << "Resumen: " << passed << " OK, " << failed << " FAIL\n";
    return failed == 0 ? 0 : 1;
}
