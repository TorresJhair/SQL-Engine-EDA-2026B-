# Plan de ejecución — Trabajo Final

**Motor de Ejecución SQL en Disco y Servidor Concurrente**

Fecha de entrega: **miércoles 9/dic** · Exposición: **viernes 11/dic**
Base verificada: `main` compila y **16/16 suites de CTest en verde**.

---

## 1. Objetivo y punto de partida

El compilador ya está terminado (lexer, parser LL(1), catálogo, AST, analizador
semántico). El trabajo final consiste en **ejecutar** ese AST sobre datos reales en
disco y **exponerlo** por red a varios clientes concurrentes.

```
Cliente_i (TCP) --Hilo i--> Lexer → Parser → Semántico --Sync--> Ejecutor en Disco → Respuesta_i
```

### Resumen de faltantes

| Entregable | Estado | Trabajo |
|---|---|---|
| 1. Integración Disco-Catálogo | ~40% | Extender `Value`, enriquecer catálogo, adaptador por hilo |
| 2. Evaluador y Ejecutor AST | 0% | `ExpressionEvaluator`, `QueryExecutor`, ordinales en el AST |
| 3. Servidor TCP concurrente | 0% | `db_server`, `db_client`, protocolo, hilos |
| 4. Pruebas de carga/concurrencia | 0% | Poblador 3×1000+, pruebas concurrentes |
| 5. Informe y repositorio | ~50% | Informe integral + PDF, README |
| 6. Exposición | 0% | Demo en vivo |

### Prerrequisitos bloqueantes

1. **`Value` solo soporta `Int` y `VarChar`** (`src/storage/Value.h:12-25`,
   `ValueKind` en `src/common/Types.h:37`). El ejecutor debe leer
   `INT/FLOAT/VARCHAR/BOOLEAN`.
2. **El AST no tiene `ordinal`** (`src/semantic/ast.hpp:20,31`). El ejecutor necesita
   `Tuple::at(ordinal)`.
3. **No hay literales booleanos** (`TRUE`/`FALSE`); la gramática tiene 39 producciones.
4. **El catálogo no conoce la ruta física ni la columna clave** (`src/semantic/catalog.hpp:23-29`).

---

## 2. Principios de diseño

### 2.1 Capas (sin ciclos)

```
common/ storage/ index/            Fase 1 (no dependen de nada)
lexer/ parser_ll1/                 P4-P5
semantic/                          P6  (no depende de storage)
execution_engine/                  nuevo: depende de semantic + storage + index
network/                           nuevo: depende de execution_engine
db_server, db_client               ejecutables (main propio)
```

### 2.2 Modelo de concurrencia (clave para la rúbrica)

`PageManager` **no guarda un descriptor abierto**: cada `read()`/`write()` abre el
archivo (`src/storage/PageManager.cpp:139`). Solo muta contadores `mutable` no atómicos.
Por eso:

- **Una instancia de `PageManager`/`HeapFile`/`BTree` por hilo** (o por sesión),
  apuntando al mismo archivo. Aislamiento total de cursores y contadores.
- **El `Catalog` es inmutable** tras cargarse y se comparte en solo lectura entre
  hilos (seguro: no hay escrituras concurrentes).
- No se comparte ningún `PageManager` entre hilos; así no hace falta `shared_mutex`
  para lectura y se evita la carrera sobre `page_reads_`.
- `SIGPIPE` ignorado en el servidor; cada conexión en su propio `std::thread`.

### 2.3 Contrato de ejecución

- Proyección **por ordinal** ya resuelto en el AST.
- `WHERE` se evalúa en postorden con promoción `INT → FLOAT`.
- Índice **solo** para `columna_clave = literal_INT` (top-level de una cadena de `AND`),
  porque `BTree::search` es solo igualdad (`src/index/BTree.h:36`). El resto → `Scan`.
- Nunca se propaga una excepción fuera del worker: se convierte en respuesta `ERROR`.

---

## 3. Estructura de carpetas objetivo

```
src/
  execution_engine/
    scalar.hpp/.cpp          Scalar (variant) + promociones + comparaciones
    storage_engine.hpp/.cpp  TableScanner por hilo (heap + BTree)
    evaluator.hpp/.cpp       ExpressionEvaluator (postorden, stateless)
    executor.hpp/.cpp        QueryExecutor + QueryResult
    formatter.hpp/.cpp       tabla de texto, conteo de filas, tiempo
    seeder.hpp/.cpp          pobla 3 tablas x >=1000 registros
    db_seed.cpp              ejecutable de poblado
  network/
    protocol.hpp/.cpp        framing length-prefixed + lectura fragmentada
    tcp_server.hpp/.cpp      TCPServer multihilo
    tcp_client.hpp/.cpp      TCPClient (REPL)
    db_server.cpp            ejecutable servidor
    db_client.cpp            ejecutable cliente
  semantic/                  (existente, se enriquece)
tests/
  test_value_types.cpp       FLOAT/BOOLEAN
  test_evaluator.cpp
  test_executor.cpp
  test_storage_engine.cpp
  test_protocol.cpp
  test_server.cpp            integración + concurrencia
```

Datos generados en tiempo de ejecución (no se versionan): `data/<tabla>.db`,
`index/<tabla>.db`.

---

## 4. Fases de ejecución

Cada fase termina con build limpio, tests verdes y commit propio.

### Fase A — Extender `Value` a FLOAT y BOOLEAN

**Archivos:** `src/common/Types.h`, `src/storage/Value.h`, `src/storage/Value.cpp`,
`tests/test_value_types.cpp` (+ ajustar `tests/test_value.cpp`).

Tareas:
- `ValueKind { Int=0, VarChar=1, Float=2, Bool=3 }`.
- Constructores `Value(double)`, `Value(bool)`; getters `asFloat()`, `asBool()`.
- Serialización: tag 2 + `len=8` (IEEE-754 por bytes little-endian, sin `memcpy`);
  tag 3 + `len=1`.
- `serializedSize()` y `deserialize()` válidos para los cuatro tags.
- Pruebas de round-trip, tamaño serializado y bytes truncados/tag inválido.

**Aceptación:** round-trip de los 4 tipos; `ctest` sigue verde; `Tuple`/`SlottedPage`
sin cambios (son genéricos en bytes).

### Fase B — Catálogo físico + ordinales en el AST

**Archivos:** `src/semantic/catalog.hpp/.cpp`, `src/semantic/ast.hpp`,
`src/semantic/semantic.cpp`, `src/semantic/README.md`, `tests/test_catalog.cpp`,
`tests/test_semantic.cpp`.

Tareas:
- `Table`: añadir `heap_path`, `index_path`, `key_ordinal`.
  - Derivar rutas: `data/<tabla>.db` e `index/<tabla>.db`.
  - `key_ordinal` = ordinal de la columna `pk` (validar que sea `INT`).
- `AstNode` (columna): añadir `int ordinal = -1`.
- `ProjItem`: añadir `int ordinal = -1`.
- `analyze()` rellena `ordinal` de proyección y de cada `Column` del `WHERE`.
- `printDecoratedAst()` muestra el ordinal.
- Formato CSV sin cambios: PK marca la clave; rutas derivadas del nombre.

**Aceptación:** una consulta decorada expone `nombre [VARCHAR, #1]`; el ejecutor puede
mapear a `Tuple::at` sin volver a buscar en el catálogo.

### Fase C — Literales `TRUE` / `FALSE`

**Archivos:** `src/lexer/token.hpp`, `token.cpp`, `lexer.cpp`,
`src/parser_ll1/grammar.cpp`, `grammar.md`, `src/semantic/ast.hpp`,
`ast_builder.cpp`, `semantic.cpp`, `INFORME_PRACTICA5.md`, `README.md`,
`tests/test_lexer.cpp`, `tests/test_ast.cpp`, `tests/test_semantic.cpp`.

Tareas:
- Tokens `KEYWORD_TRUE`, `KEYWORD_FALSE` (enum + `tokenTypeName` + `keywords()`).
- Gramática: producciones **40 y 41** al final (`primario → KEYWORD_TRUE | KEYWORD_FALSE`),
  sin renumerar 1–39; añadirlas a `allTerminals()` y a los FIRST documentados.
- `AstNode::Kind::BoolLit`; el builder crea el literal booleano.
- El semántico tipa los literales como `Boolean`.
- Documentar que `true`/`false` pasan a ser reservadas.

**Aceptación:** `SELECT * FROM estudiantes WHERE activo = TRUE;` es válida y se ejecuta;
`./build/parser --grammar` reporta **41 producciones y 0 conflictos**.

### Fase D — Poblador de datos (3 tablas × ≥1000)

**Archivos:** `src/execution_engine/seeder.hpp/.cpp`, `db_seed.cpp`,
`CMakeLists.txt`, `tests/test_seeder.cpp`.

Tareas:
- Generar de forma determinista `estudiantes`, `cursos`, `matriculas` según el catálogo.
- Por tabla: abrir `data/<tabla>.db` con `PageManager`, insertar ≥1000 `Tuple`, `flush`,
  arreglar `RowID`, abrir `index/<tabla>.db` y `BTree::bulkLoad` sobre la columna clave.
- CLI `db_seed --rows 1000 --page-size 4096 --data-dir . --schema <csv>`.
- Validar al final: `recordCount()`, `BTree::size()` y una búsqueda de control.

**Aceptación:** `db_seed` deja las 3 tablas pobladas e indexadas; una búsqueda por clave
devuelve exactamente la fila sembrada.

### Fase E — Motor de ejecución

**Archivos:** `execution_engine/scalar.*`, `evaluator.*`, `storage_engine.*`,
`executor.*`, `formatter.*`, `tests/test_evaluator.cpp`, `test_executor.cpp`,
`test_storage_engine.cpp`.

Tareas:
- **`Scalar`**: `variant<int32_t,double,std::string,bool>` + `DataType`; conversión
  desde `Value`; reglas de promoción y comparación (mismo criterio que el semántico).
- **`ExpressionEvaluator`**: postorden sobre `AstNode`; `Column → tuple.at(ordinal)`;
  `Unary`; `Binary` aritmético/relacional/lógico. Sin estado compartido.
- **`StorageEngine`/`TableScanner`** (por hilo): abre `PageManager` de heap e índice;
  `scanAll()`; `scanByIndex(key)` cuando el `WHERE` tenga `columna_clave = INT`.
- **`QueryExecutor`**: elige índice vs scan, filtra, proyecta por ordinal, mide tiempo
  con `std::chrono`, devuelve `QueryResult{columns, rows, row_count, elapsed_ms, error}`.
  Atrapa excepciones y las convierte en `error`.
- **`formatter`**: tabla de texto, total de filas, tiempo en ms.

**Aceptación:** filtros simples/compuestos, `SELECT *`/parcial, promoción INT→FLOAT,
0 filas sin error, y camino indexado vs scan verificados en tests.

### Fase F — Red concurrente

**Archivos:** `network/protocol.*`, `tcp_server.*`, `tcp_client.*`, `db_server.cpp`,
`db_client.cpp`, `CMakeLists.txt`, `tests/test_protocol.cpp`, `test_server.cpp`.

Protocolo (documentar en `docs/protocolo.md`):
- Trama: `[status:u8][len:u32 BE][payload]`; petición `0x01` = SQL, respuesta
  `0x02` = OK (texto tabulado), `0x03` = ERROR.
- Lectura en bucle hasta completar `len` (soporta fragmentación TCP).

Tareas:
- `TCPServer`: `socket/bind/listen/accept`; un `std::thread` por cliente; `SO_REUSEADDR`;
  `SIGPIPE` ignorado; limpieza de hilo al desconectar.
- Cada worker tiene su propio `StorageEngine` (PageManagers propios) y usa el `Catalog`
  compartido en solo lectura; abre la tabla por consulta o la cachea por sesión.
- Aislamiento: SQL inválido → respuesta `ERROR`, la conexión sigue viva; desconexión
  abrupta → se libera el hilo sin afectar a los demás.
- `TCPClient`: REPL; acumula hasta `;`, envía, imprime tabla/errores; maneja Ctrl+C.
- `CMake`: `find_package(Threads REQUIRED)`; `target_link_libraries(... Threads::Threads)`;
  targets `db_server` y `db_client`.

**Aceptación:** 5 clientes simultáneos sobre la misma tabla reciben exactamente su
resultado, sin mezcla de tramas ni caídas; un cliente con SQL inválido no afecta al resto.

### Fase G — Pruebas de carga y concurrencia

**Archivos:** `tests/test_server.cpp`, `scripts/stress_clients.sh`.

Tareas:
- Unitarias de `Scalar`, evaluador, ejecutor, seeder y protocolo.
- Integración: levantar `db_server` en puerto efímero; 5 clientes concurrentes;
  comparar resultados con la ejecución secuencial de referencia.
- Caos: consultas inválidas intercaladas, cierre abrupto de un cliente, consulta de 0 filas.
- Verificar con `-fsanitize=thread` (build aparte) que no hay *data races*.

**Aceptación:** todos los tests verdes y TSan limpio en la prueba concurrente.

### Fase H — Informe, README y exposición

**Archivos:** `INFORME_TRABAJO_FINAL.md` (+ PDF), `README.md`, `docs/protocolo.md`,
`docs/figures/*.dot|png`.

Tareas:
- Diagrama de arquitectura cliente-servidor multihilo (Graphviz).
- Estrategia de sincronización (PageManager por hilo, catálogo inmutable).
- Descripción del protocolo y capturas de ejecución concurrente.
- README: compilar, sembrar, levantar servidor, conectar clientes, ejecutar pruebas.
- Ensayo de demo en vivo (compilar desde cero + 5 clientes + errores).

**Aceptación:** PDF subido al aula y presente en el repo; demo reproducible en <10 min.

---

## 5. Cambios de CMake

```cmake
find_package(Threads REQUIRED)

add_library(phase1_core STATIC
  # ... existentes ...
  src/execution_engine/seeder.cpp src/execution_engine/scalar.cpp
  src/execution_engine/evaluator.cpp src/execution_engine/storage_engine.cpp
  src/execution_engine/executor.cpp src/execution_engine/formatter.cpp
  src/network/protocol.cpp src/network/tcp_server.cpp src/network/tcp_client.cpp
)

add_executable(db_seed   src/execution_engine/db_seed.cpp)
add_executable(db_server src/network/db_server.cpp)
add_executable(db_client src/network/db_client.cpp)
foreach(t db_seed db_server db_client)
  target_link_libraries(${t} PRIVATE phase1_core Threads::Threads)
endforeach()

add_executable(test_value_types tests/test_value_types.cpp)
add_executable(test_evaluator   tests/test_evaluator.cpp)
add_executable(test_executor    tests/test_executor.cpp)
add_executable(test_storage_engine tests/test_storage_engine.cpp)
add_executable(test_protocol    tests/test_protocol.cpp)
add_executable(test_server      tests/test_server.cpp)
# add_test(...) para cada uno
```

Sin `GLOB`; fuentes explícitas.

---

## 6. Matriz de pruebas (rúbrica)

| Requisito | Prueba |
|---|---|
| Proyección total/parcial | `test_executor`: `SELECT *` vs columnas |
| Filtros simples/compuestos | `test_executor`: `= <> < > <= >=`, `AND`, `OR`, paréntesis |
| Distintos tipos | `test_executor`: INT, FLOAT, VARCHAR, BOOLEAN |
| 0 filas | `test_executor`: filtro sin coincidencias |
| Índice vs scan | `test_storage_engine`: mismo resultado por ambos caminos |
| ≥1000 registros/tabla | `test_seeder` + `db_seed` |
| 5 clientes concurrentes | `test_server` + `scripts/stress_clients.sh` |
| Aislamiento de errores | `test_server`: SQL inválido no tumba la sesión |
| Desconexión abrupta | `test_server` + demo manual |
| Sin data races | build con `-fsanitize=thread` |

---

## 7. Cronograma (9/dic)

| Día | Fase |
|---|---|
| Sáb 28 – Dom 29 | A (Value) + B (catálogo/ordinales) |
| Lun 30 | C (`TRUE`/`FALSE`) + D (seeder) |
| Mar 1 – Mié 2 | E (evaluador + ejecutor) |
| Jue 3 – Vie 4 | F (red: servidor/cliente/protocolo) |
| Sáb 5 | G (concurrencia + TSan) |
| Dom 6 – Lun 7 | H (informe + README + PDF) |
| Mar 8 | Buffer / correcciones |
| Mié 9 | Entrega |
| Vie 11 | Exposición |

---

## 8. Riesgos y mitigaciones

| Riesgo | Mitigación |
|---|---|
| Extender `Value` rompe pruebas de Fase 1 | Cambio aditivo por tags; round-trip cubierto |
| Cambiar la gramática afecta P5 | Producciones 40/41 al final; tests de regresión |
| Data races en el ejecutor | `PageManager`/`HeapFile` por hilo, catálogo inmutable, TSan |
| `BTree` solo igualdad | Índice solo para `clave = INT`; resto scan |
| FLOAT con igualdad exacta | Documentar; comparaciones con tolerancia solo si el docente lo pide |
| Tiempo | Orden A→H; el compilador ya está listo, se reutiliza entero |

---

## 9. Definición de terminado (global)

- `cmake --build build` sin warnings nuevos y `ctest` 100% verde (incluye las 6 suites nuevas).
- `db_seed` puebla 3 tablas × ≥1000 registros con índice.
- `db_server` atiende ≥5 clientes concurrentes con resultados correctos y aislados.
- `db_client` muestra tabla, filas y tiempo; errores por sesión no cortan el servidor.
- Informe final en PDF en el repositorio y en el aula; demo reproducible desde cero.
