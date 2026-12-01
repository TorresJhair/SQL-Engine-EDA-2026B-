#pragma once

#include "semantic_analyzer/pipeline.hpp"

#include <csignal>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace sql {

// Una peticion es [len:u32 BE][sql UTF-8]. El limite evita reservar memoria por una
// cabecera corrupta; una consulta normal no se acerca a 1 MiB.
constexpr std::uint32_t kMaxRequestBytes = 1024u * 1024u;
// El servidor limita tambien la respuesta para que un cliente no intente reservar 4 GiB
// si recibe una cabecera manipulada.
constexpr std::uint32_t kMaxResponseBytes = 64u * 1024u * 1024u;

enum class WireStatus : std::uint8_t {
    Ok = 0,
    Lexical = 1,
    Syntactic = 2,
    Semantic = 3,
    Execution = 4,
    Internal = 5,
};

struct Response {
    WireStatus status = WireStatus::Internal;
    std::string payload;
};

const char* statusName(WireStatus status);
WireStatus statusFromStage(ErrorStage stage);

// Tramas completas en memoria. Se usan en los tests y para escribir/leer por socket.
bool encodeRequestFrame(const std::string& sql, std::vector<std::uint8_t>& out,
                        std::string& error);
bool decodeRequestFrame(const std::vector<std::uint8_t>& frame, std::string& sql,
                        std::string& error);
bool encodeResponseFrame(const Response& response, std::vector<std::uint8_t>& out,
                         std::string& error);
bool decodeResponseFrame(const std::vector<std::uint8_t>& frame, Response& response,
                         std::string& error);

// I/O de socket. Leen/escriben hasta completar el tamano (TCP puede fragmentar).
bool readExact(int fd, void* data, std::size_t size, std::string& error,
               const volatile std::sig_atomic_t* interrupted = nullptr);
bool writeExact(int fd, const void* data, std::size_t size, std::string& error,
                const volatile std::sig_atomic_t* interrupted = nullptr);
bool readRequest(int fd, std::string& sql, std::string& error);
bool writeResponse(int fd, const Response& response, std::string& error);
bool readResponse(int fd, Response& response, std::string& error,
                  const volatile std::sig_atomic_t* interrupted = nullptr);

}  // namespace sql
