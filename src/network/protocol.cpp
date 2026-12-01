#include "network/protocol.hpp"

#include <cerrno>
#include <cstring>
#include <sys/socket.h>

namespace sql {
namespace {

void putBe32(std::uint32_t value, std::uint8_t* out) {
    out[0] = static_cast<std::uint8_t>((value >> 24) & 0xFFu);
    out[1] = static_cast<std::uint8_t>((value >> 16) & 0xFFu);
    out[2] = static_cast<std::uint8_t>((value >> 8) & 0xFFu);
    out[3] = static_cast<std::uint8_t>(value & 0xFFu);
}

std::uint32_t getBe32(const std::uint8_t* in) {
    return (static_cast<std::uint32_t>(in[0]) << 24) |
           (static_cast<std::uint32_t>(in[1]) << 16) |
           (static_cast<std::uint32_t>(in[2]) << 8) |
           static_cast<std::uint32_t>(in[3]);
}

bool fail(std::string& error, const std::string& message) {
    error = message;
    return false;
}

}  // namespace

const char* statusName(WireStatus status) {
    switch (status) {
        case WireStatus::Ok:        return "OK";
        case WireStatus::Lexical:   return "LEXICO";
        case WireStatus::Syntactic: return "SINTACTICO";
        case WireStatus::Semantic:  return "SEMANTICO";
        case WireStatus::Execution: return "EJECUCION";
        case WireStatus::Internal:  return "INTERNO";
    }
    return "INTERNO";
}

WireStatus statusFromStage(ErrorStage stage) {
    switch (stage) {
        case ErrorStage::Lexical:   return WireStatus::Lexical;
        case ErrorStage::Syntactic: return WireStatus::Syntactic;
        case ErrorStage::Semantic:  return WireStatus::Semantic;
        case ErrorStage::Execution: return WireStatus::Execution;
    }
    return WireStatus::Internal;
}

bool encodeRequestFrame(const std::string& sql, std::vector<std::uint8_t>& out,
                        std::string& error) {
    if (sql.empty()) return fail(error, "la consulta esta vacia");
    if (sql.size() > kMaxRequestBytes) {
        return fail(error, "la consulta supera el limite de 1 MiB");
    }
    out.resize(4 + sql.size());
    putBe32(static_cast<std::uint32_t>(sql.size()), out.data());
    std::memcpy(out.data() + 4, sql.data(), sql.size());
    return true;
}

bool decodeRequestFrame(const std::vector<std::uint8_t>& frame, std::string& sql,
                        std::string& error) {
    if (frame.size() < 4) return fail(error, "trama de peticion truncada");
    const std::uint32_t length = getBe32(frame.data());
    if (length == 0) return fail(error, "la consulta esta vacia");
    if (length > kMaxRequestBytes) return fail(error, "la consulta supera el limite de 1 MiB");
    if (frame.size() != 4 + static_cast<std::size_t>(length)) {
        return fail(error, "el tamano de la trama no coincide con la cabecera");
    }
    sql.assign(reinterpret_cast<const char*>(frame.data() + 4), length);
    return true;
}

bool encodeResponseFrame(const Response& response, std::vector<std::uint8_t>& out,
                         std::string& error) {
    if (response.payload.size() > kMaxResponseBytes) {
        return fail(error, "la respuesta supera el limite de 64 MiB");
    }
    out.resize(5 + response.payload.size());
    out[0] = static_cast<std::uint8_t>(response.status);
    putBe32(static_cast<std::uint32_t>(response.payload.size()), out.data() + 1);
    std::memcpy(out.data() + 5, response.payload.data(), response.payload.size());
    return true;
}

bool decodeResponseFrame(const std::vector<std::uint8_t>& frame, Response& response,
                         std::string& error) {
    if (frame.size() < 5) return fail(error, "trama de respuesta truncada");
    const std::uint8_t raw_status = frame[0];
    if (raw_status > static_cast<std::uint8_t>(WireStatus::Internal)) {
        return fail(error, "estado de respuesta desconocido");
    }
    const std::uint32_t length = getBe32(frame.data() + 1);
    if (length > kMaxResponseBytes) return fail(error, "la respuesta supera el limite de 64 MiB");
    if (frame.size() != 5 + static_cast<std::size_t>(length)) {
        return fail(error, "el tamano de la trama no coincide con la cabecera");
    }
    response.status = static_cast<WireStatus>(raw_status);
    response.payload.assign(reinterpret_cast<const char*>(frame.data() + 5), length);
    return true;
}

bool readExact(int fd, void* data, std::size_t size, std::string& error,
               const volatile std::sig_atomic_t* interrupted) {
    auto* cursor = static_cast<std::uint8_t*>(data);
    std::size_t remaining = size;
    while (remaining > 0) {
        if (interrupted != nullptr && *interrupted != 0) {
            return fail(error, "operacion interrumpida");
        }
        const ssize_t received = ::recv(fd, cursor, remaining, 0);
        if (received == 0) return fail(error, "conexion cerrada por el peer");
        if (received < 0) {
            if (errno == EINTR) continue;
            return fail(error, std::string("fallo de lectura: ") + std::strerror(errno));
        }
        cursor += received;
        remaining -= static_cast<std::size_t>(received);
    }
    return true;
}

bool writeExact(int fd, const void* data, std::size_t size, std::string& error,
                const volatile std::sig_atomic_t* interrupted) {
    const auto* cursor = static_cast<const std::uint8_t*>(data);
    std::size_t remaining = size;
    while (remaining > 0) {
        if (interrupted != nullptr && *interrupted != 0) {
            return fail(error, "operacion interrumpida");
        }
#ifdef MSG_NOSIGNAL
        constexpr int flags = MSG_NOSIGNAL;
#else
        constexpr int flags = 0;
#endif
        const ssize_t sent = ::send(fd, cursor, remaining, flags);
        if (sent < 0) {
            if (errno == EINTR) continue;
            return fail(error, std::string("fallo de escritura: ") + std::strerror(errno));
        }
        if (sent == 0) return fail(error, "el socket dejo de aceptar datos");
        cursor += sent;
        remaining -= static_cast<std::size_t>(sent);
    }
    return true;
}

bool readRequest(int fd, std::string& sql, std::string& error) {
    std::uint8_t header[4];
    if (!readExact(fd, header, sizeof(header), error)) return false;
    const std::uint32_t length = getBe32(header);
    if (length == 0) return fail(error, "la consulta esta vacia");
    if (length > kMaxRequestBytes) return fail(error, "la consulta supera el limite de 1 MiB");
    sql.assign(length, '\0');
    if (!readExact(fd, &sql[0], length, error)) return false;
    return true;
}

bool writeResponse(int fd, const Response& response, std::string& error) {
    std::vector<std::uint8_t> frame;
    if (!encodeResponseFrame(response, frame, error)) return false;
    return writeExact(fd, frame.data(), frame.size(), error);
}

bool readResponse(int fd, Response& response, std::string& error,
                  const volatile std::sig_atomic_t* interrupted) {
    std::uint8_t header[5];
    if (!readExact(fd, header, sizeof(header), error, interrupted)) return false;
    if (header[0] > static_cast<std::uint8_t>(WireStatus::Internal)) {
        return fail(error, "estado de respuesta desconocido");
    }
    const std::uint32_t length = getBe32(header + 1);
    if (length > kMaxResponseBytes) return fail(error, "la respuesta supera el limite de 64 MiB");
    response.status = static_cast<WireStatus>(header[0]);
    response.payload.assign(length, '\0');
    if (length > 0 && !readExact(fd, &response.payload[0], length, error, interrupted)) {
        return false;
    }
    return true;
}

}  // namespace sql
