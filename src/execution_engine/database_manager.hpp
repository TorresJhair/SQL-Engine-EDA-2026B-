#pragma once

#include "semantic_analyzer/ast.hpp"
#include "semantic_analyzer/catalog.hpp"

#include <cstddef>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>

namespace sql {

// Lock lector/escritor JUSTO de una tabla. std::shared_mutex en glibc es pthread_rwlock,
// que prefiere a los lectores: con SELECT continuos un INSERT/DELETE podria no entrar
// nunca. El torniquete lo evita: el escritor que espera se queda con `turnstile`, asi los
// lectores nuevos hacen cola detras de el en vez de adelantarse.
class TableLock {
public:
    class ReadGuard {
    public:
        explicit ReadGuard(TableLock& lock) : lock_(lock) {
            std::lock_guard<std::mutex> pass(lock_.turnstile_);
            lock_.rw_.lock_shared();
        }
        ~ReadGuard() { lock_.rw_.unlock_shared(); }
        ReadGuard(const ReadGuard&) = delete;
        ReadGuard& operator=(const ReadGuard&) = delete;

    private:
        TableLock& lock_;
    };

    class WriteGuard {
    public:
        explicit WriteGuard(TableLock& lock) : lock_(lock) {
            std::lock_guard<std::mutex> pass(lock_.turnstile_);  // bloquea lectores nuevos
            lock_.rw_.lock();                                    // espera a los que estaban
        }
        ~WriteGuard() { lock_.rw_.unlock(); }
        WriteGuard(const WriteGuard&) = delete;
        WriteGuard& operator=(const WriteGuard&) = delete;

    private:
        TableLock& lock_;
    };

private:
    std::mutex turnstile_;
    std::shared_mutex rw_;
};

// Una base de datos abierta: un directorio con catalog.csv, data/ e index/.
//
// Es el UNICO estado que comparten los hilos del servidor. Debajo de esto (TableScanner,
// PageManager, BTree) todo se crea por operacion y no es thread-safe. Por eso el lock se
// toma aqui ANTES de abrir los archivos, y cada operacion lee el FileMeta fresco del disco.
//
// Orden de locks, siempre: catalog_mutex -> tableLock(t). Nunca al reves (evita deadlock).
//   - SELECT:       shared(catalogo)  + ReadGuard(tabla)  -> varios lectores a la vez
//   - INSERT/DELETE: shared(catalogo) + WriteGuard(tabla) -> un escritor por tabla
//   - CREATE TABLE: unique(catalogo)                    -> el esquema cambia solo
struct Database {
    std::string dir;
    std::shared_mutex catalog_mutex;
    Catalog catalog;  // protegido por catalog_mutex

    // Lock de la tabla (nombre sin distinguir mayusculas). Se crea la primera vez y nunca
    // se borra, asi la referencia queda valida.
    TableLock& tableLock(const std::string& table);

    // CREATE TABLE ya analizado. El que llama DEBE tener unique(catalog_mutex). Crea el
    // heap y, si hay PK, el indice (BTree::open arma la hoja raiz vacia), guarda
    // catalog.csv y recien entonces publica la tabla en `catalog`. Si algo falla, el
    // catalogo en memoria queda como estaba.
    bool createTable(const CreateTableStmt& stmt, std::size_t page_size, std::string& error);

private:
    std::mutex table_mutexes_guard_;
    std::unordered_map<std::string, std::unique_ptr<TableLock>> table_mutexes_;
};

class DatabaseManager {
public:
    // `root` es el --data-dir. La base "" es la raiz misma (compatibilidad con db_seed);
    // las demas viven en <root>/<nombre>/. `root_catalog` es el catalogo ya cargado de la raiz.
    DatabaseManager(std::string root, Catalog root_catalog);

    // Devuelve la base abierta, cargandola de su catalog.csv la primera vez. nullptr y
    // `error` si no existe. El puntero vive lo mismo que el DatabaseManager.
    Database* open(const std::string& name, std::string& error);

    // CREATE DATABASE: crea <root>/<nombre>/{data,index} y un catalog.csv vacio. El nombre
    // llega del lexer como IDENTIFIER (letras, digitos y _), asi que no escapa de root.
    bool create(const std::string& name, std::string& error);

    const std::string& root() const { return root_; }

private:
    std::string root_;
    std::mutex databases_guard_;
    std::unordered_map<std::string, std::unique_ptr<Database>> databases_;
};

}  // namespace sql
