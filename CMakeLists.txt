cmake_minimum_required(VERSION 3.16)
project(phase1_btree)

# Debug por defecto al desarrollar: mantiene vivos los assert de error de programacion
# (asInt() sobre un VARCHAR, bytes.size() < 2). La tupla de 0 campos NO entra en la lista:
# devuelve Status::PreconditionFailed y se testea sin fork (cambio 40). El desborde de un nodo
# tampoco depende del build: serialize() devuelve Status::NodeOverflow, asi que se detecta con
# -DNDEBUG. Por eso el benchmark se puede (y se debe) medir en RelWithDebInfo.
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "" FORCE)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(-Wall -Wextra)     # "listo" exige compilar sin warnings nuevos
find_package(Threads REQUIRED)

option(EDA_ENABLE_TSAN "Compilar con ThreadSanitizer para las pruebas de concurrencia" OFF)
if(EDA_ENABLE_TSAN)
  add_compile_options(-fsanitize=thread -g -fno-omit-frame-pointer)
  add_link_options(-fsanitize=thread)
endif()

# La implementacion vive en una libreria estatica y los dos ejecutables la linkean. Sin esto
# el target tests no tendria los .cpp de src/ y ningun test podria llamar a nada: se
# linkearia contra las DECLARACIONES de los headers y fallaria con "undefined reference".
# src/main.cpp queda AFUERA de la libreria porque trae su propio main().
add_library(phase1_core STATIC
  src/storage/Value.cpp  src/storage/Tuple.cpp      src/storage/SlottedPage.cpp
  src/storage/PageManager.cpp src/storage/HeapFile.cpp
  src/index/BTreeNode.cpp src/index/BTreeWrite.cpp src/index/BTreeRead.cpp
  src/index/TreePrinter.cpp
  src/bench/Metrics.cpp  src/bench/DataGen.cpp      src/bench/Benchmark.cpp
  src/lexer/token.cpp    src/lexer/lexer.cpp
  src/parser_ll1/grammar.cpp src/parser_ll1/parser.cpp
  src/semantic_analyzer/catalog.cpp src/semantic_analyzer/ast_builder.cpp src/semantic_analyzer/semantic.cpp
  src/semantic_analyzer/pipeline.cpp
)
# Fuentes explicitas. NUNCA GLOB: anadir un archivo despues genera conflictos.
target_include_directories(phase1_core PUBLIC src)

# Fase E + red: la ejecucion y el servidor comparten el front-end y el almacenamiento de
# phase1_core. Threads::Threads se propaga a servidor, cliente y suites.
add_library(phase2_core STATIC
  src/execution_engine/scalar.cpp src/execution_engine/literal.cpp src/execution_engine/evaluator.cpp
  src/execution_engine/storage_engine.cpp src/execution_engine/executor.cpp
  src/execution_engine/formatter.cpp src/execution_engine/seeder.cpp
  src/execution_engine/database_manager.cpp
  src/network/protocol.cpp src/network/query_service.cpp
  src/network/tcp_server.cpp src/network/tcp_client.cpp
)
target_link_libraries(phase2_core PUBLIC phase1_core Threads::Threads)
target_include_directories(phase2_core PUBLIC src)

add_executable(main src/main.cpp)
target_link_libraries(main PRIVATE phase1_core)

# CLI del analizador lexico (Practica 4): lee SQL de un archivo o de stdin e imprime
# los tokens. Trae su propio main(), por eso NO entra en phase1_core.
add_executable(lexer src/lexer/lexer_cli.cpp)
target_link_libraries(lexer PRIVATE phase1_core)

# CLI del analizador sintactico LL(1) (Practica 5): lee una consulta SQL de un
# archivo o de stdin, imprime la traza de la pila y acepta/rechaza la consulta.
# --grammar vuelca producciones, FIRST/FOLLOW y la tabla LL(1). Trae su propio
# main(), por eso NO entra en phase1_core.
add_executable(parser src/parser_ll1/parser_cli.cpp)
target_link_libraries(parser PRIVATE phase1_core)

# CLI del analizador semantico (Practica 6): lee una consulta SQL, la valida contra el
# catalogo y, si es valida, imprime el AST decorado con tipos. --schema carga el catalogo
# desde CSV. Trae su propio main(), por eso NO entra en phase1_core.
add_executable(semantic src/semantic_analyzer/semantic_cli.cpp)
target_link_libraries(semantic PRIVATE phase1_core)

# Poblador del trabajo final: crea data/ e index/ para todas las tablas del catalogo.
add_executable(db_seed src/execution_engine/db_seed.cpp)
target_link_libraries(db_seed PRIVATE phase2_core)

# Servidor y cliente de la Fase F.
add_executable(db_server src/network/db_server.cpp)
target_link_libraries(db_server PRIVATE phase2_core)
add_executable(db_client src/network/db_client.cpp)
target_link_libraries(db_client PRIVATE phase2_core)

add_executable(tests
  tests/test_main.cpp
  tests/test_value.cpp tests/test_tuple.cpp
  tests/test_storage.cpp tests/test_datagen.cpp
  tests/test_tree_printer.cpp
  tests/test_page_manager.cpp
  tests/test_btree_node.cpp tests/test_btree_write.cpp
  tests/test_btree_read.cpp tests/test_tree_invariants.cpp
)
# OJO: tests/ esta en la raiz, no en src/. Ver el arbol de arriba.
target_link_libraries(tests PRIVATE phase2_core)

# Tests del lexico (Practica 4). Cada uno trae su propio main() y su propio juego de
# macros CHECK, asi que son EJECUTABLES APARTE y no entran en el target 'tests' (que
# despacha por --suite con TestHarness.h). Se migraran a ese harness cuando convenga.
add_executable(test_lexer tests/test_lexer.cpp)
target_link_libraries(test_lexer PRIVATE phase1_core)
add_executable(test_token tests/test_token.cpp)
target_link_libraries(test_token PRIVATE phase1_core)
add_executable(test_parser tests/test_parser.cpp)
target_link_libraries(test_parser PRIVATE phase1_core)
add_executable(test_catalog tests/test_catalog.cpp)
target_link_libraries(test_catalog PRIVATE phase1_core)
add_executable(test_ast tests/test_ast.cpp)
target_link_libraries(test_ast PRIVATE phase1_core)
add_executable(test_semantic tests/test_semantic.cpp)
target_link_libraries(test_semantic PRIVATE phase1_core)
add_executable(test_seeder tests/test_seeder.cpp)
target_link_libraries(test_seeder PRIVATE phase2_core)
add_executable(test_scalar tests/test_scalar.cpp)
target_link_libraries(test_scalar PRIVATE phase2_core)
add_executable(test_literal tests/test_literal.cpp)
target_link_libraries(test_literal PRIVATE phase2_core)
add_executable(test_evaluator tests/test_evaluator.cpp)
target_link_libraries(test_evaluator PRIVATE phase2_core)
add_executable(test_storage_engine tests/test_storage_engine.cpp)
target_link_libraries(test_storage_engine PRIVATE phase2_core)
add_executable(test_executor tests/test_executor.cpp)
target_link_libraries(test_executor PRIVATE phase2_core)
add_executable(test_protocol tests/test_protocol.cpp)
target_link_libraries(test_protocol PRIVATE phase2_core)
add_executable(test_server tests/test_server.cpp)
target_link_libraries(test_server PRIVATE phase2_core)

target_include_directories(tests PRIVATE tests)
enable_testing()
add_test(NAME value         COMMAND tests --suite value)
add_test(NAME tuple         COMMAND tests --suite tuple)
add_test(NAME datagen       COMMAND tests --suite datagen)
add_test(NAME storage       COMMAND tests --suite storage)
add_test(NAME tree_printer  COMMAND tests --suite tree_printer)
add_test(NAME page_manager  COMMAND tests --suite page_manager)
add_test(NAME btree_node    COMMAND tests --suite btree_node)
add_test(NAME btree_write   COMMAND tests --suite btree_write)
add_test(NAME btree_read    COMMAND tests --suite btree_read)
add_test(NAME invariants    COMMAND tests --suite invariants)
# Un add_test por suite: una suite roja se ve sola en el informe de CI.
add_test(NAME lexer         COMMAND test_lexer)
add_test(NAME token         COMMAND test_token)
add_test(NAME parser        COMMAND test_parser)
add_test(NAME catalog       COMMAND test_catalog)
add_test(NAME ast           COMMAND test_ast)
add_test(NAME semantic      COMMAND test_semantic)
add_test(NAME seeder        COMMAND test_seeder)
add_test(NAME scalar        COMMAND test_scalar)
add_test(NAME literal       COMMAND test_literal)
add_test(NAME evaluator     COMMAND test_evaluator)
add_test(NAME storage_engine COMMAND test_storage_engine)
add_test(NAME executor     COMMAND test_executor)
add_test(NAME protocol     COMMAND test_protocol)
add_test(NAME server       COMMAND test_server)
